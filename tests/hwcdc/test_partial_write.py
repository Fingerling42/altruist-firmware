"""Exercise HWCDC::write and its queue fallback from the generated Arduino source."""

import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    source = Path(sys.argv[1]).read_text(encoding="utf-8")
    flush_start = source.rfind("\n", 0, source.index(" flushTXBuffer(")) + 1
    flush_end = source.index("static void ARDUINO_ISR_ATTR cdc0_write_char", flush_start)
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
#include <algorithm>
#include <vector>

static bool connected;
static bool cutConnection;
static bool fifoWritable;
static bool lockAcquired;
static size_t capacity;
static size_t drainOnDisconnect;
static unsigned sendAttempts;
static unsigned rejectSend;
static std::vector<uint8_t> queued;
static std::vector<uint8_t> sent;
static int handle;
static void *tx_lock = &handle;
static void *tx_ring_buf = &handle;
constexpr int pdPASS = 1;
constexpr int pdTRUE = 1;
constexpr int portTICK_PERIOD_MS = 1;
constexpr int tx_timeout_ms = 100;
constexpr int USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY = 0;
using UBaseType_t = unsigned;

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
static size_t xRingbufferGetCurFreeSize(void *) { return capacity - queued.size(); }
static void vRingbufferGetInfo(void *, void *, void *, void *, void *, UBaseType_t *waiting) {
  *waiting = queued.size();
}
static size_t receivedSize;
static void *xRingbufferReceiveUpTo(void *, size_t *size, int, size_t limit) {
  receivedSize = *size = std::min(limit, queued.size());
  return receivedSize ? queued.data() : nullptr;
}
static void vRingbufferReturnItem(void *, void *) {
  queued.erase(queued.begin(), queued.begin() + receivedSize);
}
static int xRingbufferSend(void *, const void *buffer, size_t size, int) {
  if (++sendAttempts == rejectSend || size > xRingbufferGetCurFreeSize(nullptr)) return 0;
  const auto *bytes = static_cast<const uint8_t *>(buffer);
  queued.insert(queued.end(), bytes, bytes + size);
  if (connected) {
    const size_t drain = cutConnection ? drainOnDisconnect : queued.size();
    sent.insert(sent.end(), queued.begin(), queued.begin() + drain);
    queued.erase(queued.begin(), queued.begin() + drain);
    if (cutConnection) connected = false;
  }
  return pdTRUE;
}
"""
            + source[flush_start:flush_end]
            + write
            + """
static void reset(size_t queueCapacity = 768) {
  connected = cutConnection = lockAcquired = true;
  fifoWritable = false;
  capacity = queueCapacity;
  drainOnDisconnect = sendAttempts = rejectSend = 0;
  queued.clear();
  sent.clear();
}

static void expectPrefix(const uint8_t *frame, size_t length) {
  sent.insert(sent.end(), queued.begin(), queued.end());
  assert(sent == std::vector<uint8_t>(frame, frame + length));
}

int main() {
  HWCDC serial;
  uint8_t snapshot[1912];
  for (size_t i = 0; i < sizeof(snapshot); ++i) snapshot[i] = i + i / 256;

  reset(1280);
  fifoWritable = true;
  assert(serial.write(snapshot, sizeof(snapshot)) == 1280 && "report only the accepted prefix");
  expectPrefix(snapshot, 1280);

  reset();
  cutConnection = false;
  assert(serial.write(snapshot, sizeof(snapshot)) == sizeof(snapshot));
  expectPrefix(snapshot, sizeof(snapshot));

  reset(1280);
  drainOnDisconnect = 768;
  assert(serial.write(snapshot, sizeof(snapshot)) == sizeof(snapshot));
  expectPrefix(snapshot, sizeof(snapshot));

  reset();
  drainOnDisconnect = 256;
  rejectSend = 2;
  assert(serial.write(snapshot, sizeof(snapshot)) == 768);
  expectPrefix(snapshot, 768);

  reset();
  drainOnDisconnect = 256;
  assert(serial.write(snapshot, sizeof(snapshot)) == 1024);
  expectPrefix(snapshot, 1024);

  reset();
  assert(serial.write(snapshot, sizeof(snapshot)) == 768);
  assert(sendAttempts == 1);
  expectPrefix(snapshot, 768);

  reset(256);
  connected = false;
  queued.assign(256, 0xff);
  assert(serial.write(snapshot, sizeof(snapshot)) == 256);
  expectPrefix(snapshot, 256);

  reset();
  fifoWritable = true;
  rejectSend = 1;
  assert(serial.write(snapshot, sizeof(snapshot)) == 0);
  expectPrefix(snapshot, 0);

  reset();
  rejectSend = 1;
  assert(serial.write(snapshot, sizeof(snapshot)) == 768);
  expectPrefix(snapshot, 768);

  reset();
  lockAcquired = false;
  assert(serial.write(snapshot, sizeof(snapshot)) == 0);
  expectPrefix(snapshot, 0);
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
