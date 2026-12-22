#ifdef OPENOSC_BRIDGE_IRQ_DIAG
#include "openosc/generator/bridge_irq.hpp"
#endif
#include "openosc/generator/output.hpp"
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
// BDMA2 channel 0 is exclusively leased by this generator. Keep TC latched
// for service(). No circular reload, even if this interrupt is delayed.
void uartEnd() {
    TIM6->CR1 &= ~TIM_CR1_CEN;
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
    const unsigned slot = tx.slot, n = tx.active;
    TIM6->CNT = 0;
    DAC2->DHR12R1 = BridgeHigh;
    BDMA2_Channel0->CM0AR = uint32_t(reinterpret_cast<uintptr_t>(chainTable + slot * BridgeTx::Stride));
    BDMA2_Channel0->CNDTR = 8 + 10 * n;
    BDMA2_Channel0->CCR = BDMA_CCR_DIR | BDMA_CCR_MINC | BDMA_CCR_PSIZE_0 |
        BDMA_CCR_MSIZE_0 | BDMA_CCR_TCIE | BDMA_CCR_TEIE;
    __DMB();
    BDMA2_Channel0->CCR |= BDMA_CCR_EN;
    TIM6->CR1 |= TIM_CR1_CEN;
#ifdef OPENOSC_BRIDGE_DIAG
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
#ifdef OPENOSC_BRIDGE_DIAG
    const uint32_t start = DWT->CYCCNT;
#else
    constexpr uint32_t start = 0;
#endif
    auto *tx = chainOwner;
    const auto flags = BDMA2->ISR;
    if (!tx || !(flags & (BDMA_FLAG_TC0 | BDMA_FLAG_TE0))) return;
    TIM6->CR1 &= ~TIM_CR1_CEN;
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
// TIM13 PWM on PA6 (AF9): the user's square output and the calibration reference, one setup.
void startPwm(const OutputPlan &plan, unsigned dutyPermille) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_TIM13_CLK_ENABLE();
    TIM13->CR1 = 0;
    TIM13->PSC = plan.timer.prescaler;
    TIM13->ARR = plan.timer.reload;
    TIM13->CCR1 = plan.compare;
    TIM13->CCMR1 = (6U << 4) | TIM_CCMR1_OC1PE;
    if (dutyPermille == 0)
        TIM13->CCMR1 = 4U << 4;
    if (dutyPermille == 1000)
        TIM13->CCMR1 = 5U << 4;
    TIM13->CCER = TIM_CCER_CC1E;
    TIM13->EGR = TIM_EGR_UG;
    TIM13->SR = 0;
    GPIO_InitTypeDef gpio{};
    gpio.Pin = GPIO_PIN_6;
    gpio.Pull = GPIO_NOPULL;
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF9_TIM13;
    HAL_GPIO_Init(GPIOA, &gpio);
    TIM13->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
}
void stopPwm() {
    TIM13->CR1 &= ~TIM_CR1_CEN;
    TIM13->CCER = 0;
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
    if (configured_ && settings.valid() && settings_.same(settings)) return true;
    return replan(settings);
}
bool Output::replan(const Settings &settings) {
    const bool arbitrary = settings.arbitrary();
    if (arbitrary && !banks_.loaded()) {
        // Selected with no waveform (after a reset): kept as asked, off until one is committed. Not
        // while the output is on: what plays stays.
        if (enabled_ || !settings.valid()) return false;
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
    TIM6->CR1 &= ~TIM_CR1_CEN;
    stopPwm();
    DAC2->CR = 0;
    BDMA2_Channel0->CCR &= ~BDMA_CCR_EN;
    for (unsigned wait = 0; (BDMA2_Channel0->CCR & BDMA_CCR_EN) && wait < 10000; ++wait)
        __NOP();
    if (BDMA2_Channel0->CCR & BDMA_CCR_EN) {
        status_ = DataStatus::HardwareError;
        referenceHeld_ = true;
        return false;
    }
    BDMA2->IFCR = BDMA_FLAG_GL0;
    __DSB();
    enabled_ = false;
    floatJack();
    return true;
}
bool Output::apply(const OutputPlan &plan, unsigned bank) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_TIM6_CLK_ENABLE();
    __HAL_RCC_TIM13_CLK_ENABLE();
    __HAL_RCC_DAC2_CLK_ENABLE();
    __HAL_RCC_BDMA2_CLK_ENABLE();
    if (!halt())
        return false;
    if (plan.pwm) {
        startPwm(plan, settings_.dutyPermille);
    } else {
        // The capture yields the bus first: no BDMA request while it runs above the loaded rate.
        if (client_ && !client_->dacStreamStarting()) {
            status_ = DataStatus::Busy;
            return false;
        }
        floatJack();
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
    stopReference(); // The user's output takes the jack and TIM13.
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
ArbitraryBanks::Stage Output::beginArbitrary(const void *owner) {
    if (bridgeActive_ || sending_) return ArbitraryBanks::Stage::Busy;
    const auto stage = banks_.begin(owner, activeBank_, playing());
    // The table kept for a later ON of another shape may be the stage's bank: built again then.
    if (stage == ArbitraryBanks::Stage::Ready && banks_.staged() == activeBank_) configured_ = false;
    return stage;
}
Output::Commit Output::commitArbitrary(const void *owner, unsigned points, ArbitrarySource source) {
    if (banks_.lost(owner)) { banks_.abort(owner); return Commit::Lost; }
    ArbitraryBanks::Undo undo;
    if (!banks_.commit(owner, points, source, undo)) { banks_.abort(owner); return Commit::Refused; }
    if (!settings_.arbitrary()) return Commit::Done; // Kept for when Arbitrary is selected.
    readClock();
    const bool wasEnabled = enabled_;
    if (replan(settings_)) return Commit::Done; // Planned for the new points, and playing if it was on.
    if (!wasEnabled) { // Off: kept, planned again at ON (its rate may not play at this clock).
        configured_ = false; plan_ = {};
        return Commit::Done;
    }
    // On and refused or failed to start: the previous waveform (its bank untouched) plays again with
    // its plan (replan() restarted it).
    banks_.rollback(undo);
    return Commit::Refused;
}
// After a start that did not go through: once this output's own DAC stream is confirmed stopped,
// the jack and its DMA go back (the DMM serial output may take them). A halt whose BDMA would not
// disable keeps them: that stream may still be running.
void Output::releaseStopped() {
    if (!enabled_ && !(BDMA2_Channel0->CCR & BDMA_CCR_EN)) lease_.release();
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
// The reference: TIM13 PWM on PA6 (AF9), planned exactly at the APB1 timer clock that runs (the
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
    if (!referenceOn_) return;
    stopPwm();
    floatJack();
    referenceOn_ = false;
    referenceLease_.release();
}
void Output::reference(bool allowed) {
    if (!allowed || enabled_ || bridgeActive_ || referenceHeld_) { stopReference(); return; }
    if (!referenceOn_) startReference(); // Running: no clock read (no RCC access each pass).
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

bool Output::beginBridge(const PeripheralLease &lease) {
    if (!bridgeAvailable() || referenceOn_ ||
        !lease.covers(resources_, PeripheralResources::OutputJack | PeripheralResources::GeneratorDma)) return false;
    Settings idle;
    idle.shape = Shape::Arbitrary;
    idle.arbitrarySamplesPerSecond = 115200;
    OutputPlan plan;
    readClock();
    configured_ = false; // A built waveform may have occupied the scratch bank.
    if (!OutputPlan::calculate(idle, timerHz_, plan, 2)) return false;
    bridgeBank_ = banks_.tableBank(activeBank_, ArbitraryBanks::None);
    if (bridgeBank_ >= 2 || bridgeBank_ == banks_.bank()) return false;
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
    armBurst(burst, samples, BridgeHigh);
    prepared_ = true;
    return true;
}

#ifdef OPENOSC_BRIDGE_CHAIN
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
    return uartBytes(bytes, n, BridgeHigh, chainTable + slot * BridgeTx::Stride, BridgeTx::Stride) != 0;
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
    TIM6->CR1 &= ~TIM_CR1_CEN;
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
    if (!bridgeActive_ && (!enabled_ || plan_.pwm)) return;
#ifdef OPENOSC_BRIDGE_CHAIN
    if (bridgeActive_ && chainOwner) {
        {
            CriticalSection lock;
            auto &tx = *chainOwner;
            if (!tx.fault && !chainError() &&
                (!tx.active || uint32_t(Board::milliseconds() - tx.startedAt) < 20)) return;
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
    // A full burst is 5.625 ms. A lost IRQ or stalled stream must not cause a replay.
    const bool timeout = bridgeActive_ && sending_ && !complete &&
                         uint32_t(Board::milliseconds() - burstAt_) >= 20;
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
