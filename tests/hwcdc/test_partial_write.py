"""Exercise the actual Arduino 4.0 HWCDC source with a controlled TX queue."""

import subprocess
import sys
import tempfile
from pathlib import Path


MOCKS = r"""
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

constexpr int pdPASS = 1;
constexpr int pdTRUE = 1;
constexpr int portTICK_PERIOD_MS = 1;
constexpr int tx_timeout_ms = 100;
using UBaseType_t = unsigned;

static bool connected;
static bool plugged;
static bool disconnectOnTimeout;
static bool locked;
static bool inIsr;
static size_t capacity = 256;
static size_t drainRemaining;
static size_t receivedSize;
static unsigned timeouts;
static std::vector<uint8_t> queued;
static std::vector<uint8_t> sent;
static int handle;
static void *tx_lock = &handle;
static void *tx_ring_buf = &handle;

class HWCDC {
public:
    size_t write(const uint8_t *, size_t);
    static bool isConnected() { return connected; }
    static bool isCDC_Connected() { return connected; }
    static bool isPlugged() { return plugged; }
};

#define ARDUINO_ISR_ATTR
static void hw_cdc_clear_tx_stash() {}
static void hw_cdc_enable_tx_intr() {}
static void hw_cdc_enable_tx_intr_from_isr() {}
static void hw_cdc_prime_tx() {}
static void hw_cdc_set_connected(bool value) { connected = value; }
static void usb_serial_jtag_ll_txfifo_flush() {}
static bool xPortInIsrContext() { return inIsr; }
static int xSemaphoreTake(void *, int) {
    if (locked) return 0;
    locked = true;
    return pdPASS;
}
static void xSemaphoreGive(void *) { assert(locked); locked = false; }
static size_t xRingbufferGetCurFreeSize(void *) { return capacity - queued.size(); }
static size_t xRingbufferGetMaxItemSize(void *) { return capacity; }
static void vRingbufferGetInfo(void *, void *, void *, void *, void *, UBaseType_t *waiting) {
    *waiting = queued.size();
}
static void *xRingbufferReceiveUpTo(void *, size_t *size, int, size_t limit) {
    receivedSize = *size = std::min(limit, queued.size());
    return receivedSize ? queued.data() : nullptr;
}
static void vRingbufferReturnItem(void *, void *) {
    queued.erase(queued.begin(), queued.begin() + receivedSize);
}
static int xRingbufferSend(void *, const void *buffer, size_t size, int ticks) {
    if (size > xRingbufferGetCurFreeSize(nullptr)) {
        if (ticks) {
            ++timeouts;
            if (disconnectOnTimeout) connected = false;
        }
        return 0;
    }
    const auto *bytes = static_cast<const uint8_t *>(buffer);
    queued.insert(queued.end(), bytes, bytes + size);
    if (connected && drainRemaining) {
        const size_t drain = std::min(drainRemaining, queued.size());
        sent.insert(sent.end(), queued.begin(), queued.begin() + drain);
        queued.erase(queued.begin(), queued.begin() + drain);
        drainRemaining -= drain;
    }
    return pdTRUE;
}
static int xRingbufferSendFromISR(void *queue, const void *buffer, size_t size, void *) {
    return xRingbufferSend(queue, buffer, size, 0);
}
"""

CASES = r"""
static void expectPrefix(const uint8_t *frame, size_t length) {
    auto output = sent;
    output.insert(output.end(), queued.begin(), queued.end());
    assert(output == std::vector<uint8_t>(frame, frame + length));
}

static void expectLaterWritersKeepPrefix(HWCDC &serial, const uint8_t *frame, size_t length) {
    const uint8_t lf = '\n', log[11] = {};
    assert(serial.write(&lf, 1) == 0);
    assert(serial.write(log, sizeof(log)) == 0);
    cdc0_write_char('x');
    inIsr = true;
    cdc0_write_char('y');
    inIsr = false;
    locked = true;
    cdc0_write_char('z');
    locked = false;
    expectPrefix(frame, length);

    sent.insert(sent.end(), queued.begin(), queued.end());
    queued.clear();
    connected = true;
    drainRemaining = 3;
    const uint8_t nextLine[] = {'{', '}', '\n'};
    assert(serial.write(&lf, 1) == 1);
    assert(serial.write(nextLine, sizeof(nextLine)) == sizeof(nextLine));
    assert(sent[length] == lf);
    assert(std::equal(sent.begin() + length + 1, sent.end(), nextLine));
}

int main(int argc, char **argv) {
    assert(argc == 2);
    HWCDC serial;
    uint8_t frame[1910];
    for (size_t i = 0; i < sizeof(frame); ++i) frame[i] = i + i / 256;
    connected = plugged = true;

    if (strcmp(argv[1], "complete") == 0) {
        drainRemaining = sizeof(frame);
        assert(serial.write(frame, sizeof(frame)) == sizeof(frame));
        expectPrefix(frame, sizeof(frame));
    } else if (strcmp(argv[1], "disconnect") == 0) {
        drainRemaining = 576;
        disconnectOnTimeout = true;
        assert(serial.write(frame, sizeof(frame)) == 832);
        assert(timeouts == 1);
        expectPrefix(frame, 832);
        expectLaterWritersKeepPrefix(serial, frame, 832);
    } else if (strcmp(argv[1], "backpressure") == 0) {
        drainRemaining = 512;
        assert(serial.write(frame, sizeof(frame)) == 768);
        assert(timeouts == 20 && connected);
        expectPrefix(frame, 768);
        connected = false;
        expectLaterWritersKeepPrefix(serial, frame, 768);
    } else if (strcmp(argv[1], "zero") == 0) {
        queued.assign(capacity, 0xff);
        assert(serial.write(frame, sizeof(frame)) == 0);
        assert(timeouts == 20 && connected && queued.front() == 0xff);
    } else {
        assert(strcmp(argv[1], "offline") == 0);
        connected = false;
        queued.assign(capacity, 0xff);
        assert(serial.write(frame, sizeof(frame)) == capacity);
        expectPrefix(frame, capacity);
        cdc0_write_char('a');
        assert(queued.size() == capacity && queued.front() == frame[1] && queued.back() == 'a');
        flushTXBuffer(nullptr, 0);
        assert(queued.empty());
    }
}
"""


def main():
    source = Path(sys.argv[1]).read_text(encoding="utf-8")
    flush_at = source.index("static bool preserveQueuedAfterPartial") if "static bool preserveQueuedAfterPartial" in source else source.index("static void flushTXBuffer")
    char_at = source.index("static void ARDUINO_ISR_ATTR cdc0_write_char", flush_at)
    char_end = source.index("\n#endif", char_at) + len("\n#endif")
    write_at = source.index("size_t HWCDC::write(const uint8_t *buffer", char_end)
    write_end = source.index("size_t HWCDC::write(uint8_t c)", write_at)
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        test = root / "write.cpp"
        test.write_text(MOCKS + source[flush_at:char_end] + "\n" + source[write_at:write_end] + CASES)
        executable = root / "test"
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        str(test), "-o", str(executable)], check=True)
        cases = sys.argv[2:] or ("complete", "disconnect", "backpressure", "zero", "offline")
        failed = [case for case in cases if subprocess.run([executable, case], cwd=root).returncode]
        if failed:
            raise SystemExit("Failed: " + ", ".join(failed))
        print("HWCDC regression passed: " + ", ".join(cases))


if __name__ == "__main__":
    main()
