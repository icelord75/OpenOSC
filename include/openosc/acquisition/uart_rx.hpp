#pragma once
#include "openosc/uart_frame.hpp"
namespace openosc {
struct UartRx {
    // Borrow the roll history only while the capture owns it.
    static constexpr unsigned Capacity = 65536;
    uint8_t *fifo = nullptr;
    unsigned head = 0, queued = 0, received = 0, framing = 0, overflow = 0;
    unsigned lostSamples = 0, peak = 0, fault = 0;
    UartFrame frame{};
    unsigned parityErrors = 0;
    bool badParity = false, badStop = false;
    unsigned baud = 115200;
    unsigned phase = 0, center = 0, bit = 0;
    uint8_t byte = 0;
    bool high = false;
    // Consecutive 1 MS/s samples strictly AFTER the stop-bit centre.
    // Saturate at twelve bit times at the lowest supported rate (300).
    uint16_t idleSamples = 0;
    bool stopSeen = false;
    bool quiet() const {
        // Half a stop bit remains, then require a full extra idle bit.
        // With unknown framing allow a full frame before accepting idle.
        const unsigned required = stopSeen ? 1500000u : frame.bits()*1000000u;
        return !center && high && baud && idleSamples >= (required + baud - 1) / baud;
    }
    void begin(uint8_t *memory, unsigned rate = 115200, UartFrame format = {}) {
        *this = {}; fifo = memory; baud = rate; frame = format;
    }
    void end(bool failed) { fifo = nullptr; queued = 0; fault |= failed; }
    void gap(unsigned samples) {
        lostSamples += samples;
        high = stopSeen = false;
        center = idleSamples = 0;
    }
    void sample(bool level) {
        if (!center) {
            if (level) {
                if (idleSamples < 40000u) ++idleSamples;
                high = true;
                return;
            }
            idleSamples = 0;
            stopSeen = false;
            if (high) {
                phase = 0;
                center = 500000;
                bit = byte = 0;
                badParity = badStop = false;
            }
            high = false;
            return;
        }
        phase += baud;
        if (phase < center) return;
        if (bit == 0 && level) { center = 0; high = true; return; }
        if (bit && bit <= frame.data()) {
            if (level) byte |= 1u << (bit - 1);
        } else if (bit && frame.parity() && bit == frame.data()+1) {
            badParity = level != frame.parityBit(byte);
        } else if (bit) {
            badStop |= !level;
            if (bit+1 == frame.bits()) {
                center = 0;
                high = level;
                stopSeen = !badStop && !badParity;
                if (badStop) { ++framing; return; }
                if (badParity) { ++parityErrors; return; }
                ++received;
                if (queued == Capacity) { ++overflow; return; }
                fifo[(head + queued++) % Capacity] = byte;
                return;
            }
        }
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
