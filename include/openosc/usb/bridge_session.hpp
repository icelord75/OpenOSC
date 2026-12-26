#pragma once
#include "openosc/usb/uart_bridge.hpp"

namespace openosc::usb {
// Detaching USB releases the hardware, but cannot change a raw terminal back
// into a command interpreter. Only an explicit leave can remove that fence.
template<class Hardware> class BridgeSession {
public:
    Hardware *online() const { return state_ == State::Online ? owner_ : nullptr; }
    bool selected() const { return state_ != State::Scpi; }
    bool blocked() const { return state_ == State::Closing || state_ == State::Detached; }
    bool enter(Hardware &hardware) {
        if (selected() || hardware.bridgeOwned()) return false;
        if (!hardware.beginBridge()) {
            if (hardware.bridgeOwned()) {
                owner_ = &hardware;
                state_ = State::Closing;
            }
            return false;
        }
        owner_ = &hardware;
        state_ = State::Waiting;
        return true;
    }
    bool mustStop(bool connected, bool present, bool lost) {
        if (!owner_) return false;
        if (blocked() || !owner_->bridgeStream()) return true;
        if (state_ == State::Online && (!connected || lost)) return true;
        if (connected && present) state_ = State::Online;
        return false;
    }
    UartBridge *stream() const {
        return state_ == State::Online ? owner_->bridgeStream() : nullptr;
    }
    // Foreground only. One attempt per pass, sharing the normal FIFO and driver.
    template<bool Chain = false, class Launch> bool pump(bool rendering, Launch launch) {
        auto *port = stream();
        if (!port) return true;
        bool stale = false;
        auto accept = [&](auto &driver) {
            if (!launch(driver, stale)) return false;
#ifdef OPENOSC_BRIDGE_DIAG
            if (!Chain && rendering) ++port->stats.idleStarts;
#else
            (void)rendering;
#endif
            return true;
        };
        bool ok;
#ifdef OPENOSC_BRIDGE_CHAIN
        if constexpr (Chain) ok = port->pumpChain(owner_->generator(), accept, rendering);
        else
#endif
            ok = port->pump(owner_->generator(), accept);
        if (ok || stale) return true; // synchronize() clears a stale CDC session.
        // Fence the stream immediately. Only the main poll can tear down USB.
        state_ = State::Closing;
        return false;
    }
    void clear() {
        if (owner_ && !blocked()) {
            if (auto *s = owner_->bridgeStream()) s->clear();
        }
    }
    void detach() {
        if (!owner_) return;
        state_ = State::Closing;
        if (!owner_->endBridge()) return;
        owner_ = nullptr;
        state_ = State::Detached;
    }
    bool leave() {
        if (owner_) return false;
        state_ = State::Scpi;
        return true;
    }
private:
    enum class State : uint8_t { Scpi, Waiting, Online, Closing, Detached };
    Hardware *owner_ = nullptr;
    State state_ = State::Scpi;
};
}
