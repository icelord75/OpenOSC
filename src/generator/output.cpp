#ifdef OPENOSC_BRIDGE_IRQ_DIAG
#include "openosc/generator/bridge_irq.hpp"
#endif
#include "openosc/bridge_rate.hpp"
#include "openosc/generator/output.hpp"
#include <cmath>
#include "openosc/platform/board.hpp"
#include "openosc/platform/interrupts.hpp"
#include "openosc/generator/uart_once.hpp"
#ifdef OPENOSC_BRIDGE_CHAIN
#include "openosc/generator/bridge_tx.hpp"
#endif

namespace openosc::generator {
namespace {
constexpr uint16_t BridgeHigh = 4095; // Bench DAC code, not a calibrated voltage.
alignas(32) uint16_t tables[2][1024] __attribute__((section(".generator")));
// The jack's PWM timer on PA6: the user's square output and the calibration reference, one setup.
// Both are 16-bit APB1 timers with the same CR1, CCMR1, CCER and CCR1 fields.
#ifdef OPENOSC_GD32H737
// GD32H737 PA6 has no DAC output, and its one timer output is TIMER2_CH0 (TIM3, AF2). The DAC
// stream's TIM6 update, DAC2 and BDMA2 have no counterpart on this pin: only PWM plays.
constexpr bool DacStream = false;
constexpr uint32_t PwmAlternate = GPIO_AF2_TIM3;
TIM_TypeDef *pwmTimer() { return TIM3; }
void enablePwmTimer() { __HAL_RCC_TIM3_CLK_ENABLE(); }
#else
constexpr bool DacStream = true;
constexpr uint32_t PwmAlternate = GPIO_AF9_TIM13;
TIM_TypeDef *pwmTimer() { return TIM13; }
void enablePwmTimer() { __HAL_RCC_TIM13_CLK_ENABLE(); }
#endif
// BDMA2 channel 0 is exclusively leased by this generator. Keep TC latched
// for service(). No circular reload, even if this interrupt is delayed.
void uartEnd() {
    if (DacStream) TIM6->CR1 &= ~TIM_CR1_CEN;
    BDMA2_Channel0->CCR &= ~(BDMA_CCR_TCIE | BDMA_CCR_TEIE);
    NVIC_DisableIRQ(BDMA2_Channel0_IRQn);
    __DSB();
}
#ifdef OPENOSC_BRIDGE_DIAG
// Separate vector: service() also calls uartEnd() and must never overwrite TC time.
volatile uint32_t tcCycle;
volatile bool tcSeen;
uint32_t previousTc, nextStart;
bool previousSeen;
void bridgeEnd() {
    const uint32_t now = DWT->CYCCNT;
    uartEnd();
    const auto flags = BDMA2->ISR;
    if ((flags & (BDMA_FLAG_TC0 | BDMA_FLAG_TE0)) == BDMA_FLAG_TC0) {
        tcCycle = now;
        tcSeen = true;
    }
}
#endif
#ifdef OPENOSC_BRIDGE_CHAIN
// One exclusive BDMA lease. Attach after stopping the initial HIGH loop.
// While installed only this vector consumes TC, including the idle transition.
BridgeTx *volatile chainOwner = nullptr;
uint16_t *chainTable = nullptr;
bool chainError() {
    return (BDMA2->ISR & BDMA_FLAG_TE0) || (DAC2->SR & DAC_SR_DMAUDR1);
}
void startChain(BridgeTx &tx, bool irq) {
    const unsigned slot = tx.slot;
    TIM6->CNT = 0;
    DAC2->DHR12R1 = BridgeHigh;
    BDMA2_Channel0->CM0AR = uint32_t(reinterpret_cast<uintptr_t>(chainTable + slot * BridgeTx::Stride));
    BDMA2_Channel0->CNDTR = tx.samples[slot];
    BDMA2_Channel0->CCR = BDMA_CCR_DIR | BDMA_CCR_MINC | BDMA_CCR_PSIZE_0 |
        BDMA_CCR_MSIZE_0 | BDMA_CCR_TCIE | BDMA_CCR_TEIE;
    __DMB();
    BDMA2_Channel0->CCR |= BDMA_CCR_EN;
    TIM6->CR1 |= TIM_CR1_CEN;
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_TMC)
    const uint32_t cycles = DWT->CYCCNT;
#else
    constexpr uint32_t cycles = 0;
#endif
    tx.started(cycles, Board::milliseconds(), irq);
}
void chainEnd() {
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
    const uint32_t before = irqProbe.sequence;
#endif
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_TMC)
    const uint32_t start = DWT->CYCCNT;
#else
    constexpr uint32_t start = 0;
#endif
    auto *tx = chainOwner;
    const auto flags = BDMA2->ISR;
    if (!tx || !(flags & (BDMA_FLAG_TC0 | BDMA_FLAG_TE0))) return;
    if (DacStream) TIM6->CR1 &= ~TIM_CR1_CEN;
    BDMA2_Channel0->CCR &= ~(BDMA_CCR_EN | BDMA_CCR_TCIE | BDMA_CCR_TEIE);
    __DSB();
    const bool error = (flags & BDMA_FLAG_TE0) || chainError() ||
                       (BDMA2_Channel0->CCR & BDMA_CCR_EN) || BDMA2_Channel0->CNDTR;
    BDMA2->IFCR = BDMA_FLAG_GL0;
    __DSB();
    if (error || !tx->active) tx->fault = true;
    else if (tx->complete(start)) startChain(*tx, true);
#ifdef OPENOSC_BRIDGE_DIAG
    const uint32_t end = DWT->CYCCNT;
    const auto elapsed = uint32_t(end - start);
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
    irqProbe.finish(before, start, end);
#endif
    if (elapsed > tx->irqMax) tx->irqMax = elapsed;
#endif
}
#endif
void startPwm(const OutputPlan &plan, unsigned dutyPermille) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    enablePwmTimer();
    TIM_TypeDef *timer = pwmTimer();
    timer->CR1 = 0;
    timer->PSC = plan.timer.prescaler;
    timer->ARR = plan.timer.reload;
    timer->CCR1 = plan.compare;
    timer->CCMR1 = (6U << 4) | TIM_CCMR1_OC1PE;
    if (dutyPermille == 0)
        timer->CCMR1 = 4U << 4;
    if (dutyPermille == 1000)
        timer->CCMR1 = 5U << 4;
    timer->CCER = TIM_CCER_CC1E;
    timer->EGR = TIM_EGR_UG;
    timer->SR = 0;
    GPIO_InitTypeDef gpio{};
    gpio.Pin = GPIO_PIN_6;
    gpio.Pull = GPIO_NOPULL;
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = PwmAlternate;
    HAL_GPIO_Init(GPIOA, &gpio);
    timer->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
}
void stopPwm() {
    TIM_TypeDef *timer = pwmTimer();
    timer->CR1 &= ~TIM_CR1_CEN;
    timer->CCER = 0;
}
// The DAC stream: TIM6 updates, DAC2 and its BDMA2 channel. False while the channel would not disable.
bool stopStream() {
    if (DacStream) TIM6->CR1 &= ~TIM_CR1_CEN;
    DAC2->CR = 0;
    BDMA2_Channel0->CCR &= ~BDMA_CCR_EN;
    for (unsigned wait = 0; (BDMA2_Channel0->CCR & BDMA_CCR_EN) && wait < 10000; ++wait)
        __NOP();
    if (BDMA2_Channel0->CCR & BDMA_CCR_EN)
        return false;
    BDMA2->IFCR = BDMA_FLAG_GL0;
    return true;
}
void floatJack() {
    GPIO_InitTypeDef pin{};
    pin.Pin = GPIO_PIN_6;
    pin.Mode = GPIO_MODE_ANALOG;
    HAL_GPIO_Init(GPIOA, &pin);
}
}
// The APB1 timer clock read at a boundary (a setting, ON, retime, the reference's start), never each
// pass: it is an RCC (SRD) read path the capture DMA shares (GitHub #33). True when it moved since the
// last read; a plan made at the clock before is then stale.
bool Output::readClock() {
    const uint32_t hz = TimerClock::apb1();
    const bool moved = hz != timerHz_;
    timerHz_ = hz;
    return moved;
}
Output::Output(PeripheralResources &resources) : resources_(resources), banks_(tables) {}
bool Output::configure(const Settings &settings) {
    if (bridgeActive_ || sending_) return false;
    if (readClock()) configured_ = false; // Planned at another clock: not the same any more.
    // Editing an inactive section must not interrupt the DAC or restart a sweep.
    if (configured_ && settings.valid() && settings_.sameWave(settings) && settings_.program.sameOutput(settings.program)) {
        settings_.program = settings.program;
        settings_.scale = settings.scale;
        return true;
    }
    return replan(settings);
}
bool Output::replan(const Settings &settings) {
    const bool arbitrary = settings.arbitrary();
    if (arbitrary && !banks_.loaded()) {
        // Selected with no waveform (after a reset): kept as asked, off until one is committed. Not
        // while the output is on: what plays stays.
        if (enabled_ || !settings.valid() || !DacCapabilities::plays(settings)) return false;
        settings_ = settings; plan_ = {}; configured_ = false; status_ = DataStatus::NoData;
        return true;
    }
    OutputPlan plan;
    if (!OutputPlan::calculate(settings, timerHz_, plan, banks_.points()))
        return false;
    // A built table never goes into the loaded waveform's bank; when that leaves it only the bank that
    // plays, the table is built there after the halt (and the previous one again if the start fails).
    const unsigned playingBank = playing();
    const bool table = !arbitrary && !plan.pwm;
    const unsigned next = arbitrary ? banks_.bank() : banks_.tableBank(activeBank_, playingBank);
    const bool inPlace = table && next == playingBank;
    if (table) banks_.claim(next);
    if (table && !inPlace && !WaveTable::build(settings, tables[next], plan.count))
        return false;
    const bool wasEnabled = enabled_;
    if (wasEnabled && !halt())
        return false;
    if (inPlace) WaveTable::build(settings, tables[next], plan.count);
    const auto previousSettings = settings_;
    const auto previousPlan = plan_;
    const auto previousBank = activeBank_;
    const bool wasConfigured = configured_;
    settings_ = settings;
    plan_ = plan;
    activeBank_ = next;
    configured_ = true;
    if (wasEnabled) {
        if (apply()) return true;
        const auto failure = status_;
        if (!halt()) return false;
        settings_ = previousSettings; plan_ = previousPlan; activeBank_ = previousBank; configured_ = wasConfigured;
        if (inPlace && wasConfigured) WaveTable::build(previousSettings, tables[previousBank], previousPlan.count);
        if (wasConfigured && apply()) status_ = failure;
        else status_ = DataStatus::HardwareError;
        releaseStopped();
        if (!enabled_) referenceHeld_ = true;
        return false;
    }
    status_ = DataStatus::Ok;
    return true;
}
bool Output::halt() {
#ifdef OPENOSC_BRIDGE_CHAIN
    if (chainOwner) {
        CriticalSection lock;
        invalidateBridgeTx();
        Interrupts::detach(BDMA2_Channel0_IRQn);
        chainOwner = nullptr;
    }
#endif
    if (sending_) Interrupts::detach(BDMA2_Channel0_IRQn);
    sending_ = sent_ = false;
    if (DacStream) TIM6->CR1 &= ~TIM_CR1_CEN;
    stopPwm();
    if (DacStream && !stopStream()) {
        status_ = DataStatus::HardwareError;
        referenceHeld_ = true;
        return false;
    }
    __DSB();
    enabled_ = false;
    floatJack();
    return true;
}
bool Output::apply(const OutputPlan &plan, unsigned bank) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    enablePwmTimer();
    if (DacStream) {
        __HAL_RCC_TIM6_CLK_ENABLE();
        __HAL_RCC_DAC2_CLK_ENABLE();
        __HAL_RCC_BDMA2_CLK_ENABLE();
    }
    if (!halt())
        return false;
    if (plan.pwm) {
        startPwm(plan, settings_.dutyPermille);
    } else {
        // Settings stay as kept (the boot's restore, the editors): only this ON is refused.
        if (!DacStream) {
            status_ = DataStatus::Unsupported;
            return false;
        }
        // The capture yields the bus first: no BDMA request while it runs above the loaded rate.
        if (client_ && !client_->dacStreamStarting()) {
            status_ = DataStatus::Busy;
            return false;
        }
        floatJack();
        if (!bridgeActive_ && settings_.program.sweeping()) {
            sweepLast_ = sweepShown_ = Board::milliseconds();
            sweepElapsed_ = 0;
            // An ON after OFF always starts at the first endpoint.
            stepSweep();
        }
        TIM6->CR1 = 0;
        TIM6->PSC = plan.timer.prescaler;
        TIM6->ARR = plan.timer.reload;
        TIM6->CR2 = TIM_CR2_MMS_1;
        TIM6->EGR = TIM_EGR_UG;
        TIM6->SR = 0;
        DAC2->MCR = 0;
        // halt() proved the previous transfer stopped. Only constant HIGH may loop.
        if (bridgeActive_) tables[bank][0] = tables[bank][1] = BridgeHigh;
        DAC2->DHR12R1 = tables[bank][0];
        DMAMUX2_Channel0->CCR = BDMA_REQUEST_DAC2_CH1;
        BDMA2_Channel0->CPAR = uint32_t(reinterpret_cast<uintptr_t>(&DAC2->DHR12R1));
        BDMA2_Channel0->CM0AR = uint32_t(reinterpret_cast<uintptr_t>(tables[bank]));
        BDMA2_Channel0->CNDTR = plan.count;
        BDMA2_Channel0->CCR =
            BDMA_CCR_DIR | BDMA_CCR_CIRC | BDMA_CCR_MINC | BDMA_CCR_PSIZE_0 | BDMA_CCR_MSIZE_0;
        DAC2->SR = DAC_SR_DMAUDR1;
        DAC2->CR = DAC_CR_EN1 | DAC_CR_TEN1 | DAC_CR_TSEL1_0 | DAC_CR_TSEL1_2 | DAC_CR_DMAEN1;
        __DMB();
        BDMA2_Channel0->CCR |= BDMA_CCR_EN;
        Board::delay(1);
        TIM6->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
    }
    enabled_ = !bridgeActive_;
    status_ = DataStatus::Ok;
    return true;
}
void Output::stopped(OutputFault fault) {
    fault_ = fault;
    ++faults_;
}
bool Output::enable() {
    if (bridgeActive_) return false;
    if (enabled_)
        return true;
    stopReference(); // The user's output takes the jack and its PWM timer.
    // A clock change no retime() followed (a refused restart's safe clock) leaves a stale plan.
    if (readClock()) configured_ = false;
    // A refused ON (Unsupported, Busy, a failed start) keeps the jack quiet until an explicit OFF.
    referenceHeld_ = true;
    if (settings_.arbitrary() && !banks_.loaded()) { status_ = DataStatus::NoData; return false; } // Nothing to play.
    if (!configured_ && !configure(settings_)) {
        // Only a setting kept from another clock (a run-mode change, the boot's restore) gets here:
        // configure() refuses a new one before it is kept.
        OutputPlan probe;
        if (settings_.valid() && !OutputPlan::calculate(settings_, timerHz_, probe, banks_.points())) {
            status_ = DataStatus::Unsupported;
            stopped(OutputFault::Limit);
        }
        return false;
    }
    if (!lease_.valid() && !resources_.acquire(PeripheralResources::GeneratorDma|PeripheralResources::OutputJack, lease_)) {
        status_ = DataStatus::Busy;
        return false;
    }
    if (apply()) { referenceHeld_ = false; return true; }
    releaseStopped();
    return false;
}
ArbitraryBanks::Stage Output::beginArbitrary(const void *owner, ArbitraryBanks::Table *scratch) {
    if (bridgeActive_ || sending_) return ArbitraryBanks::Stage::Busy;
    const auto stage = banks_.begin(owner, activeBank_, playing(), scratch);
    // The table kept for a later ON of another shape may be the stage's bank: built again then.
    if (stage == ArbitraryBanks::Stage::Ready && banks_.staged() == activeBank_) configured_ = false;
    return stage;
}
Output::Commit Output::commitArbitrary(const void *owner, unsigned points, ArbitrarySource source, uint32_t selectRate) {
    if (banks_.lost(owner)) { banks_.abort(owner); return Commit::Lost; }
    ArbitraryBanks::Undo undo;
    if (!banks_.commit(owner, points, source, undo, playing())) { banks_.abort(owner); return Commit::Refused; }
    if (!selectRate && !settings_.arbitrary()) return Commit::Done; // Kept for when Arbitrary is selected.
    readClock();
    const bool wasEnabled = enabled_;
    auto next = settings_;
    if (selectRate) {
        next.continuous();
        next.shape = Shape::Arbitrary;
        next.arbitrarySamplesPerSecond = selectRate;
    }
    if (replan(next)) return Commit::Done; // Planned for the new points, and playing if it was on.
    if (!wasEnabled && !selectRate) { // Off: kept, planned again at ON (its rate may not play at this clock).
        configured_ = false; plan_ = {};
        return Commit::Done;
    }
    // Restore the previous table too if a manual switch failed after exchanging the codes.
    banks_.rollback(undo);
    return Commit::Refused;
}
// After a start that did not go through: once this output's own DAC stream is confirmed stopped,
// the jack and its DMA go back (the DMM serial output may take them). A halt whose BDMA would not
// disable keeps them: that stream may still be running.
void Output::releaseStopped() {
    if (!enabled_ && (!DacStream || !(BDMA2_Channel0->CCR & BDMA_CCR_EN))) lease_.release();
}
void Output::disable() {
    if (bridgeActive_) { stopBridge(); return; }
    stopReference();
    if (lease_.valid()) {
        if (!halt())
            return;
        lease_.release();
    }
    status_ = DataStatus::Ok;
    referenceHeld_ = false; // The explicit OFF: the reference may drive the jack again.
}
// The reference: the jack's PWM on PA6 (pwmTimer), planned exactly at the APB1 timer clock that runs (the
// factory's PSC from the core MHz is exact only where the timer clock is the core's). Not while the
// user's output or its unfinished halt holds the jack, nor when the jack is leased elsewhere. The
// clock is read once per start: every clock change stops the reference first (suspendForClock, the
// shutdown's disable()), so a running reference never needs it again.
bool Output::startReference() {
    if (referenceOn_ || enabled_ || lease_.valid()) return referenceOn_;
    if (!resources_.acquire(PeripheralResources::OutputJack, referenceLease_)) return false;
    if (readClock()) configured_ = false; // The user's plan too was made at the clock before.
    OutputPlan plan;
    if (!OutputPlan::calculate(referenceSettings(), timerHz_, plan) || !plan.pwm) { referenceLease_.release(); return false; }
    startPwm(plan, referenceSettings().dutyPermille);
    referenceOn_ = true;
    return true;
}
void Output::stopReference() {
    if (!referenceOn_ && !parked_) return;
    if (referenceOn_) stopPwm();
    floatJack();
    referenceOn_ = parked_ = false;
    referenceLease_.release();
}
void Output::reference(bool allowed, bool parkIdle) {
    const bool available = !bridgeActive_ && !enabled_ && !referenceHeld_ && !lease_.valid();
    const bool park = DacStream && available && parkIdle && !allowed;
    if ((park && parked_) || (allowed && available && referenceOn_)) return;
    stopReference();
    if (allowed && available) { startReference(); return; }
#ifndef OPENOSC_GD32H737
    if (park && resources_.acquire(PeripheralResources::OutputJack, referenceLease_)) {
        // A weak pull-down still picks up the 20 kHz scope offset PWM. Clear the latch before
        // connecting the low-side driver. Keep the jack leased until the next handoff.
        __HAL_RCC_GPIOA_CLK_ENABLE();
        GPIOA->BSRR = uint32_t(GPIO_PIN_6) << 16;
        GPIO_InitTypeDef pin{};
        pin.Pin = GPIO_PIN_6;
        pin.Mode = GPIO_MODE_OUTPUT_OD;
        pin.Pull = GPIO_NOPULL;
        pin.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(GPIOA, &pin);
        parked_ = true;
    }
#endif
}
// Keep the waveform bank playing. Use a bounded calculation in the foreground loop:
// the smallest prescaler that fits, then the nearest period. At low rates this
// avoids searching thousands of timer pairs per step.
void Output::stepSweep() {
    const auto &p = settings_.program;
    const double ticks = timerHz_ / (p.frequency(sweepElapsed_) * plan_.count);
    const uint32_t scale = uint32_t(std::ceil(ticks / 65536));
    const uint32_t period = uint32_t(std::lround(ticks / scale));
    if (period < DacCapabilities::minimumDivider(timerHz_) || period > 65536) return;
    auto &timer = plan_.timer;
    timer.prescaler = uint16_t(scale - 1);
    timer.reload = uint16_t(period - 1);
    timer.actualHz = {timerHz_, scale * period};
    if (!enabled_ || sweepLast_ - sweepShown_ >= 100) {
        sweepShown_ = sweepLast_;
        plan_.actualHz = {timerHz_, uint64_t(scale) * period * plan_.count};
    }
    if (DacStream && enabled_) {
        // Both preloads must latch together. Leave the DAC and DMA enabled.
        if (TIM6->PSC != timer.prescaler) {
            TIM6->CR1 |= TIM_CR1_UDIS;
            TIM6->PSC = timer.prescaler;
            TIM6->ARR = timer.reload;
            TIM6->CR1 &= ~TIM_CR1_UDIS;
        } else TIM6->ARR = timer.reload;
    }
}

// A DAC underrun stops the DMA requests for good (the stream must be set up again), a BDMA transfer
// error stops the channel: the output is halted, OFF, HardwareError, and the stop counted once
// (faults(): the UI's toast, SCPI's -240). Never restarted here: the same rate would underrun again,
// and the reference neither (referenceHeld_) until the user's explicit OFF.
const char *Output::uartState() const {
    if (status_ == DataStatus::HardwareError) return "ERROR";
    if (sending_) return "BUSY";
    return sent_ ? "DONE" : "IDLE";
}

bool Output::beginBridge(const PeripheralLease &lease, unsigned baud) {
    if (!BridgeRate::valid(baud)) return false;
    if (!bridgeAvailable() || referenceOn_ || parked_ ||
        !lease.covers(resources_, PeripheralResources::OutputJack | PeripheralResources::GeneratorDma)) return false;
    Settings idle;
    idle.shape = Shape::Arbitrary;
    idle.arbitrarySamplesPerSecond = baud;
    OutputPlan plan;
    readClock();
    configured_ = false; // A built waveform may have occupied the scratch bank.
    if (!OutputPlan::calculate(idle, timerHz_, plan, 2)) return false;
    bridgeBank_ = banks_.tableBank(activeBank_, ArbitraryBanks::None);
    if (bridgeBank_ >= 2 || bridgeBank_ == banks_.bank()) return false;
    bridgeBaud_ = baud;
    bridgeActive_ = true;
    prepared_ = false;
    return apply(plan, bridgeBank_);
}

bool Output::stopBridge() {
    if (!bridgeActive_) return true;
    prepared_ = false;
    if (!halt()) return false;
#ifdef OPENOSC_BRIDGE_CHAIN
    NVIC_ClearPendingIRQ(BDMA2_Channel0_IRQn);
#endif
    bridgeActive_ = false;
    return true;
}

bool Output::prepareBridge(const uint8_t *bytes, unsigned count) {
    if (!bridgeReady() || sending_) return false;
    prepared_ = false;
    if (!pauseDac()) return false;
    auto &burst = tables[bridgeBank_];
    const unsigned samples = uartBytes(bytes, count, BridgeHigh, burst);
    if (!samples) return false;
#ifndef OPENOSC_BRIDGE_CHAIN
    burstTimeoutMs_ = BridgeRate::timeoutMs(count, bridgeBaud_);
#endif
    armBurst(burst, samples, BridgeHigh);
    prepared_ = true;
    return true;
}

#ifdef OPENOSC_BRIDGE_CHAIN
// Called under the USB generation lock with both queues empty. Before the
// first byte TIM6 clocks circular HIGH. Between bursts it is stopped at HIGH.
bool Output::retimeBridge(unsigned baud, const TimerPlan &timer) {
    if (!bridgeReady() || chainError() || sending_ || prepared_) return false;
    if (chainOwner && (chainOwner->active || chainOwner->ready || chainOwner->fault ||
                       (BDMA2_Channel0->CCR & BDMA_CCR_EN))) return false;
    const auto control = TIM6->CR1;
    TIM6->CR1 = control & ~TIM_CR1_CEN;
    // Use enable as TRGO while CEN is low so UG loads the shadow registers
    // without issuing a DAC request into an idle BDMA channel.
    const auto trigger = TIM6->CR2;
    TIM6->CR2 = TIM_CR2_MMS_0;
    TIM6->PSC = timer.prescaler;
    TIM6->ARR = timer.reload;
    TIM6->EGR = TIM_EGR_UG;
    TIM6->SR = 0;
    TIM6->CR2 = trigger;
    TIM6->CR1 = control;
    bridgeBaud_ = baud;
    return true;
}

bool Output::prepareChain(BridgeTx &tx, unsigned slot, const uint8_t *bytes, unsigned n) {
    if (!bridgeReady() || slot > 1 || !n || n > BridgeTx::Block) return false;
    if (!chainOwner) {
        if (!pauseDac()) return false;
        chainTable = tables[bridgeBank_];
        CriticalSection lock;
        if (!Interrupts::attach(BDMA2_Channel0_IRQn, chainEnd, 1)) return false;
        chainOwner = &tx;
    }
    if (chainOwner != &tx || tx.fault) return false;
    tx.timeoutMs[slot] = BridgeRate::timeoutMs(n, bridgeBaud_, tx.frame);
    tx.samples[slot] = uartBytes(bytes, n, BridgeHigh, chainTable + slot * BridgeTx::Stride,
                                 BridgeTx::Stride, tx.frame);
    return tx.samples[slot] != 0;
}
#endif
bool Output::launchBridge() {
#ifdef OPENOSC_BRIDGE_CHAIN
    // Called inside the USB generation/format critical section.
    auto *tx = chainOwner;
    if (!bridgeReady() || !tx) return false;
    if (tx->fault || tx->ready || tx->orphan || chainError() ||
        (!tx->active && (BDMA2_Channel0->CCR & BDMA_CCR_EN))) {
        tx->fault = true;
        return false;
    }
    __DMB();
    if (tx->publish()) startChain(*tx, false);
    return true;
#else
    if (!prepared_ || !bridgeReady() || sending_) return false;
    prepared_ = false;
    return launchBurst();
#endif
}

int16_t Output::uartSend(const char *hex) {
    // Arm explicitly with a constant, nonzero AWG at one sample per bit.
    // Neither OUTP ON nor a clock change can replay the scratch bank.
    if (!onConfirmed() || sending_ || !settings_.arbitrary() || !banks_.loaded() ||
        banks_.staged() != ArbitraryBanks::None || settings_.arbitrarySamplesPerSecond != 115200)
        return -221;
    const auto *idle = banks_.samples();
    for (unsigned i = 1; i < banks_.points(); ++i)
        if (idle[i] != idle[0]) return -221;
    if (!idle[0]) return -221;
    auto &burst = tables[banks_.bank() ^ 1U];
    const auto count = uartOnce(hex, idle[0], burst);
    if (!count) return -224;
    if ((BDMA2->ISR & BDMA_FLAG_TE0) || (DAC2->SR & DAC_SR_DMAUDR1)) return -240;

    if (!pauseDac()) return -240;
    armBurst(burst, count, idle[0]);
    return launchBurst() ? 0 : -240;
}

// Keep the DAC at HIGH. Neither the encoder nor another start may race BDMA.
bool Output::pauseDac() {
    if (DacStream) TIM6->CR1 &= ~TIM_CR1_CEN;
    BDMA2_Channel0->CCR &= ~BDMA_CCR_EN;
    for (unsigned i = 0; (BDMA2_Channel0->CCR & BDMA_CCR_EN) && i < 10000; ++i)
        __NOP();
    if ((BDMA2_Channel0->CCR & BDMA_CCR_EN) || (BDMA2->ISR & BDMA_FLAG_TE0) ||
        (DAC2->SR & DAC_SR_DMAUDR1)) {
        status_ = DataStatus::HardwareError;
        return false;
    }
    BDMA2->IFCR = BDMA_FLAG_GL0;
    __DSB();
    return true;
}
void Output::armBurst(const uint16_t *burst, unsigned count, uint16_t high) {
    TIM6->CNT = 0;
    DAC2->DHR12R1 = high;
    BDMA2_Channel0->CM0AR = uint32_t(reinterpret_cast<uintptr_t>(burst));
    BDMA2_Channel0->CNDTR = count;
    BDMA2_Channel0->CCR = BDMA_CCR_DIR | BDMA_CCR_MINC | BDMA_CCR_PSIZE_0 |
                          BDMA_CCR_MSIZE_0 | BDMA_CCR_TCIE | BDMA_CCR_TEIE;
}
#ifdef OPENOSC_BRIDGE_DIAG
bool Output::restartTimes(uint32_t &end, uint32_t &next) const {
    end = previousTc;
    next = nextStart;
    return previousSeen;
}
#endif
bool Output::launchBurst() {
    auto handler = uartEnd;
#ifdef OPENOSC_BRIDGE_DIAG
    // Bridge launch holds the CDC critical section and the old IRQ is detached.
    if (bridgeActive_) {
        previousSeen = tcSeen;
        previousTc = tcCycle;
        tcSeen = false;
        handler = bridgeEnd;
    }
#endif
    if (!Interrupts::attach(BDMA2_Channel0_IRQn, handler, 1)) {
        status_ = DataStatus::HardwareError;
        return false;
    }
    sent_ = false;
    sending_ = true;
    burstAt_ = Board::milliseconds();
    __DMB();
    BDMA2_Channel0->CCR |= BDMA_CCR_EN;
    TIM6->CR1 |= TIM_CR1_CEN;
#ifdef OPENOSC_BRIDGE_DIAG
    if (bridgeActive_) nextStart = DWT->CYCCNT;
#endif
    return true;
}

void Output::service() {
    if (DacStream && enabled_ && !plan_.pwm && ((BDMA2->ISR & BDMA_FLAG_TE0) || (DAC2->SR & DAC_SR_DMAUDR1))) {
        const auto fault = (BDMA2->ISR & BDMA_FLAG_TE0) ? OutputFault::Transfer : OutputFault::Underrun;
        if (!halt())
            return;
        lease_.release();
        status_ = DataStatus::HardwareError;
        referenceHeld_ = true;
        stopped(fault);
    } else if (enabled_ && settings_.program.sweeping()) {
        const uint32_t now = Board::milliseconds();
        const uint32_t delta = now - sweepLast_;
        if (delta < 10) return;
        sweepLast_ = now;
        sweepElapsed_ = (sweepElapsed_ + delta) % (settings_.program.tenths * 200U);
        stepSweep();
    }
    if (!DacStream || (!bridgeActive_ && !sending_)) return;
#ifdef OPENOSC_BRIDGE_CHAIN
    if (bridgeActive_ && chainOwner) {
        {
            CriticalSection lock;
            auto &tx = *chainOwner;
            if (!tx.fault && !chainError() &&
                (!tx.active || uint32_t(Board::milliseconds() - tx.startedAt) < tx.timeoutMs[tx.slot])) return;
            tx.fault = true; // No subsequent IRQ can promote a READY block.
        }
        const auto fault = DAC2->SR & DAC_SR_DMAUDR1 ? OutputFault::Underrun : OutputFault::Transfer;
        if (!halt()) return;
        status_ = DataStatus::HardwareError;
        referenceHeld_ = true;
        stopped(fault);
        return;
    }
#endif
    const auto flags = BDMA2->ISR;
    const bool complete = sending_ && (flags & BDMA_FLAG_TC0);
    // A lost IRQ or stalled stream must not cause a replay.
#ifdef OPENOSC_BRIDGE_CHAIN
    constexpr bool timeout = false; // Active chained transfers are checked above.
#else
    const bool timeout = bridgeActive_ && sending_ && !complete &&
                         uint32_t(Board::milliseconds() - burstAt_) >= burstTimeoutMs_;
#endif
    if ((flags & BDMA_FLAG_TE0) || (DAC2->SR & DAC_SR_DMAUDR1) || timeout) {
        const auto fault = (flags & BDMA_FLAG_TE0) || timeout ? OutputFault::Transfer : OutputFault::Underrun;
        if (!halt()) return;
        if (!bridgeActive_) lease_.release();
        status_ = DataStatus::HardwareError;
        referenceHeld_ = true;
        stopped(fault);
        return;
    }
    if (complete) {
        uartEnd();
        Interrupts::detach(BDMA2_Channel0_IRQn);
        sending_ = false;
        sent_ = true;
    }
}
} // namespace openosc::generator
