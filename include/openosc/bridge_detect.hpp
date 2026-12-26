#pragma once
#include "openosc/bridge_rate.hpp"
#include "openosc/decode/protocols/uart.hpp"

namespace openosc {
// The workspace is borrowed only for the lifetime of the private Roll capture.
// Only scalar results survive the return of the arena to the scope.
struct BridgeDetect {
    enum class State { Off, Listening, Stable, Silent, Short, Ambiguous, Noise, Gap, Range, Busy };
    static constexpr unsigned Capacity=256, Window=3000000;
    struct Buffer {
        decoding::Transition edges[Capacity];
        decoding::protocols::BaudEstimator estimator;
        decoding::protocols::BaudValidator validator;
    };
    UartFrame frame{};
    State state=State::Off;
    unsigned measured=0, suggested=0, good=0, bad=0, count=0;
    bool listening() const { return state==State::Listening; }
    bool ready() const { return state==State::Stable; }
    // Roll runs at 1 MS/s. Drain the prefix normally, but give the estimator
    // a fresh baseline and its full three seconds after the analog path settles.
    unsigned captureLimit() const { return prefix+Window; }
    unsigned elapsedSamples(unsigned end) const {
        return end<=prefix ? 0 : end>=captureLimit() ? Window : end-prefix;
    }
    void start(Buffer &work, uint32_t now, unsigned settleMs=0, UartFrame format={}) {
        *this={};
        frame=format;
        state=State::Listening;
        buf=&work;
        since=now;
        prefix=settleMs*1000u;
        work.estimator.reset();
    }
    bool expired(uint32_t now) const { return uint32_t(now-since)>=captureLimit()/1000u; }
    void fail(State why) { state=why; suggested=0; buf=nullptr; }
    bool full() const { return count==Capacity; }
    void sample(unsigned at, bool high) {
        if (!listening() || full() || at<prefix || at>=captureLimit()) return;
        at-=prefix;
        if (level<0) { level=high; return; }
        if (level==high) return;
        level=high;
        buf->edges[count++]={at,uint8_t(high),0};
    }
    void finish(unsigned end) {
        if (!listening()) return;
        auto &w=*buf;
        buf=nullptr;
        if (!count) return fail(State::Silent);
        if (count<9) return fail(State::Short);
        if (full()) end=w.edges[count-1].index+1;
        if (end>Window) end=Window;
        w.estimator.feed(w.edges,count);
        auto q=w.estimator.pointsQ16();
        // At 115200 one sample is 11.5% of a bit. Refine the stock 32-run
        // estimate over the full bounded capture, ignoring idle gaps.
        if (q) {
            uint64_t points=0;
            unsigned bits=0;
            for (unsigned i=1;i<count;++i) {
                const auto dt=uint64_t(w.edges[i].index-w.edges[i-1].index)<<16;
                if (dt>frame.bits()*q) continue;
                const auto k=unsigned((dt+q/2)/q);
                const auto ideal=k*q;
                if (k && (dt>ideal ? dt-ideal : ideal-dt)<=q/4) {
                    points+=dt;
                    bits+=k;
                }
            }
            if (bits>=32) q=points/bits;
        }
        using namespace decoding::protocols;
        CharacterFormat fmt{uint8_t(frame.data()),frame.parity()==1 ? Parity::Odd :
                            frame.parity()==2 ? Parity::Even : Parity::None,uint8_t(2*frame.stops())};
        if (!q || w.estimator.undersampled() || !w.validator.begin(q,fmt,false,{1000000,1}))
            return fail(State::Noise);
        w.validator.feed(w.edges,count);
        w.validator.finish(end);
        const auto hint=w.validator.result();
        good=hint.valid;
        bad=hint.invalid;
        if (!hint.confirmed) return fail(hint.passing>1 ? State::Ambiguous :
                                         good<3 && !bad ? State::Short : State::Noise);
        measured=hint.baud;
        suggested=measured;
        // 0.8% windows are disjoint even at 74880 and 76800.
        auto snap=[&](unsigned rate) {
            const unsigned delta=rate>measured ? rate-measured : measured-rate;
            if (delta*125u<=rate) suggested=rate;
        };
        for (auto rate:BridgeRate::standard) snap(rate);
        for (auto rate:BridgeRate::extra) snap(rate);
        if (!BridgeRate::valid(suggested)) return fail(State::Range);
        state=State::Stable;
    }
private:
    Buffer *buf=nullptr;
    uint32_t since=0, prefix=0;
    int level=-1;
};
static_assert(sizeof(BridgeDetect::Buffer)<=3072);
}
