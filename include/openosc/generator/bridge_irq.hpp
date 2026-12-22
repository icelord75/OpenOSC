#pragma once
#if !defined(OPENOSC_BRIDGE_CHAIN) || !defined(OPENOSC_BRIDGE_DIAG) || OPENOSC_BOARD != 703
#error "Bridge IRQ diagnostics require the ZT703S chain diagnostics"
#endif
#include "openosc/platform/critical_section.hpp"
#include <cstdint>

namespace openosc::generator {
// One writer per counter (SysTick or BDMA). Foreground reads only at
// session boundaries with interrupts masked. No division in either vector.
struct IrqReport {
    volatile uint32_t count = 0, clean = 0, nested = 0, unknown = 0;
    volatile uint32_t cleanMax = 0, nestedMax = 0, tickAtPeak = 0, tickMax = 0;
    volatile uint32_t slowClean = 0, slowNested = 0, slow = 0;
    volatile uint64_t total = 0;
    unsigned average() const { return count ? unsigned(total / count) : 0; }

    void record(uint32_t start, uint32_t end, uint32_t before, uint32_t seq,
                uint32_t entry, uint32_t duration, uint32_t confirm) {
        const uint32_t elapsed = end - start;
        const bool over = elapsed > 1000U; // Strictly over 5 us at 200 MHz.
        ++count;
        total += elapsed;
        if (over) ++slow;
        // Multiple ticks or a torn sample cannot give a unique pairing.
        const uint32_t hits = seq - before;
        if (seq != confirm || hits > 1) { ++unknown; return; }
        if (hits && uint32_t(entry - start) <= elapsed) {
            ++nested;
            if (over) ++slowNested;
            if (elapsed > nestedMax) {
                nestedMax = elapsed;
                tickAtPeak = duration;
            }
        } else {
            ++clean;
            if (over) ++slowClean;
            if (elapsed > cleanMax) cleanMax = elapsed;
        }
    }
};

struct IrqProbe {
    volatile bool enabled = false;
    volatile uint32_t sequence = 0, entry = 0, duration = 0;
    IrqReport report{};
    void begin() {
        // Disabled between sessions, before the first Bridge burst.
        report = {};
        sequence = 0;
        entry = 0;
        duration = 0;
        enabled = true;
    }
    void stop(IrqReport &snapshot) {
        CriticalSection guard;
        enabled = false;
        snapshot = report;
    }
    void tick(uint32_t start, uint32_t end) {
        entry = start;
        duration = end - start;
        if (duration > report.tickMax) report.tickMax = duration;
        ++sequence; // Publish last. SysTick outranks the consuming IRQ.
    }
    void finish(uint32_t before, uint32_t start, uint32_t end) {
        if (!enabled) return;
        const uint32_t seq = sequence;
        if (before == seq) {
            report.record(start, end, before, seq, 0, 0, seq);
            return;
        }
        const uint32_t at = entry;
        const uint32_t cost = duration;
        const uint32_t confirm = sequence;
        report.record(start, end, before, seq, at, cost, confirm);
    }
};
inline IrqProbe irqProbe{};
}
