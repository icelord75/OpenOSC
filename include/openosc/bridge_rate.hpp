#pragma once
#include "openosc/generator/waveform.hpp"
#include "openosc/ui/editors/frequency_editor.hpp"
#include "openosc/uart_frame.hpp"

namespace openosc {
// The applied rate survives MODE changes in RAM. Only the OFF screen edits it.
struct BridgeRate {
    static constexpr unsigned standard[] = {300,600,1200,2400,4800,9600,19200,38400,57600,115200};
    static constexpr unsigned extra[] = {14400,28800,31250,74880,76800};
    enum class Page : uint8_t { Closed, Standard, Custom, Number, Pc };
    Page page = Page::Closed;
    unsigned cursor = 0;
    bool rejected = false;
    unsigned value() const { return pc_ ? pcRate_ : applied_; }
    bool pc() const { return pc_; }
    UartFrame frame() const { return pc_ ? pcFrame_ : manualFrame_; }
    void commitPc(unsigned baud, UartFrame format = {}) {
        if (pc_ && valid(baud)) { pcRate_ = baud; pcFrame_ = format; }
    }
    UartFrame draft{}, saved{};
    bool framing = false;
    unsigned field = 0;
    void editFrame() {
        saved = draft;
        field = 0;
        framing = true;
    }
    void changeField(int direction) {
        if (field == 0) draft.id = (draft.id+6)%12;
        else if (field == 1) {
            const unsigned next = (draft.parity() + (direction>0 ? 2 : 1)) % 3;
            draft.id = (draft.data()==7 ? 6 : 0) + 2*next + draft.stops()-1;
        } else draft.id ^= 1;
    }
    bool pcPage() const { return page == Page::Pc; }
    void source() {
        if (pcPage()) page = Page::Standard;
        else if (page == Page::Standard) page = Page::Pc;
        rejected = false;
    }
    bool editing() const { return page != Page::Closed; }
    bool numeric() const { return page == Page::Number; }
    bool custom() const { return page == Page::Custom; }
    unsigned count() const { return custom() ? sizeof extra/sizeof *extra : sizeof standard/sizeof *standard; }
    unsigned item(unsigned i) const { return i >= count() ? 0 : (custom() ? extra[i] : standard[i]); }
    bool action() const { return !pcPage() && !numeric() && cursor == count(); }
    unsigned preview() const { return pcPage() ? pcRate_ : numeric() ? unsigned(editor_.value()/1000) : item(cursor); }
    void open() {
        rejected = false;
        page = Page::Standard;
        draft = manualFrame_;
        locate(applied_);
        if (action() && !pc_) enterCustom();
    }
    void cancel() { framing = false; page = Page::Closed; rejected = false; }
    void back() {
        if (framing) { draft = saved; framing = false; return; }
        rejected = false;
        if (numeric()) page = Page::Custom;
        else if (custom()) { page = Page::Standard; cursor = count(); }
        else cancel();
    }
    void step(int direction) {
        if (!editing() || pcPage()) return;
        rejected = false;
        if (framing) field = (field + (direction>0 ? 1 : 2))%3;
        else if (numeric()) editor_.adjust(-direction);
        else if (direction < 0 && cursor) --cursor;
        else if (direction > 0 && cursor < count()) ++cursor;
    }
    // Whole units in the stock editor are thousandths internally. Hide its seventh digit.
    unsigned digit() const {
        unsigned pos = 5;
        for (auto n=editor_.step(); n>1000; n/=10) --pos;
        return pos;
    }
    void move(int direction) {
        if (numeric() && (direction>0 || digit()>0)) editor_.move(direction);
    }
    void edit() {
        if (!custom()) return;
        const unsigned seed = action() ? (last_ ? last_ : applied_) : preview();
        editor_.begin(seed*1000u,115200000,300000,true);
        page = Page::Number;
        rejected = false;
    }
    bool lockManual(unsigned rate, uint32_t timerClock) {
        TimerPlan plan;
        if (!calculate(rate,timerClock,plan)) return false;
        manualFrame_ = frame();
        applied_ = last_ = rate;
        pc_ = false;
        cancel();
        return true;
    }
    void accept(uint32_t timerClock) {
        if (!editing()) return;
        if (framing) { framing = false; return; }
        if (action()) {
            if (custom()) edit();
            else enterCustom();
            return;
        }
        const unsigned rate = preview();
        TimerPlan plan;
        if (!calculate(rate,timerClock,plan)) { rejected = true; return; }
        if (numeric()) last_ = rate;
        pc_ = pcPage();
        if (!pc_) { applied_ = rate; manualFrame_ = draft; }
        cancel();
    }
private:
    UartFrame manualFrame_{}, pcFrame_{};
    bool pc_ = true;
    unsigned applied_ = 115200, last_ = 0, pcRate_ = 115200;
    ui::FrequencyEditor editor_;
    void locate(unsigned rate) {
        cursor = 0;
        while (cursor<count() && item(cursor)!=rate) ++cursor;
    }
    void enterCustom() {
        page = Page::Custom;
        draft = manualFrame_;
        locate(applied_);
        if (action() && applied_ != last_) cursor = 0;
    }
public:
    // A long timer search can leave another DMA batch behind the first one.
    // Decode only while idle, with IRQs enabled. Leave room for the final check.
    template<class Decode, class Lag>
    static bool catchUp(Decode decode, Lag lag) {
        for (unsigned pass=0; pass<8; ++pass) {
            if (!decode()) return false;
            if (lag() <= 12) return true;
        }
        return false;
    }

    // Called with interrupts masked. Never wait for DMA to stop advancing.
    template<class High>
    static bool quietTail(uint64_t consumed, uint64_t available, High high) {
        const auto count = available - consumed;
        if (count > 32) return false; // Also rejects a regressing DMA cursor.
        for (unsigned i=0; i<unsigned(count); ++i)
            if (!high(unsigned(consumed)+i)) return false;
        return true;
    }
    static constexpr bool valid(uint32_t rate) { return rate >= 300 && rate <= 115200; }
    static bool calculate(unsigned rate, uint32_t timerClock, TimerPlan &plan) {
        if (!valid(rate) || !TimerPlan::calculate(timerClock,{rate,1},plan,
                generator::DacCapabilities::minimumDivider(timerClock))) return false;
        const double actual = plan.actualHz.value();
        return actual >= rate*0.999 && actual <= rate*1.001;
    }
    static uint32_t hostRate(const uint8_t *line, unsigned size) {
        if (!line || size != 7 || !UartFrame::supported(line)) return 0;
        return uint32_t(line[0]) | (uint32_t(line[1])<<8) | (uint32_t(line[2])<<16) | (uint32_t(line[3])<<24);
    }
    static constexpr uint16_t timeoutMs(unsigned bytes, uint32_t rate, UartFrame frame = {}) {
        if (!valid(rate) || !bytes || bytes > 64) return 0;
        const unsigned ms = ((frame.bits() * bytes + 8) * 1000 + rate - 1) / rate;
        const unsigned margin = (ms + 9) / 10;
        return uint16_t(ms + (margin < 10 ? 10 : margin));
    }
};
}
