#pragma once
#include "openosc/uart_frame.hpp"

namespace openosc::generator {
inline constexpr unsigned UartBurstBytes = 64;
inline unsigned uartBytes(const uint8_t *bytes, unsigned count, uint16_t high, uint16_t *samples, unsigned capacity, UartFrame frame = {}) {
    if (!samples || !bytes || !count || count > UartBurstBytes || count * frame.bits() + 8 > capacity || !high || high > 4095) return 0;
    unsigned n = 0;
    for (unsigned i = 0; i < 4; ++i) samples[n++] = high;
    for (unsigned i = 0; i < count; ++i) {
        samples[n++] = 0;
        for (unsigned bit = 0; bit < frame.data(); ++bit)
            samples[n++] = bytes[i] & (1U << bit) ? high : 0;
        if (frame.parity()) samples[n++] = frame.parityBit(bytes[i]) ? high : 0;
        for (unsigned j=0; j<frame.stops(); ++j) samples[n++] = high;
    }
    // TC means the final DHR write. Leave the last stop bit on the pin before TC.
    for (unsigned i = 0; i < 4; ++i) samples[n++] = high;
    return n;
}

inline unsigned uartBytes(const uint8_t *bytes, unsigned count, uint16_t high, uint16_t (&samples)[1024]) {
    return uartBytes(bytes, count, high, samples, 1024);
}

// Unquoted hex, two digits per byte. Scratch only: never commit this bank as an AWG.
inline unsigned uartOnce(const char *hex, uint16_t high, uint16_t (&samples)[1024]) {
    uint8_t bytes[UartBurstBytes];
    unsigned count = 0;
    while (*hex) {
        if (count == UartBurstBytes) return 0;
        unsigned byte = 0;
        for (unsigned digit = 0; digit < 2; ++digit) {
            const char c = *hex++;
            byte <<= 4;
            if (c >= '0' && c <= '9') byte |= c - '0';
            else if (c >= 'a' && c <= 'f') byte |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') byte |= c - 'A' + 10;
            else return 0;
        }
        bytes[count++] = uint8_t(byte);
    }
    return uartBytes(bytes, count, high, samples);
}
}
