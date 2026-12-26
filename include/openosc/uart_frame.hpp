#pragma once
#include <cstdint>

namespace openosc {
// Compact index. Within each width, parity follows the CDC order N, O, E.
struct UartFrame {
    uint8_t id = 0;
    constexpr unsigned data() const { return id < 6 ? 8 : 7; }
    constexpr unsigned parity() const { return (id % 6) / 2; }
    constexpr unsigned stops() const { return 1 + (id & 1); }
    constexpr unsigned bits() const { return 1 + data() + (parity()!=0) + stops(); }
    constexpr unsigned block() const { return bits()<=10 ? 48 : (512-8)/bits(); }
    constexpr uint8_t mask() const { return data()==7 ? 127 : 255; }
    bool parityBit(uint8_t value) const {
        return bool(__builtin_parity(value & mask())) != (parity()==1);
    }
    const char *name() const {
        static constexpr const char *names[] = {
            "8N1","8N2","8O1","8O2","8E1","8E2","7N1","7N2","7O1","7O2","7E1","7E2"};
        return names[id];
    }
    static bool supported(const uint8_t *p) {
        return (p[4]==0 || p[4]==2) && p[5]<=2 && (p[6]==7 || p[6]==8);
    }
    static UartFrame read(const uint8_t *p) {
        return {uint8_t((8-p[6])*6 + p[5]*2 + p[4]/2)};
    }
    void write(uint8_t *p) const {
        p[4]=(stops()-1)*2;
        p[5]=parity();
        p[6]=data();
    }
};
}
