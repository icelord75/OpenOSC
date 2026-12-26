#pragma once
#include "openosc/generator/arbitrary.hpp"
#include "openosc/platform/resources.hpp"

namespace openosc::generator {
struct BridgeTx;
// Whom the DAC stream's bus load concerns (Q-14): told before the stream's first BDMA request, on
// every start (enable, a configure or retime while enabled). False keeps the stream off (Busy).
class BusClient {
public:
    virtual bool dacStreamStarting() = 0;
protected:
    ~BusClient() = default;
};
class Output {
public:
    explicit Output(PeripheralResources &resources);
    ~Output() { disable(); }
    void attach(BusClient &client) { client_ = &client; }
    bool configure(const Settings &settings);
    bool enable();
    void disable();
    void service();
    int16_t uartSend(const char *hex);
    const char *uartState() const;
    // DataAccess holds the combined jack/BDMA lease until stopBridge succeeds.
    bool bridgeAvailable() const {
        return !bridgeActive_ && !enabled_ && !sending_ && !lease_.valid() &&
               banks_.staged() == ArbitraryBanks::None;
    }
    bool beginBridge(const PeripheralLease &lease, unsigned baud);
    bool stopBridge();
    bool bridgeReady() const { return bridgeActive_ && status_ == DataStatus::Ok; }
    bool prepareBridge(const uint8_t *bytes, unsigned count);
    bool launchBridge();
#ifdef OPENOSC_BRIDGE_CHAIN
    bool retimeBridge(unsigned baud, const TimerPlan &timer);
    bool prepareChain(BridgeTx &tx, unsigned slot, const uint8_t *bytes, unsigned count);
#endif
#ifdef OPENOSC_BRIDGE_DIAG
    bool restartTimes(uint32_t &end, uint32_t &next) const;
#endif
    // The calibration reference (GitHub #32) while the output is OFF: `allowed` is the instrument's
    // policy each pass (DataAccess::referenceAllowed: Scope, nothing stopping or calibrating, the jack
    // not the DMM serial output's). It runs TIM13 only (no DAC, no BDMA: no bus load) on a lease of the
    // jack alone; enable() takes the jack over, disable() and every stop end it, and a new pass may
    // start it again. OFF stays OFF for the user: enabled(), offConfirmed() and the settings are the
    // user's; the reference never changes them. After a fault, a failed halt or a refused ON nothing
    // starts by itself: the jack stays quiet until the user's explicit disable(); a clock change
    // (suspendForClock) keeps that.
    // While the instrument is active, hold an otherwise unused STM32 jack low. Explicit
    // handoff, clock changes and shutdown release the pin before another owner takes PA6.
    void reference(bool allowed, bool parkIdle = false);
    void unpowered() {} // ZT706S module only (ModuleOutput).
    void powered(uint32_t) {}
    bool referenceActive() const { return referenceOn_; }
    // After a core clock change, with the output disabled: the timer plan is computed again from
    // the new APB1 timer clock for the same settings, and the output enabled again if `enable`.
    // A setting with no plan at the new clock (above its DAC limit) stays off with fault Limit.
    // The clock is read here (also for retime(false): the limits and timerHz follow the new clock).
    bool retime(bool enable) { readClock(); configured_ = false; return !enable || this->enable(); }
    // A run-mode change: TIM6/TIM13 run from PLL1, so the output stops and retime() plans it again.
    bool suspendForClock() { const bool held = referenceHeld_; disable(); referenceHeld_ = held; return !enabled_; }
    bool clockBusy() const { return bridgeActive_ || sending_; }
    bool offConfirmed() const { return !enabled_ && !bridgeActive_; } // The DAC/PWM halted is off.
    // Started and running: not after a halt that failed (BDMA would not stop: the state is unknown).
    bool onConfirmed() const { return enabled_ && status_ == DataStatus::Ok; }
    bool enabled() const { return enabled_; }
    bool busy() const { return sending_; }
    bool recovering() const { return false; } // No retries of its own: a start goes through or is refused at once.
    // BDMA to the DAC shares the AHB with the GPIOD reads: at full speed requests are lost and the
    // record overruns at no fixed DAC rate (1 kHz fails, 1.5 kHz does not), so capture slows down
    // whenever the DAC streams. PWM output needs no DMA.
    bool loadsBus() const { return bridgeActive_ || (enabled_ && !plan_.pwm); }
    DataStatus status() const { return status_; }
    const Settings &settings() const { return settings_; }
    const OutputPlan &plan() const { return plan_; }
    // `timerHz`: the APB1 timer clock TIM6 runs at, which the DAC limits follow (DacCapabilities). Read
    // at the boundaries (configure, enable, retime, the reference's start), not by each snapshot.
    Snapshot snapshot() const {
        return {settings_, plan_, status_, enabled_, timerHz_, faults_, fault_, banks_.points(), banks_.source(), banks_.revision(), banks_.samples()};
    }
    uint32_t timerHz() const { return timerHz_; }
    // The Arbitrary waveform (GitHub #175, docs/AWG.md). One owner at a time stages a new waveform
    // (beginArbitrary, putArbitrary) in a bank nothing plays from; commitArbitrary makes it the loaded
    // one and, while Arbitrary plays, plays it at once (a start that fails brings the previous waveform
    // and plan back). A setting of another shape that needs the stage's bank takes it: that commit
    // fails. Samples live in RAM only: after a reset nothing is loaded and an Arbitrary output stays
    // off (enable() refuses, NoData) until a waveform is committed.
    ArbitraryBanks::Stage beginArbitrary(const void *owner, ArbitraryBanks::Table *scratch = nullptr);
    bool putArbitrary(const void *owner, unsigned index, uint16_t code) { return banks_.put(owner, index, code); }
    enum class Commit : uint8_t { Done, Lost, Refused };
    // A nonzero selectRate selects Arbitrary and its new rate in the same transition as the table.
    Commit commitArbitrary(const void *owner, unsigned points, ArbitrarySource source, uint32_t selectRate = 0);
    bool savedArbitrary(uint32_t revision) { return banks_.saved(revision); }
    void abortArbitrary(const void *owner) { banks_.abort(owner); }
    bool holdsArbitrary(const void *owner) const { return banks_.holds(owner); }
    const uint16_t *arbitrarySamples() const { return banks_.samples(); } // points() codes; null: none.

private:
    void stepSweep();
    uint32_t sweepLast_ = 0, sweepElapsed_ = 0, sweepShown_ = 0;
    bool sending_ = false, sent_ = false;
    bool readClock();
    bool replan(const Settings &settings); // configure() without its same-settings shortcut.
    unsigned playing() const { return enabled_ && !plan_.pwm ? activeBank_ : ArbitraryBanks::None; }
    bool apply() { return apply(plan_, activeBank_); }
    bool apply(const OutputPlan &plan, unsigned bank);
    bool pauseDac();
    void armBurst(const uint16_t *burst, unsigned count, uint16_t high);
    bool launchBurst();
    bool bridgeActive_ = false, prepared_ = false;
    unsigned bridgeBank_ = 0, bridgeBaud_ = 0;
    uint32_t burstAt_ = 0;
#ifndef OPENOSC_BRIDGE_CHAIN
    uint16_t burstTimeoutMs_ = 0;
#endif
    bool halt();
    void releaseStopped();
    bool startReference();
    void stopReference();
    void stopped(OutputFault fault); // A stop the output made by itself: counted, for one report each.
    PeripheralResources &resources_;
    BusClient *client_ = nullptr;
    PeripheralLease lease_;
    Settings settings_;
    OutputPlan plan_;
    unsigned activeBank_ = 0;
    ArbitraryBanks banks_;
    bool configured_ = false, enabled_ = false;
    PeripheralLease referenceLease_; // The jack alone, while the reference drives it or it is held low.
    bool referenceOn_ = false, parked_ = false;
    bool referenceHeld_ = false; // A fault or refusal since the last explicit OFF: no reference.
    uint32_t timerHz_ = 0; // The clock last read at a boundary (readClock).
    DataStatus status_ = DataStatus::NoData;
    uint32_t faults_ = 0;
    OutputFault fault_ = OutputFault::None;
};
} // namespace openosc::generator
