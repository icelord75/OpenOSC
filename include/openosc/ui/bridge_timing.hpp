#pragma once
#include <cstdint>
#if defined(__arm__) || defined(__thumb__)
#include "stm32h7xx.h"
#endif
#if !defined(OPENOSC_BRIDGE_CHAIN) || defined(OPENOSC_BRIDGE_DIAG) || OPENOSC_BOARD != 703
#error "UI timing requires the 703 chain and the user interface"
#endif

namespace openosc::ui {
inline uint32_t bridgeCycles() {
#if defined(__arm__) || defined(__thumb__)
    return DWT->CYCCNT;
#else
    return 0; // Native tests inject timestamps explicitly.
#endif
}

// Single foreground writer (including RenderIdle). The BDMA counter is
// snapshotted under the existing drainChain lock, never read from a draw task.
struct BridgeTiming {
    enum Phase : unsigned { Other, Key, Next };
    struct Peaks {
        unsigned frames = 0, sync = 0, draw = 0, render = 0, rx = 0, usb = 0;
    } peak[3];
    static void raise(unsigned &value, uint32_t delta) {
        if (delta > value) value = delta;
    }
    struct Gap {
        uint32_t last = 0;
        bool valid = false;
        Phase pending = Other;
        void mark(Phase p) {
            if (p == Key || pending == Other) pending = p;
        }
        void sample(BridgeTiming &owner, uint32_t now, unsigned Peaks::*field) {
            // Attribute the first interval ending outside a refresh to the
            // refresh it crossed. A key takes precedence if two overlap.
            mark(owner.current);
            if (valid) raise(owner.peak[pending].*field, now-last);
            valid = true;
            last = now;
            pending = Other;
        }
    } rxGap, usbGap;
    unsigned keys = 0, keyMax = 0, rxMax = 0, noReady = 0, dma = 0;
    unsigned received = 0, completed = 0, framing = 0, overflow = 0, lost = 0;
    unsigned fault = 0, dropped = 0, uncertain = 0;
    uint32_t start = 0, drawStart = 0;
    Phase current = Other, queued = Other;
    bool active = false, ready = false;
    void begin() { *this = {}; active = true; }
    void stop() { active = false; ready = true; }
    void key(uint32_t duration, bool redraw) {
        if (!active) return;
        ++keys;
        raise(keyMax,duration);
        if (redraw) queued = Key;
    }
    void syncBegin(uint32_t now) {
        if (!active) return;
        current = queued;
        queued = current == Key ? Next : Other;
        ++peak[current].frames;
        rxGap.mark(current);
        usbGap.mark(current);
        start = now;
    }
    void syncEnd(uint32_t now) {
        if (!active) return;
        raise(peak[current].sync,now-start);
        drawStart = now;
    }
    void drawEnd(uint32_t now) {
        if (!active) return;
        raise(peak[current].draw,now-drawStart);
        raise(peak[current].render,now-start);
        current = Other;
    }
};
inline BridgeTiming bridgeTiming{};
} // namespace openosc::ui
