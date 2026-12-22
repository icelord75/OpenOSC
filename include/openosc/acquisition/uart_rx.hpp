#pragma once
#include <cstdint>
namespace openosc {
struct UartRx {
    // Borrow the roll history only while the capture owns it.
    static constexpr unsigned Capacity = 65536;
    uint8_t *fifo = nullptr;
    unsigned head = 0, queued = 0, received = 0, framing = 0, overflow = 0;
    unsigned lostSamples = 0, peak = 0, fault = 0;
    unsigned phase = 0, center = 0, bit = 0;
    uint8_t byte = 0;
    bool high = false;
    void begin(uint8_t *memory) { *this = {}; fifo = memory; }
    void end(bool failed) { fifo = nullptr; queued = 0; fault |= failed; }
    void gap(unsigned samples) { lostSamples += samples; high = false; center = 0; }
    void sample(bool level) {
        if (!center) {
            if (high && !level) {
                phase = 0;
                center = 500000;
                bit = byte = 0;
            }
            high = level;
            return;
        }
        phase += 115200;
        if (phase < center) return;
        if (bit == 0 && level) { center = 0; high = true; return; }
        if (bit == 9) {
            center = 0;
            high = level;
            if (!level) { ++framing; return; }
            ++received;
            if (queued == Capacity) { ++overflow; return; }
            fifo[(head + queued++) % Capacity] = byte;
            return;
        }
        if (bit && level) byte |= 1u << (bit - 1);
        ++bit;
        center += 1000000;
    }
    unsigned read(uint8_t *out, unsigned limit) {
        unsigned n = 0;
        while (queued && n < limit) {
            out[n++] = fifo[head++ % Capacity];
            --queued;
        }
        return n;
    }
};
}
