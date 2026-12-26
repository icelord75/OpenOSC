#include "openosc/gd32h737/hot_code.h"
#include "openosc/instrument/data_access.hpp"
#include "openosc/generator/control_bits.hpp"
#include "openosc/platform/control_latch.hpp"
#include <algorithm>
#include <utility>

namespace openosc {
bool DataAccess::meterStarting() const {
    const auto &latest = meter_.latest();
    return !latest.sequence || latest.timestampUs < dmmActivatedAtUs_ || dmm::Functions::starting(latest);
}
void DataAccess::followMeterGenerator() {
    if (!active_ || stopping_ || sharedMeterPower() || watchdog_.off() || !meterEnabled()) return;
    const uint16_t bits = generator::controlBits(generator_.offConfirmed());
    if (bits == meterGeneratorBits_) return;
    if (!bits && meterStarting()) return; // No supply change while the DMM chip starts (#737).
    meterGeneratorBits_ = bits;
    frontend_.multimeter(bits);
    if (!bits) generator_.unpowered();
}
// The UART stopped and started again in the foreground (dmm::LinkWatchdog's bounded retries).
void DataAccess::restartDmmUart() {
    dmm_.abandon();
    meter_.interruptCharge(); // Readings are lost across the restart.
    if (uart_.stop()) startMeterUart();
    else reportMeterStatus(DataStatus::HardwareError);
}
// dmm::LinkWatchdog's decision carried out: a silent chip power-cycled, a deferred power-on, a UART restart.
void DataAccess::serviceDmmWatchdog(uint32_t now) {
    using Action = dmm::LinkWatchdog::Action;
    switch (watchdog_.service(now, timeUs_, dmmActivatedAtUs_, uart_.status() == DataStatus::HardwareError,
                              uart_.txStatus() == DataStatus::Busy)) {
    case Action::None: return;
    case Action::RestartUart: restartDmmUart(); return;
    case Action::PowerOn:
        applyMeterPower(true);
        meter_.interruptCharge();
        dmmActivatedAtUs_ = std::min(dmmActivatedAtUs_, timeUs_);
        startMeterUart(); // A hardware error will be handled by the bounded retries.
        return;
    case Action::PowerOff:
        if (!uart_.stop()) { watchdog_.stopFailed(timeUs_); reportMeterStatus(DataStatus::HardwareError); return; }
        dmm_.abandon();
        meter_.interruptCharge(); // The DMM chip goes off: no reading until it is back.
        applyMeterPower(false);
        dmmActivatedAtUs_ = timeUs_ + uint64_t(dmm::LinkWatchdog::OffMs) * 1000;
        reportMeterStatus(DataStatus::NoData);
        return;
    }
}
// The streams: no FAT, no UI and no LVGL. Also run while a refresh waits on DMA2D.
bool DataAccess::referenceAllowed() const {
    return generator::ReferencePolicy::allowed({referenceOutputEnabled_, initialized_, active_, stopping_, clockSuspended_,
                                                scopeEnabled(), zeroBusy(), serial_.enabled()});
}
OPENOSC_GD32_HOT_CODE("service") void DataAccess::serviceStreams(uint32_t now) {
    timeUs_ += uint64_t(uint32_t(now - previousTick_)) * 1000;
    previousTick_ = now;
    StorageAdmission::service(now); // A NOR SPI stop that failed is tried again: the barrier goes once it holds.
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    const bool parkIdle = initialized_ && active_ && !stopping_ && !clockSuspended_ && !zeroBusy() && !serial_.enabled();
    const bool jackFree = !bridgeOwned();
    generator_.reference(jackFree && referenceAllowed(), jackFree && parkIdle);
#else
    generator_.reference(referenceAllowed()); // Let the Scope reference replace a queued boot OFF before transmission.
#endif
    if (active_ && !stopping_ && scopeEnabled() && (ControlLatch::applied() & board::Current::GeneratorControlBits))
        generator_.powered(now); // The Scope word is latched (a DMM chip power-off word has the bits too).
    followMeterGenerator(); // Before the frame starts: an ON asked under the DMM has its bits first.
    generator_.service();
    followBusLoad(); // After a generator fault too: the plans follow the bus load it leaves.
    if (active_ && !stopping_ && scopeEnabled()) counters_.service(now);
    uart_.service(now);
    capture_.service(now);
    store_.service(now);
    serviceRolling(now);
    serviceScopeFrames(now);
}
void DataAccess::serviceBackground(uint32_t now) {
    if (!initialized_) return;
    serviceStreams(now);
    serviceScopeCapture(now); // A finished capture starts the next one now, not after the frame.
}
void DataAccess::poll(uint32_t now) {
    serviceStreams(now);
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    // Detect has no USB BridgeSession to retry a delayed DMA stop.
    if (detectOwned_ && !detect.listening()) endBridge();
#endif
    if (active_ && !stopping_ && meterEnabled()) {
        if (receiveErrors_ != uart_.errors() || receiveOverflows_ != uart_.overflows()) {
            framer_.reset();
            meter_.interruptCharge(); // Bytes were lost: the ampere-hour run ends here, its charge stays.
            receiveErrors_ = uart_.errors();
            receiveOverflows_ = uart_.overflows();
            reportMeterStatus(DataStatus::Overflow);
        }
        uint8_t byte, packet[dmm::Packet::Bytes];
        for (unsigned n = 0; n < 256 && uart_.read(byte); ++n) {
            const uint32_t rejected = framer_.rejected();
            const bool framed = framer_.push(byte, packet);
            if (framer_.rejected() != rejected) meter_.interruptCharge(); // A packet failed its check: a reading lost.
            if (!framed) continue;
            watchdog_.packet(timeUs_);
            const dmm::Result previous = meter_.recorded(); // This packet can prove it real (Session::released).
            const auto previousFunction = meterFunction();
            if (meter_.accept(packet, sizeof packet, timeUs_, dmm_.functionPending(meter_.latest()))) {
                reportMeterStatus(meter_.latest().primary.status);
                const auto &reading = meter_.recorded();
                if (logger_.active())
                    logger_.append(reading, meter_.userHeld(), meter_.currentLoop() ? &meter_.currentLoopSettings() : nullptr,
                                   &meter_.temperatureSettings());
                // The session log summarises readings, so it takes the settled ones; the log above has every packet.
                const auto offset = meter_.temperatureSettings().offsetDeciC;
                if (meter_.released()) session_.observe(previous, previousFunction, thermocoupleType(), temperatureSensor(), offset);
                if (meter_.settled()) session_.observe(reading, meterFunction(), thermocoupleType(), temperatureSensor(), offset);
            }
        }
        meter_.service(timeUs_); // The hold mode's countdown and freshness, with or without packets.
        serviceDmmWatchdog(now);
        dmm_.service(uart_, meter_.latest(), now);
        serviceTemperatureSensor();
    }
    if (dmmClosing_) serviceDmmClose(now); // Finish the pending key pair before stopping the UART.
    else if (exitToVoltage_.active()) serviceExitToVoltage(now);
    if (recordPending_ && !stopping_) {
        scope::FrameLease lease;
        if (timeUs_ >= recordDeadlineUs_) { recordStatus_ = DataStatus::Timeout; recordPending_ = false; }
        else if (acquireScope(lease)) {
            if (!recorder_.begin(std::move(lease), recordFormat_, &arena_))
                recordStatus_ = recorder_.status();
            recordPending_ = false;
        }
    }
    const bool recording = recorder_.busy();
    recorder_.service();
    if (recording && !recorder_.busy()) recordStatus_ = recorder_.status();
    logger_.service();
    session_.service(timeUs_); // Time and the commit, also while stopping (beginShutdown ended it).
    if (active_ && !stopping_ && meterEnabled()) serial_.service(meter_.latest(),now);
    serviceZero(now);
    serviceScopeCapture(now);
}
} // namespace openosc
