"""Exercise the firmware SNTP start policy on the host without network access."""
from pathlib import Path
import subprocess
import tempfile


def test_network_time():
    source = (Path(__file__).resolve().parents[2] / "airrohr-firmware.ino").read_text()
    start = source.index("static void maybeEnsureNetworkTime(bool force) {")
    policy = source[start:source.index("\n}", start) + 2]
    stubs = r"""
    #include <cassert>
    #define debug_outln_info(...)
    bool connected = false, valid = true;
    unsigned long now = 12000;
    int calls = 0;
    bool wifiStaLinkReady() { return connected; }
    bool networkTimeValid() { return valid; }
    unsigned long millis() { return now; }
    unsigned long msSince(unsigned long previous) { return now - previous; }
    void setupNetworkTime() { ++calls; }
    """
    checks = r"""
    int main() {
        maybeEnsureNetworkTime(true);
        assert(calls == 0);
        connected = true;
        maybeEnsureNetworkTime(false);
        assert(calls == 1);  // Warm boot with a plausible but stale RTC.
        now += 60000;
        maybeEnsureNetworkTime(true);
        assert(calls == 1);
        valid = false;
        maybeEnsureNetworkTime(false);
        assert(calls == 2);
        now += 1999;
        maybeEnsureNetworkTime(true);
        assert(calls == 2);
        ++now;
        maybeEnsureNetworkTime(true);
        assert(calls == 3);
        now += 29999;
        maybeEnsureNetworkTime(false);
        assert(calls == 3);
        ++now;
        maybeEnsureNetworkTime(false);
        assert(calls == 4);
    }
    """
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "network-time"
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-x", "c++", "-", "-o", binary],
                       text=True, input=stubs + policy + checks, check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    test_network_time()
