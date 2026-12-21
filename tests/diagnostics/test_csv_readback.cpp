#include "../../sd_card/csv_readback.h"
#include <cassert>
#include <string>

struct Reader {
    std::string bytes;
    size_t pos = 0;
    bool seekable = true;
    bool shortRead = false;
    size_t size() const { return bytes.size(); }
    size_t position() const { return pos; }
    bool seek(size_t offset) { pos = offset; return seekable && pos <= size(); }
    int read() { return pos < size() ? bytes[pos++] : -1; }
    size_t read(uint8_t *dst, size_t n) {
        if (shortRead || n > size() - pos) return 0;
        memcpy(dst, bytes.data() + pos, n);
        pos += n;
        return n;
    }
};

int main() {
    const std::string header = "timestamp,co2";
    const std::string row = "1800000000,420.00";
    const std::string initial = header + "\r\n" + row + "\r\n";
    Reader file{initial};
    assert(!completeCsvHeader(file, header.length() + 1));
    file.pos = header.length() + 2;
    assert(completeCsvHeader(file, header.length() + 1));
    for (const auto &content : {header, header + "\r", header + "\r\n" + row, header + "X\n" + row + "\r"}) {
        Reader truncated{content, header.length() + 2};
        assert(!completeCsvHeader(truncated, header.length() + 1));
    }
    Reader lf{header + "\n", header.length() + 1};
    assert(completeCsvHeader(lf, header.length()));
    lf.seekable = false;
    assert(!completeCsvHeader(lf, header.length()));
    assert(verifyCsvAppend(file, 0, header, true, row));
    assert(!verifyCsvAppend(file, initial.size(), header, false, row));
    file.bytes[0] = 'x';
    assert(!verifyCsvAppend(file, 0, header, true, row));
    for (size_t n : {63, 64, 65, 145}) {
        const std::string next(n, '1');
        file.bytes = initial + next + "\r\n";
        assert(verifyCsvAppend(file, initial.size(), header, false, next));
        file.seekable = false;
        assert(!verifyCsvAppend(file, initial.size(), header, false, next));
        file.seekable = true;
        file.shortRead = true;
        assert(!verifyCsvAppend(file, initial.size(), header, false, next));
        file.shortRead = false;
        for (size_t pos = initial.size() - 1; pos < file.size(); ++pos) {
            file.bytes[pos] ^= 1;
            assert(!verifyCsvAppend(file, initial.size(), header, false, next));
            file.bytes[pos] ^= 1;
        }
        file.bytes.pop_back();
        assert(!verifyCsvAppend(file, initial.size(), header, false, next));
    }
}
