"""Run the real USB Serial/JTAG monitor with controlled tick and SOF inputs."""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


HEADERS = (
    "sdkconfig.h",
    "esp_idf_version.h",
    "driver/usb_serial_jtag.h",
    "hal/usb_serial_jtag_ll.h",
    "freertos/FreeRTOS.h",
    "esp_private/startup_internal.h",
    "esp_freertos_hooks.h",
    "esp_pm.h",
    "esp_private/rtc_clk.h",
    "esp_check.h",
)

MOCKS = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define CONFIG_IDF_TARGET_ESP32C6 1
#define ARDUINO_USB_MODE 1
#define ESP_IDF_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(6, 1, 1)
#define CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION 1
#define USB_SERIAL_JTAG_LL_PHY_DEPENDS_ON_BBPLL 1
#define USB_SERIAL_JTAG_INTR_SOF 2
#define IRAM_ATTR
#define pdMS_TO_TICKS(ms) (ms)
#define ESP_OK 0
#define ESP_PM_NO_LIGHT_SLEEP 0
#define ESP_SYSTEM_INIT_FN(name, ...) static int name(void)
#define ESP_RETURN_ON_ERROR(expr, ...) do { if ((expr) != ESP_OK) return 1; } while (0)

typedef int esp_pm_lock_handle_t;
static struct { struct { unsigned sof_frame_index; } fram_num; } USB_SERIAL_JTAG;
static bool raw_sof;
static bool advance_while_clearing;
static unsigned pll_consumers;
static unsigned pm_locks;
static void (*tick_hook)(void);

static void advance_frame(void) {
    USB_SERIAL_JTAG.fram_num.sof_frame_index = (USB_SERIAL_JTAG.fram_num.sof_frame_index + 1) & 2047;
}

static uint32_t usb_serial_jtag_ll_get_intraw_mask(void) {
    return raw_sof ? USB_SERIAL_JTAG_INTR_SOF : 0;
}

static void usb_serial_jtag_ll_clr_intsts_mask(uint32_t mask) {
    assert(mask == USB_SERIAL_JTAG_INTR_SOF);
    if (advance_while_clearing) advance_frame();
    raw_sof = false;
}

static int esp_register_freertos_tick_hook(void (*callback)(void)) {
    assert(tick_hook == 0);
    tick_hook = callback;
    return ESP_OK;
}

static int esp_pm_lock_create(int type, int arg, const char *name, esp_pm_lock_handle_t *handle) {
    assert(type == ESP_PM_NO_LIGHT_SLEEP && arg == 0 && name != 0);
    *handle = 1;
    return ESP_OK;
}
static void esp_pm_lock_acquire(esp_pm_lock_handle_t handle) { assert(handle == 1); ++pm_locks; }
static void esp_pm_lock_release(esp_pm_lock_handle_t handle) { assert(handle == 1 && pm_locks == 1); --pm_locks; }
static void rtc_clk_bbpll_add_consumer(void) { ++pll_consumers; }
static void rtc_clk_bbpll_remove_consumer(void) { assert(pll_consumers == 1); --pll_consumers; }
"""

CASES = r"""
static void tick(bool incoming_sof, bool during_clear) {
    raw_sof = incoming_sof;
    if (incoming_sof) advance_frame();
    advance_while_clearing = during_clear;
    tick_hook();
}

static void expect_connected(bool connected) {
    assert(usb_serial_jtag_is_connected() == connected);
    assert(pll_consumers == connected && pm_locks == connected);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    USB_SERIAL_JTAG.fram_num.sof_frame_index = 2047;
    assert(usb_serial_jtag_conn_status_init() == ESP_OK && tick_hook != 0);
    expect_connected(true);

    if (strcmp(argv[1], "read-clear") == 0) {
        for (unsigned i = 0; i < 8; ++i) {
            tick(false, true);  // SOF arrives after the read and is cleared by this tick.
            expect_connected(true);
        }
        assert(USB_SERIAL_JTAG.fram_num.sof_frame_index == 7);
    } else if (strcmp(argv[1], "isolated-misses") == 0) {
        for (unsigned i = 0; i < 8; ++i) {
            tick(false, false);
            expect_connected(true);
            tick(true, false);
            expect_connected(true);
        }
    } else {
        assert(strcmp(argv[1], "disconnect-reconnect") == 0);
        for (unsigned i = 0; i < 3; ++i) {
            tick(false, false);
            expect_connected(true);
        }
        tick(false, false);
        expect_connected(false);
        tick(false, false);
        expect_connected(false);
        tick(false, true);  // A real SOF is enough to reconnect, even without the raw bit.
        expect_connected(true);
    }
}
"""


def main():
    monitor = (
        Path(sys.argv[1])
        if len(sys.argv) > 1
        else Path(__file__).resolve().parents[2] / "usb_serial_jtag_connection_monitor.c"
    ).resolve()
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        for header in HEADERS:
            path = root / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()

        program = root / "test.c"
        program.write_text(MOCKS + "\n#include " + json.dumps(str(monitor)) + "\n" + CASES, encoding="utf-8")
        executable = root / "monitor"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(root),
                        str(program), "-o", str(executable)], check=True)
        failures = [
            name
            for name in ("read-clear", "isolated-misses", "disconnect-reconnect")
            if subprocess.run([executable, name], cwd=root).returncode
        ]
        if failures:
            raise SystemExit("Failed: " + ", ".join(failures))

        (root / "esp_idf_version.h").write_text(
            "#define ESP_IDF_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))\n"
            "#define ESP_IDF_VERSION TEST_IDF_VERSION\n", encoding="utf-8"
        )
        for outside_scope in (
            ["-DTEST_IDF_VERSION=ESP_IDF_VERSION_VAL(6,1,1)"],
            ["-DCONFIG_IDF_TARGET_ESP32C6=1", "-DTEST_IDF_VERSION=ESP_IDF_VERSION_VAL(6,1,2)"],
        ):
            inactive = subprocess.run(["cc", "-E", "-P", "-I", str(root), *outside_scope, str(monitor)],
                                      check=True, capture_output=True, text=True)
            assert not inactive.stdout.strip(), outside_scope
        print("USB SOF regression passed: read/clear race, isolated misses, disconnect/reconnect, SDK guard")


if __name__ == "__main__":
    main()
