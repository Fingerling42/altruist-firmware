from pathlib import Path

Import("env")

# shortcut: patch the pinned Arduino 4.0 driver until it preserves accepted bytes across port closure.
FLUSH_START = "static void flushTXBuffer(const uint8_t *buffer, size_t size) {"
CHAR_START = "static void ARDUINO_ISR_ATTR cdc0_write_char(char c) {"
WRITE_START = "size_t HWCDC::write(const uint8_t *buffer, size_t size) {"
WRITE_END = "size_t HWCDC::write(uint8_t c)"
RESIZE = "size_t HWCDC::setTxBufferSize(size_t tx_queue_len) {"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"Expected Arduino 4.0 HWCDC source: {old.strip()}")
    return source.replace(old, new)


def fix_partial_writes(original):
    flush_at = original.index(FLUSH_START)
    char_at = original.index(CHAR_START, flush_at)
    write_at = original.index(WRITE_START, char_at)
    write_end = original.index(WRITE_END, write_at)
    flush = original[flush_at:char_at]
    if flush.count("return;") != 5:
        raise ValueError("Unexpected returns in HWCDC flushTXBuffer")
    flush = flush.replace("return;", "return 0;")
    for old, new in (
        (FLUSH_START, """// Guarded by tx_lock outside queue setup and teardown.
static bool preserveQueuedAfterPartial = false;

static size_t flushTXBuffer(const uint8_t *buffer, size_t size, bool preserveQueued = false) {"""),
        ("  if (buffer == NULL) {", """  if (uxItemsWaiting == 0 || buffer == NULL) {
    preserveQueuedAfterPartial = false;
  }
  if (buffer == NULL) {"""),
        ("  if (size == 0) {", """  if ((preserveQueued || preserveQueuedAfterPartial) && size > freeSpace) {
    size = freeSpace;
  }
  if (size == 0) {"""),
        ("    uint8_t *bptr = (uint8_t *)buffer;\n", ""),
        ("      bptr = (uint8_t *)buffer + (size - ringbufferLength);\n", ""),
        ("(void *)bptr, size, 0", "(void *)buffer, size, 0"),
        ("  usb_serial_jtag_ll_txfifo_flush();\n}", "  usb_serial_jtag_ll_txfifo_flush();\n  return size;\n}"),
    ):
        flush = replace_once(flush, old, new)

    middle = original[char_at:write_at]
    middle = replace_once(
        middle,
        """  if (!HWCDC::isConnected()) {
    // just pop/push RingBuffer and apply FIFO policy
    flushTXBuffer((const uint8_t *)&c, 1);
    return;
  }
  if (xPortInIsrContext()) {
    xRingbufferSendFromISR(tx_ring_buf, (void *)(&c), 1, NULL);
    hw_cdc_enable_tx_intr_from_isr();
  } else {
    xRingbufferSend(tx_ring_buf, (void *)(&c), 1, tx_timeout_ms / portTICK_PERIOD_MS);
    hw_cdc_enable_tx_intr();
  }""",
        """  const bool inIsr = xPortInIsrContext();
  const bool open = HWCDC::isConnected();
  if (!open && !inIsr && tx_lock != NULL && xSemaphoreTake(tx_lock, 0) == pdPASS) {
    flushTXBuffer((const uint8_t *)&c, 1);
    xSemaphoreGive(tx_lock);
    return;
  }
  // An ISR or a reentrant log may append, but never evict queued frame bytes.
  if (inIsr) {
    xRingbufferSendFromISR(tx_ring_buf, (void *)(&c), 1, NULL);
    if (open) {
      hw_cdc_enable_tx_intr_from_isr();
    }
  } else {
    xRingbufferSend(tx_ring_buf, (void *)(&c), 1, open ? tx_timeout_ms / portTICK_PERIOD_MS : 0);
    if (open) {
      hw_cdc_enable_tx_intr();
    }
  }""",
    )
    middle = replace_once(middle, RESIZE, RESIZE + "\n  preserveQueuedAfterPartial = false;")

    write = original[write_at:write_end]
    write = replace_once(
        write,
        """  if (!isCDC_Connected()) {
    // just pop/push RingBuffer and apply FIFO policy
    flushTXBuffer(buffer, size);""",
        """  if (!isCDC_Connected()) {
    size = flushTXBuffer(buffer, size);""",
    )
    write = replace_once(
        write,
        "    size_t to_send = size, so_far = 0;",
        """    const size_t requested = size;
    if (preserveQueuedAfterPartial) {
      UBaseType_t waiting = 0;
      vRingbufferGetInfo(tx_ring_buf, NULL, NULL, NULL, NULL, &waiting);
      preserveQueuedAfterPartial = waiting != 0;
    }
    size_t to_send = size, so_far = 0;""",
    )
    write = replace_once(
        write,
        """    // Only dump pending bytes through the not-connected FIFO policy if we
    // actually decided this is a real disconnection. On plain host
    // backpressure we leave already-queued bytes alone and just report the
    // short write.
    if (gave_up_disconnect && to_send) {
      flushTXBuffer(buffer + so_far, to_send);
    }""",
        """    if (gave_up_disconnect && to_send) {
      size += flushTXBuffer(buffer + so_far, to_send, so_far != 0);
    }
    // A later separator or log must keep the accepted prefix until it drains.
    if (size != 0 && size < requested) {
      preserveQueuedAfterPartial = true;
    }""",
    )
    return original[:flush_at] + flush + middle + write + original[write_end:]


def patch_hwcdc(build_env, node):
    source = Path(node.srcnode().get_abspath())
    framework = Path(build_env.PioPlatform().get_package_dir("framework-arduinoespressif32"))
    if source.resolve() != (framework / "cores" / "esp32" / "HWCDC.cpp").resolve():
        return node
    try:
        patched = fix_partial_writes(source.read_text(encoding="utf-8"))
    except ValueError as error:
        raise RuntimeError(f"Cannot patch {source}; review the USB CDC fix: {error}") from error
    directory = Path(build_env.subst("$PROJECT_DIR")) / ".pio" / "hwcdc" / build_env.subst("$PIOENV")
    directory.mkdir(parents=True, exist_ok=True)
    output = directory / source.name
    if not output.exists() or output.read_text(encoding="utf-8") != patched:
        output.write_text(patched, encoding="utf-8")
    return build_env.StaticObject(node.get_abspath() + ".o", str(output))[0]


env.AddBuildMiddleware(patch_hwcdc, "*HWCDC.cpp")
