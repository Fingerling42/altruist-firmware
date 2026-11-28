"""Exercise the actual HWCDC::write compiled from the generated Arduino source."""

import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    source = Path(sys.argv[1]).read_text(encoding="utf-8")
    start = source.index("size_t HWCDC::write(const uint8_t *buffer, size_t size)")
    end = source.index("size_t HWCDC::write(uint8_t c)", start)
    write = source[start:end]

    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        test = work / "write.cpp"
        test.write_text(
            """
#include <cassert>
#include <cstdint>
#include <cstddef>

static bool connected;
static bool cutConnection;
static bool fifoWritable;
static bool lockAcquired;
static size_t queued;
static size_t fallback;
static int handle;
static void *tx_lock = &handle;
static void *tx_ring_buf = &handle;
constexpr int pdPASS = 1;
constexpr int pdTRUE = 1;
constexpr int portTICK_PERIOD_MS = 1;
constexpr int tx_timeout_ms = 100;
constexpr int USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY = 0;

class HWCDC {
 public:
  size_t write(const uint8_t *, size_t);
};
static bool isCDC_Connected() { return connected; }
static bool usb_serial_jtag_ll_txfifo_writable() { return fifoWritable; }
static void usb_serial_jtag_ll_txfifo_flush() {}
static void usb_serial_jtag_ll_ena_intr_mask(int) {}
static void delay(int) {}
static void log_w(const char *) {}
static int xSemaphoreTake(void *, int) { return lockAcquired ? pdPASS : 0; }
static void xSemaphoreGive(void *) {}
static size_t xRingbufferGetCurFreeSize(void *) { return 1280; }
static int xRingbufferSend(void *, const void *, size_t size, int) {
  queued += size;
  if (cutConnection) connected = false;
  return pdTRUE;
}
static void flushTXBuffer(const uint8_t *, size_t size) { fallback += size; }
"""
            + write
            + """
int main() {
  HWCDC serial;
  uint8_t snapshot[1921]{};
  fifoWritable = true;
  lockAcquired = true;
  connected = true;
  cutConnection = true;
  assert(serial.write(snapshot, sizeof(snapshot)) == 1280 && "report only the accepted prefix");
  assert(queued == 1280 && fallback == 0);

  queued = 0;
  connected = true;
  cutConnection = false;
  assert(serial.write(snapshot, sizeof(snapshot)) == sizeof(snapshot));
  assert(queued == sizeof(snapshot) && fallback == 0);

  queued = 0;
  connected = true;
  cutConnection = true;
  fifoWritable = false;
  assert(serial.write(snapshot, sizeof(snapshot)) == sizeof(snapshot));
  assert(queued == 1280 && fallback == 641);

  lockAcquired = false;
  assert(serial.write(snapshot, sizeof(snapshot)) == 0);
}
""",
            encoding="utf-8",
        )
        executable = work / "test"
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        str(test), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], cwd=work, check=True)
        print("HWCDC partial-write regression passed")


if __name__ == "__main__":
    main()
