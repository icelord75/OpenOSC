#include "openosc/instrument/data_access.hpp"
#include "openosc/acquisition/rolling_progress.hpp"
#include <cmath>

namespace openosc {
#if OPENOSC_BOARD == 703
bool DataAccess::uartReceive(bool start) {
    return !bridgeOwned() && setUartReceive(start);
}

bool DataAccess::bridgeAvailable() const {
    return !bridgeOwned() && active_ && !stopping_ && !clockSuspended_ && !parallel_ && !scopeHeld_ &&
           !holdPending_ && !rx.fifo && !zeroBusy() && !scopeRecording() && !internalCapture() && !store_.busy() &&
           !logger_.active() && !session_.active() && !interleaveMeasure_.active() && !StorageAdmission::active() &&
           generator_.bridgeAvailable() && !serial_.enabled();
}

// A private Roll request for the x10 bench probe, 1 V/div and 1.65 V threshold.
// Reserve once. Establish the DAC bus load before starting the 1 MS/s capture.
bool DataAccess::beginBridge() {
    using Arena = scope::AcquisitionArena;
    static_assert(usb::UartBridge::TxOffset + usb::UartBridge::TxBytes <= Arena::BankBytes);
    if (!bridgeAvailable()) return false;
    ScopeRequest temporary;
    temporary.timebaseNs = 200000000;
    temporary.probeNumerator[0] = 10;
    if (!scope::VoltageRanges::index(100, temporary.frontend.range[0]) || interleaving(temporary)) return false;
    const auto ch = scopeChannelFor(temporary, 0);
    if (!ch.calibrated || !ch.probeNumerator || !(ch.voltsPerCode > 0)) return false;
    const double code = ch.zeroCode + 1.65 * ch.probeDenominator / (ch.voltsPerCode * ch.probeNumerator);
    if (!(code >= -128 && code <= 127)) return false;
    temporary.trigger.level = std::lround(code);
    if (!validateScope(temporary)) return false;
    beforeBridgeMode_ = measurement_;
    beforeBridge_ = request_;
    generator_.reference(false);
    if (!resources_.acquire(PeripheralResources::OutputJack | PeripheralResources::GeneratorDma, bridgeLease_))
        return false;
    revokeBackground();
    if (!select(MeasurementMode::Oscilloscope) || !stopCapture(false)) {
        endBridge();
        return false;
    }
    request_ = temporary;
    referenceOutputEnabled_ = false; // No compensation on the target, even on a partial start.
    if (generator_.beginBridge(bridgeLease_) && startUartCapture() && captureRegion_ == Arena::RollCapture &&
        capture_.state() == scope::FrameMailbox::State::Capturing &&
        bridge_.bind(rx, reinterpret_cast<uint8_t *>(Arena::rollHistory()), Arena::BankBytes)) return true;
    endBridge();
    return false;
}

usb::UartBridge *DataAccess::bridgeStream() {
    return bridgeOwned() && !bridgeStopping_ && !stopping_ && generator_.bridgeReady() && bridge_.valid() &&
           captureRegion_ == scope::AcquisitionArena::RollCapture &&
           capture_.state() == scope::FrameMailbox::State::Capturing ? &bridge_ : nullptr;
}

bool DataAccess::endBridge() {
    if (!bridgeOwned()) return true;
    bridgeStopping_ = true;
    bridge_.revoke();
    if (!generator_.stopBridge()) return false;
    if (!setUartReceive(false)) return false; // Retry with the lease held.
    if (captureRegion_ == scope::AcquisitionArena::RollCapture && !stopCapture(false)) return false;
    if (captureRegion_ == scope::AcquisitionArena::RollCapture) return false;
    request_ = beforeBridge_;
    if (!stopping_ && !select(beforeBridgeMode_)) return false;
    if (scopeEnabled()) {
        if (!describeNext(configuration_)) describeChannels(configuration_);
        restartTriggerEvents();
    }
    bridgeLease_.release();
    bridgeStopping_ = false;
    return true;
}

bool DataAccess::setUartReceive(bool start) {
    if (!start) {
        if (!rx.fifo) return true;
        if (!capture_.stop(false)) return false;
        rx.end(false);
        rollingActive_ = false;
        releaseCaptureRegion();
        return true;
    }
    if (rx.fifo || !request_.rolling() || !request_.frontend.enabled[0] ||
        interleaving(request_) || !rollingActive_ || scopeHeld_ || holdPending_ ||
        zeroBusy() || recorder_.busy() || internalCapture() || store_.busy() ||
        capture_.state() != scope::FrameMailbox::State::Capturing || !stopCapture(false)) return false;
    return startUartCapture();
}

bool DataAccess::startUartCapture() {
    rollingActive_ = false;
    rx.begin(reinterpret_cast<uint8_t *>(scope::AcquisitionArena::rollHistory()));
    if (!startCapture()) { rx.end(true); return false; }
    if (capture_.metadata().samplesPerSecond.value() != 1000000) {
        stopCapture(false);
        return false;
    }
    return true;
}
#endif
void DataAccess::serviceRolling(uint32_t now) {
#if OPENOSC_BOARD == 703
    if (rx.fifo) {
#ifdef OPENOSC_BRIDGE_UI_DIAG
        auto &timing = ui::bridgeTiming;
        if (timing.active) timing.rxGap.sample(timing,ui::bridgeCycles(),&ui::BridgeTiming::Peaks::rx);
#endif
        if (!captureRegion_ || capture_.state() != scope::FrameMailbox::State::Capturing) {
            bridge_.revoke(true);
            rx.end(true);
            return;
        }
        const auto end = capture_.rollingAvailable();
        if (end <= rollingConsumed_) return;
        constexpr unsigned size = scope::AcquisitionArena::RollRingPoints;
        const auto lag = end - rollingConsumed_;
        if (lag > rx.peak) rx.peak = unsigned(lag);
        if (lag > size - 512) {
            rx.gap(unsigned(lag - (size - 512)));
            rollingConsumed_ = end - (size - 512);
        }
        scope::CaptureBuffer ring;
        scope::AcquisitionArena::roll(ring, false);
        const auto first = rollingConsumed_;
        const int threshold = request_.trigger.level;
        for (unsigned n = unsigned(end - first), i = unsigned(first); n; --n, ++i) {
            const int8_t code = int8_t(ring.lanes[i & 3][(i % size) >> 2]);
            rx.sample(code >= threshold);
        }
#ifdef OPENOSC_BRIDGE_DIAG
        if (bridge_.valid() && rx.queued > bridge_.stats.rxMax) bridge_.stats.rxMax = rx.queued;
#endif
#ifdef OPENOSC_BRIDGE_UI_DIAG
        if (timing.active) ui::BridgeTiming::raise(timing.rxMax,rx.queued);
#endif
        rollingConsumed_ = end;
        if (capture_.rollingAvailable() - first >= size) rx.fault = 1;
        return;
    }
#endif
    if (!rollingActive_ || !active_ || stopping_ || scopeHeld_ ||
        !scopeEnabled() || captureFailed_ || store_.busy()) return;
    auto metadata=capture_.metadata();
    const auto slice=scope::RollingProgress::next(capture_.rollingAvailable(),rollingConsumed_,metadata.ring);
    if (slice.count) {
        if (slice.overflow) { rolling_.reset(); rollingLost_=true; }
        metadata.origin=uint32_t(slice.first%metadata.ring);
        metadata.samples=slice.count;
        metadata.timestampUs+=uint64_t(double(slice.first)*1000000/metadata.samplesPerSecond.value());
        scope::CaptureBuffer ring;
        scope::AcquisitionArena::roll(ring, metadata.layout == scope::Layout::InterleavedCh1);
        const uint16_t *banks[4]={ring.lanes[0],ring.lanes[1],ring.lanes[2],ring.lanes[3]};
        const scope::FrameView frame(metadata,banks,ring.wordsPerLane());
        if (!rolling_.append(frame)) {
            stopCapture(false); captureFailed_=true; captureRetryAt_=now+CaptureRetryMs; status_=DataStatus::HardwareError; return;
        }
        if (rolling_.size()==rolling_.capacity()) rollingLost_=false;
        status_=rollingLost_ ? DataStatus::Overflow : DataStatus::Ok;
    }
    if (!rolling_.size() || rollingConsumed_==rollingPublished_ || !store_.writable() || uint32_t(now-rollingAt_)<16) return;
    const auto snapshot=rolling_.snapshot();
    metadata=snapshot.metadata(); metadata.sequence=++sequence_;
    const uint16_t *banks[]={snapshot.bank(0),nullptr,nullptr,nullptr};
    if (store_.beginLinear({metadata,banks,rolling_.capacity()},now)) {
        rollingAt_=now; rollingPublished_=rollingConsumed_;
    }
}
} // namespace openosc
