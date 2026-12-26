#pragma once
#include <cstdint>
#include <cstring>

namespace openosc::usb {
// Single request/reply, EOM framed. No dispatch or string parsing under the USB lock.
class BridgeDebug {
public:
    enum Command { None, Invalid, Busy, Stat, Hex, Txt, Hold, Live, Up, Down, Stop };
    bool feed(uint8_t byte, uint32_t) {
        if (pending_ || available() || !byte || used_ == sizeof input_-1) bad_ = true;
        else input_[used_++] = char(byte);
        return true;
    }
    bool endMessage(uint32_t) {
        if (pending_ || available()) bad_ = true;
        pending_ = true;
        return true;
    }
    void abortInput() { pending_ = bad_ = false; used_ = 0; }
    void discardOutput() {
        if (pending_) abortInput();
        stopping_ = false;
        pos_ = size_ = 0;
        ++generation_;
    }
    void reset() { abortInput(); discardOutput(); limited_ = false; }
    void armStop(uint32_t now) {
        stopAt_ = now;
        stopping_ = true;
        reply("OK\n");
    }
    bool stopping() const { return stopping_; }
    // Reading into the USB DMA buffer alone is not a delivery confirmation.
    bool finishStop(uint32_t now, bool delivered, bool idle) {
        if (!stopping_) return false;
        if (uint32_t(now-stopAt_) >= 1000) { discardOutput(); return false; }
        if (!idle) { stopping_ = false; return false; }
        if (available() || !delivered) return false;
        stopping_ = false;
        return true;
    }
    Command take(uint32_t now) {
        if (stopping_) return None;
        if (!pending_ || available()) return None;
        Command command = Invalid;
        if (limited_ && uint32_t(now-last_) < 50) command = Busy;
        else {
            limited_ = true;
            last_ = now;
            if (used_ && input_[used_-1]=='\n') --used_;
            if (used_ && input_[used_-1]=='\r') --used_;
            input_[used_] = 0;
            static constexpr const char *names[] = {"BR:STAT?", "BR:HEX?", "BR:TXT?",
                "BR:HOLD?", "BR:LIVE?", "BR:UP?", "BR:DOWN?", "BR:STOP?"};
            if (!bad_) for (unsigned i=0; i<sizeof names/sizeof *names; ++i)
                if (!std::strcmp(input_,names[i])) command = Command(Stat+i);
        }
        abortInput();
        return command;
    }
    void reply(const char *s) {
        if (available()) return;
        pos_ = 0;
        size_ = std::strlen(s);
        if (size_ > sizeof output_) { s = "ERR\n"; size_ = 4; }
        std::memcpy(output_,s,size_);
        ++generation_;
    }
    size_t available() const { return size_-pos_; }
    uint32_t outputGeneration() const { return generation_; }
    size_t read(uint8_t *out, size_t n) {
        if (n > available()) n = available();
        std::memcpy(out,output_+pos_,n);
        pos_ += n;
        return n;
    }
private:
    char input_[20]{}, output_[160]{};
    size_t used_=0, pos_=0, size_=0;
    uint32_t generation_=0, last_=0;
    uint32_t stopAt_=0;
    bool stopping_=false;
    bool bad_=false, pending_=false, limited_=false;
};

// Switch only across USB teardown. A class CLEAR resets the active parser, never the route.
template<class Engine> struct DebugRouter {
    Engine &normal;
    BridgeDebug debug;
    bool enabled = false;
    explicit DebugRouter(Engine &e) : normal(e) {}
    bool feed(uint8_t b,uint32_t t) { return enabled ? debug.feed(b,t) : normal.feed(b,t); }
    bool endMessage(uint32_t t) { return enabled ? debug.endMessage(t) : normal.endMessage(t); }
    void abortInput() { enabled ? debug.abortInput() : normal.abortInput(); }
    void discardOutput() { enabled ? debug.discardOutput() : normal.discardOutput(); }
    void reset() { enabled ? debug.reset() : normal.reset(); }
    size_t available() { return enabled ? debug.available() : normal.available(); }
    size_t unstaged() { return enabled ? 0 : normal.unstaged(); }
    uint32_t outputGeneration() { return enabled ? debug.outputGeneration() : normal.outputGeneration(); }
    size_t read(uint8_t *out,size_t n) { return enabled ? debug.read(out,n) : normal.read(out,n); }
};
}
