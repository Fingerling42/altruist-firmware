from pathlib import Path

Import("env")

# Patches Arduino 3.3 HWCDC so a mid-write FIFO stall returns the queued length.
# Arduino 4.0 / IDF 6.1 changed the file; skip if the anchors do not match.
FLUSH_START = "static void flushTXBuffer(const uint8_t *buffer, size_t size) {"
FLUSH_END = "static void ARDUINO_ISR_ATTR cdc0_write_char"
WRITE_START = """  if (!isCDC_Connected()) {
    // just pop/push RingBuffer and apply FIFO policy
    flushTXBuffer(buffer, size);"""
WRITE_TAIL = """    if (to_send && !usb_serial_jtag_ll_txfifo_writable()) {
      connected = false;
      flushTXBuffer(buffer + so_far, to_send);
    }
  }
  xSemaphoreGive(tx_lock);
  return size;"""
FIXED_WRITE_TAIL = """    if (to_send && !usb_serial_jtag_ll_txfifo_writable()) {
      connected = false;
      size = so_far + flushTXBuffer(buffer + so_far, to_send, true);
    } else if (to_send) {
      // The connection changed mid-write and the pending suffix was not queued.
      size = so_far;
    }
  }
  xSemaphoreGive(tx_lock);
  return size;"""


def fix_partial_writes(original):
    if any(original.count(anchor) != 1 for anchor in (FLUSH_START, FLUSH_END, WRITE_START, WRITE_TAIL)):
        raise ValueError("Expected pinned HWCDC write and queue functions")
    start = original.index(FLUSH_START)
    end = original.index(FLUSH_END, start)
    flush = original[start:end]
    if flush.count("return;") != 5:
        raise ValueError("Unexpected returns in HWCDC flushTXBuffer")

    flush = flush.replace("return;", "return 0;")
    for old, new in (
        (FLUSH_START, "static size_t flushTXBuffer(const uint8_t *buffer, size_t size, bool preserveQueued = false) {"),
        ("  if (size == 0) {", """  // A mid-write fallback must keep the bytes this call already queued.
  if (preserveQueued && size > freeSpace) {
    size = freeSpace;
  }
  if (size == 0) {"""),
        ("    uint8_t *bptr = (uint8_t *)buffer;\n", ""),
        ("      bptr = (uint8_t *)buffer + (size - ringbufferLength);\n", ""),
        ("(void *)bptr, size, 0", "(void *)buffer, size, 0"),
        ("  usb_serial_jtag_ll_txfifo_flush();\n}", "  usb_serial_jtag_ll_txfifo_flush();\n  return size;\n}"),
    ):
        if flush.count(old) != 1:
            raise ValueError(f"Expected HWCDC queue code: {old}")
        flush = flush.replace(old, new)

    patched = original[:start] + flush + original[end:]
    patched = patched.replace(WRITE_START, WRITE_START.replace("    flushTXBuffer", "    size = flushTXBuffer"))
    return patched.replace(WRITE_TAIL, FIXED_WRITE_TAIL)


def patch_hwcdc(build_env, node):
    source = Path(node.srcnode().get_abspath())
    framework = Path(build_env.PioPlatform().get_package_dir("framework-arduinoespressif32"))
    if source.resolve() != (framework / "cores" / "esp32" / "HWCDC.cpp").resolve():
        return node
    original = source.read_text(encoding="utf-8")
    try:
        patched = fix_partial_writes(original)
    except ValueError as error:
        # Arduino 4.0 / IDF 6.1 changed HWCDC.cpp; skip rather than fail the build.
        print(f"HWCDC partial-write patch skipped: {error}")
        return node
    directory = Path(build_env.subst("$PROJECT_DIR")) / ".pio" / "hwcdc" / build_env.subst("$PIOENV")
    directory.mkdir(parents=True, exist_ok=True)
    output = directory / source.name
    if not output.exists() or output.read_text(encoding="utf-8") != patched:
        output.write_text(patched, encoding="utf-8")
    return build_env.StaticObject(node.get_abspath() + ".o", str(output))[0]


env.AddBuildMiddleware(patch_hwcdc, "*HWCDC.cpp")
