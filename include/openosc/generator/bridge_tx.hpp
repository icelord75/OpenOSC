#pragma once
#if OPENOSC_BOARD != 703
#error "Bridge chaining requires the ZT703S"
#endif
#include "openosc/uart_frame.hpp"
#include "openosc/platform/critical_section.hpp"

namespace openosc::generator {
// USB callbacks revoke the right to chain immediately, before the foreground
// clears the CDC mask. Single core, one writer at a time under PRIMASK.
inline volatile uint32_t bridgeEpoch = 0;
inline void invalidateBridgeTx() {
    CriticalSection lock;
    ++bridgeEpoch;
}

// No pointers to the roll arena. Methods run in the BDMA IRQ or under PRIMASK.
// active/ready/done are byte counts. The producer alone writes offer* outside
// the critical section, and only after proving there is no READY block.
struct BridgeTx {
    static constexpr unsigned Block = 48, Stride = 512;
    static_assert(10 * Block + 8 <= Stride && Stride * 2 == 1024);
    volatile unsigned active = 0, ready = 0, done = 0, slot = 0;
    volatile bool orphan = false, fault = false;
    // Each slot keeps its own deadline through READY promotion and orphan completion.
    UartFrame frame{};
    uint16_t samples[2]{};
    uint16_t timeoutMs[2]{};
#ifdef OPENOSC_BRIDGE_TMC
    volatile uint32_t irqStart = 0, chainMax = 0;
#endif
    volatile uint32_t epoch = 0, startedAt = 0;
#ifdef OPENOSC_BRIDGE_DIAG
    volatile uint32_t tc = 0;
    volatile bool timed = false;
    volatile unsigned samples = 0, restartMax = 0, longRestarts = 0;
    volatile unsigned chained = 0, idleStarts = 0, irqMax = 0;
    bool offerIdle = false;
#endif
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_UI_DIAG)
    volatile bool backlog = false, readyBacklog = false;
    volatile unsigned starved = 0;
    bool offerBacklog = false;
#endif
    unsigned offer = 0, offerSlot = 0;

    // Returns true if the producer must start immediately (including a TC
    // that arrived during encoding). Otherwise only TC may promote READY.
    bool publish() {
        epoch = bridgeEpoch;
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_UI_DIAG)
        readyBacklog = offerBacklog;
#endif
        if (active) {
            ready = offer;
            return false;
        }
        slot = offerSlot;
        active = offer;
        return true;
    }
    void started(uint32_t cycles, uint32_t ms, bool irq) {
        startedAt = ms;
#ifdef OPENOSC_BRIDGE_TMC
        if (irq) {
            const uint32_t elapsed = cycles - irqStart;
            if (elapsed > chainMax) chainMax = elapsed;
        }
#endif
#ifdef OPENOSC_BRIDGE_DIAG
        if (irq) ++chained;
        else if (offerIdle) ++idleStarts;
        if (timed && backlog) {
            const uint32_t delta = cycles - tc;
            if (delta > restartMax) restartMax = delta;
            if (delta > 7000u * 200u) ++longRestarts;
            ++samples;
        }
        timed = false;
#endif
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_UI_DIAG)
        backlog = readyBacklog;
#endif
    }
    bool complete(uint32_t cycles) {
        if (!active || fault) return false;
#ifdef OPENOSC_BRIDGE_TMC
        irqStart = cycles;
#endif
        if (!orphan) done += active;
        active = 0;
        if (orphan) { orphan = false; return false; }
#ifdef OPENOSC_BRIDGE_DIAG
        tc = cycles;
        timed = true;
#endif
        if (epoch != bridgeEpoch) return false;
        if (!ready) {
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_UI_DIAG)
            if (backlog) ++starved;
#endif
            return false;
        }
        slot ^= 1u;
        active = ready;
        ready = 0;
        return true;
    }
    void cancel() {
        invalidateBridgeTx();
        ready = 0;
        orphan = active != 0; // Let an already launched one-shot finish exactly once.
#ifdef OPENOSC_BRIDGE_DIAG
        timed = false;
#endif
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_UI_DIAG)
        backlog = false;
#endif
    }
};
}
