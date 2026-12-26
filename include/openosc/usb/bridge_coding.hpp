#pragma once
#include "openosc/bridge_rate.hpp"

namespace openosc::usb {
// EP0 owns requests. Foreground snapshots and completes them under CriticalSection.
// The generation also changes on a superseding SETUP, even at the same rate.
struct BridgeCoding {
    enum class Result { Reject, Accept, Pending };
    volatile uint32_t reported = 115200, pending = 0, generation = 0, since = 0;
    volatile uint8_t reportedFrame = 0, pendingFrame = 0;
    volatile bool pc = true, rejected = false;
    void abort() { ++generation; pending = 0; }
    void begin(unsigned baud, bool automatic, UartFrame frame = {}) {
        abort();
        reported = baud;
        reportedFrame = frame.id;
        pc = automatic;
        rejected = false;
    }
    Result request(const uint8_t *line, unsigned length, uint32_t now) {
        abort();
        const auto rate = BridgeRate::hostRate(line,length);
        if (!rate || (pc && !BridgeRate::valid(rate))) {
            rejected = true;
            return Result::Reject;
        }
        const auto frame = UartFrame::read(line);
        if (!pc || (reported == rate && reportedFrame == frame.id)) {
            reportedFrame = frame.id;
            reported = rate;
            rejected = false;
            return Result::Accept;
        }
        since = now;
        pendingFrame = frame.id;
        pending = rate;
        return Result::Pending;
    }
    bool expired(uint32_t now) const { return uint32_t(now-since) >= 20; }
    void finish(bool ok) {
        if (ok && pending) { reported = pending; reportedFrame = pendingFrame; }
        rejected = !ok;
        pending = 0;
    }
};
}
