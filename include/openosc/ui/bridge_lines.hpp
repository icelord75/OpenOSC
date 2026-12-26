#pragma once
#include <cstdint>

namespace openosc::ui {
// Index only the frozen/display copy. Never reference the USB or capture FIFO.
struct BridgeLines {
    static constexpr unsigned Columns = 32, Rows = 3, Capacity = 128;
    struct Line { uint8_t start, length; bool terminated; };
    Line line[Capacity];
    unsigned count = 0;

    BridgeLines(const uint8_t *bytes, unsigned size) {
        if (size > Capacity) return;
        unsigned pos = 0;
        while (pos < size) {
            const unsigned start = pos;
            while (pos < size && pos - start < Columns && bytes[pos] != '\r' && bytes[pos] != '\n') ++pos;
            const bool end = pos < size && (bytes[pos] == '\r' || bytes[pos] == '\n');
            line[count++] = {uint8_t(start), uint8_t(pos - start), end};
            if (end && bytes[pos++] == '\r' && pos < size && bytes[pos] == '\n') ++pos;
        }
    }
    unsigned scrollLimit() const { return count > Rows ? count - Rows : 0; }
};
}
