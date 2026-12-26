#include "openosc/usb/instrument_usb.hpp"
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
#include "openosc/instrument/data_access.hpp"
#endif
#include "openosc/usb/instrument_class.hpp"
#include "openosc/usb/usb_device.hpp"
#include "openosc/platform/critical_section.hpp"
#include "openosc/platform/board.hpp"

namespace openosc {
namespace {
// The OTG controller for USBTMC split transactions: the global OUT NAK (RM0455 section
// 62.15.6, "Setting the global OUT NAK"), the TMC OUT endpoint's pending transfer-complete and
// whether the TMC IN endpoint still holds a transfer; register accesses only, never a wait.
class ControllerPort final : public usb::TmcRecovery::Port {
public:
    void request(bool on) override {
        device()->DCTL |= on ? USB_OTG_DCTL_SGONAK : USB_OTG_DCTL_CGONAK;
    }
    bool effective() const override { return usbPcd.Instance->GINTSTS & USB_OTG_GINTSTS_BOUTNAKEFF; }
    bool completionPending() const override { return out1()->DOEPINT & USB_OTG_DOEPINT_XFRC; }
    bool bulkInBusy() const override { return in1()->DIEPCTL & USB_OTG_DIEPCTL_EPENA; }
    uint32_t milliseconds() const override { return Board::milliseconds(); }
private:
    static uintptr_t base() { return reinterpret_cast<uintptr_t>(usbPcd.Instance); }
    static USB_OTG_DeviceTypeDef *device() { return reinterpret_cast<USB_OTG_DeviceTypeDef*>(base() + USB_OTG_DEVICE_BASE); }
    static USB_OTG_INEndpointTypeDef *in1() {
        return reinterpret_cast<USB_OTG_INEndpointTypeDef*>(base() + USB_OTG_IN_ENDPOINT_BASE + USB_OTG_EP_REG_SIZE);
    }
    static USB_OTG_OUTEndpointTypeDef *out1() {
        return reinterpret_cast<USB_OTG_OUTEndpointTypeDef*>(base() + USB_OTG_OUT_ENDPOINT_BASE + USB_OTG_EP_REG_SIZE);
    }
};
ControllerPort controllerPort;
}
void InstrumentUsb::releaseOutNak() { usb::tmcRecovery.release(controllerPort); }
void InstrumentUsb::serviceTmc(uint32_t now) {
    if (bridging()) tmcPipe_.service(now, generation_, controllerPort);
    else tmcPipe_.dispatch(now, generation_, controllerPort);
}
void InstrumentUsb::synchronize() {
    unsigned mask;
    {
        CriticalSection lock;
        mask = usb::instrument.clearMask; usb::instrument.clearMask = 0;
        if (generation_ != usb::instrument.generation) { generation_ = usb::instrument.generation; mask = 3; }
    }
    if (mask & 1) tmc_.reset();
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (bridging()) {
        if (mask & 2) bridge_.clear(); // Drop both directions, including an owed ZLP.
        return;
    }
#endif
    if ((mask & 2) && !companionSerial_) { serialEngine_.reset(); serialZlp_ = false; }
}
bool InstrumentUsb::cdcOpen() const {
    CriticalSection lock;
    const auto &pipe = usb::instrument.pipes[1];
    return connected() && (usb::instrument.dtr || pipe.receiveReady || pipe.transmitBusy);
}
bool InstrumentUsb::takeCompanionSerial() {
    if (bridging() || cdcOpen() || companionSerial_) return false;
    serialEngine_.reset();
    serialEngine_.closeFile();
    serialEngine_.transport(scpi::Engine::Transport::Companion);
    serialZlp_ = false;
    companionSerial_ = true;
    return true;
}
void InstrumentUsb::releaseCompanionSerial() {
    if (!companionSerial_) return;
    serialEngine_.reset();
    serialEngine_.closeFile();
    serialEngine_.transport(scpi::Engine::Transport::Usb);
    companionSerial_ = false;
}
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
bool InstrumentUsb::bridgePipesIdle() const {
    const auto &p = usb::instrument.pipes[1];
    return usb::current(1,generation_) && !p.receiveReady && !p.transmitBusy;
}
#ifdef OPENOSC_BRIDGE_CHAIN
void InstrumentUsb::serviceBridgeCoding(uint32_t now) {
    auto &coding = usb::bridgeCoding;
    uint32_t token, rate;
    UartFrame frame;
    {
        CriticalSection lock;
        token = coding.generation;
        rate = coding.pending;
        frame.id = coding.pendingFrame;
    }
    if (!rate) return;
    auto *data = bridge_.online();
    TimerPlan plan;
    // No timer search, sample processing or queue draining under PRIMASK.
    const bool ready = data && data->bridgeRate.pc() &&
        BridgeRate::calculate(rate,data->generator().timerHz(),plan) && data->bridgeQuiet(now);
    CriticalSection lock;
    if (token != coding.generation || rate != coding.pending || !connected() ||
        usbDevice.ep0_state != USBD_EP0_DATA_OUT) return;
    const bool ok = ready && bridgePipesIdle() && !coding.expired(Board::milliseconds()) &&
                    data->bridgeTailHigh() && data->generator().retimeBridge(rate,plan);
    if (ok) {
        data->rx.baud = rate; // First unconsumed sample uses the new rate.
        data->rx.frame = frame;
        data->bridgeRate.commitPc(rate,frame);
    }
    usb::finishCoding(ok);
}
#endif
void InstrumentUsb::transferBridge() {
    auto *stream = bridge_.stream();
    if (!stream || !usb::bridgeFormat) return;
#ifdef OPENOSC_BRIDGE_UI_DIAG
    auto &m = ui::bridgeTiming;
    if (m.active) m.usbGap.sample(m,ui::bridgeCycles(),&ui::BridgeTiming::Peaks::usb);
#endif
    auto &pipe = usb::instrument.pipes[1];
    usb::consume(1, generation_, [] { return usb::bridgeFormat; },
                 [&](uint8_t byte) { return stream->put(byte); });
    if (!pipe.transmitBusy)
        stream->send(pipe.transmit, usb::TransferBytes, [&](unsigned count) {
            return usb::transmit(1, count, generation_);
        });
}
#endif
void InstrumentUsb::transfer(uint32_t now) {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (bridging()) { transferBridge(); return; }
#endif
    if (companionSerial_) return;
    auto &serialPipe = usb::instrument.pipes[1];
    // Only into this session's engine: not after a reset, configuration or DTR change until
    // synchronize() has reset it (usb::consume).
    usb::consume(1, generation_, [] { return true; }, [&](uint8_t byte) { return serialEngine_.feed(byte, now); });
    if (!serialPipe.transmitBusy) {
        if (serialEngine_.available()) {
            const auto count = serialEngine_.read(serialPipe.transmit,usb::TransferBytes);
            if (count && usb::transmit(1,count,generation_)) serialZlp_ = !(count & 63);
        } else if (serialZlp_ && !serialEngine_.more() && usb::transmit(1,0,generation_)) serialZlp_ = false; // Not mid-file.
    }
}
void InstrumentUsb::background(uint32_t now) {
    if (!active_ || polling_) return;
    Polling guard(polling_);
    synchronize();
    if (!connected()) return;
    // Queue input and send already prepared output. Instrument commands are
    // dispatched by the main poll only, never recursively inside a FAT write.
    tmcPipe_.service(now, generation_, controllerPort);
    transfer(now);
}
} // namespace openosc
