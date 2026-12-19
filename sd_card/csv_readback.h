#pragma once

#include <stdint.h>
#include <string.h>

// readStringUntil omits the delimiter even on timeout or a short read.
template <typename Reader>
bool completeCsvHeader(Reader &file, size_t length) {
    const size_t size = file.size();
    return length > 0 && length < size && file.position() == length + 1 &&
           file.seek(length) && file.read() == '\n' &&
           file.seek(size - 1) && file.read() == '\n';
}

// Verify only the appended bytes, including Print::println's CRLF.
template <typename Reader, typename Text>
bool verifyCsvAppend(Reader &file, size_t before, const Text &header, bool newHeader, const Text &row) {
    const size_t size = file.size();
    if (size < before || size - before != row.length() + 2 + (newHeader ? header.length() + 2 : 0)) {
        return false;
    }
    if (!file.seek(before ? before - 1 : 0) || (before && file.read() != '\n')) {
        return false;
    }
    auto matches = [&](const Text &line) {
        uint8_t buffer[64];
        for (size_t pos = 0; pos < line.length();) {
            const size_t left = line.length() - pos;
            const size_t n = left < sizeof(buffer) ? left : sizeof(buffer);
            if (file.read(buffer, n) != n || memcmp(buffer, line.c_str() + pos, n) != 0) {
                return false;
            }
            pos += n;
        }
        return file.read() == '\r' && file.read() == '\n';
    };
    return (!newHeader || matches(header)) && matches(row);
}
