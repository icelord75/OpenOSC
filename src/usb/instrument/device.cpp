#include "openosc/usb/instrument_usb.hpp"
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
#include "openosc/instrument/data_access.hpp"
#endif
#include "openosc/usb/instrument_class.hpp"
#include "openosc/usb/usb_device.hpp"
#include "openosc/platform/board.hpp"
#include "openosc/platform/critical_section.hpp"
#include "openosc/platform/dma_memory.hpp"
#include "openosc/platform/cooperative_service.hpp"
#include "openosc/platform/usb_core.hpp"
#ifdef OPENOSC_USB_TRACE
#include "openosc/platform/usb_trace.hpp"
#endif

namespace openosc {
USBD_HandleTypeDef usbDevice OPENOSC_DMA_DATA {};
PCD_HandleTypeDef usbPcd OPENOSC_DMA_DATA {};
volatile bool usbHostClaimed = false;
volatile uint32_t usbLastActivity = 0;
volatile uint32_t usbResets = 0;
bool InstrumentUsb::start() {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (bridge_.blocked()) return false;
#endif
    if (!allowed()) return false;
    if (active_) return true;
    if (!initialized_) {
        initialized_ = USBD_Init(&usbDevice,&usb::instrumentDescriptors,0) == USBD_OK &&
                       USBD_RegisterClass(&usbDevice,&usb::instrumentClass) == USBD_OK;
        if (!initialized_) release(true); // A partial set-up may have enabled the OTG line (MspInit).
    }
    // A failed set-up or connect abandons this request: the capture is released at once.
    return attach_.start(Board::milliseconds(),initialized_,hostPresent_);
}
bool InstrumentUsb::connect(void *context,usb::QuietAttach::Kind kind) {
    auto &self=*static_cast<InstrumentUsb*>(context);
    if (kind==usb::QuietAttach::Kind::Reconnect) {
        if (!self.active_) return false;
        // HAL_PCD_DevDisconnect drives D+ low; the host then enumerates afresh.
#ifdef OPENOSC_USB_TRACE
        usbtrace::mark(usbtrace::Tag::Reattach, usbResets);
#endif
        HAL_PCD_DevDisconnect(&usbPcd);
        Board::delay(10);
        HAL_PCD_DevConnect(&usbPcd);
        return true;
    }
    if (self.active_ || !self.initialized_) return self.active_;
    // Factory/Recovery may leave a connected core while validating the application. Give the
    // host a real detach interval before presenting a different USB function, unless stop()
    // already detached long enough (ReattachPlan).
    if (self.reattach_.needsDetach(Board::milliseconds())) {
        USBD_LL_Stop(&usbDevice);
        Board::delay(usb::ReattachPlan::DetachMs);
    }
    if (USBD_Start(&usbDevice) != USBD_OK) { self.release(true); self.initialized_=false; return false; }
    self.active_=true; self.initialized_=false; self.reattach_.started();
    self.watchdog_=usb::AddressWatchdog{}; // A new session: no host, deadline or retry of the last one.
    self.host_=usb::HostPresence{}; self.hostPresent_=false; self.busResets_=usbResets;
    CooperativeService::install([](void *context,uint32_t now) {
        static_cast<InstrumentUsb*>(context)->background(now);
    },&self);
    return true;
}
// The one teardown of every path (stop, failed set-up, failed connect). USBD_DeInit ->
// HAL_PCD_DeInit -> HAL_PCD_Stop masks the core's interrupts and releases D+ (DCTL.SDIS); the weak
// HAL_PCD_MspDeInit leaves the core clocked and its line enabled in the NVIC, so UsbCore::powerOff
// then resets the core (PHY off), stops its clock and disables the line, together.
// HAL_PCD_MspInit clocks, resets and enables it at the next initialization.
void InstrumentUsb::release(bool setUp) {
    CriticalSection lock;
    if (setUp) USBD_DeInit(&usbDevice);
    UsbCore::powerOff();
}
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
bool InstrumentUsb::enterBridge(DataAccess &data, uint32_t now) {
    if (!allowed() || !data.bridgeAvailable() || polling_ || bridging() || companionSerial_ || cdcOpen() || serialZlp_ ||
        !tmcEngine_.canDetach() || !serialEngine_.canDetach() ||
        tmc_.bulkOutInProgress() || tmc_.bulkInInProgress() || tmc_.needsZlp() ||
        (usb::instrument.configured && (usb::instrument.pipes[0].receiveReady ||
                                        usb::instrument.pipes[0].transmitBusy)) ||
        usb::tmcRecovery.holdsBulkOut() || usb::tmcRecovery.holdsBulkIn()) return false;
    stop(); // No old packets or SCPI jobs can enter the new session.
    if (!bridge_.enter(data)) {
        if (!bridging()) reattach(now);
        return false;
    }
#ifdef OPENOSC_BRIDGE_CHAIN
    usb::beginCoding(data.bridgeRate.value(), data.bridgeRate.pc(), data.bridgeRate.frame());
#endif
    usb::bridgeSelected = true;
#ifdef OPENOSC_BRIDGE_TMC
    tmc_.router().debug.reset();
    tmc_.router().enabled = true;
#else
    tmcPipe_.blockCommands(true);
#endif
    reattach(now);
    return true;
}
bool InstrumentUsb::pumpBridgeTx(bool rendering) {
    if (!bridging() || !hostPresent_ || !usb::bridgeFormat || !connected() ||
        !usb::current(1, generation_)) return true;
#ifdef OPENOSC_BRIDGE_CHAIN
    return bridge_.pump<true>(rendering, [&](auto &driver, bool &stale) {
#else
    return bridge_.pump(rendering, [&](auto &driver, bool &stale) {
#endif
        // Reset, DTR or line coding can change while we encode the block.
        CriticalSection lock;
        stale = !connected() || !usb::bridgeFormat || !usb::current(1, generation_);
        return !stale && driver.launchBridge();
    });
}
#if defined(OPENOSC_BRIDGE_CHAIN) || defined(OPENOSC_BRIDGE_DIAG)
void InstrumentUsb::renderBridgeTx() {
    if (!active_ || polling_ || !bridging() || !host_.present(Board::milliseconds())) return;
    Polling guard(polling_);
    // No USB dispatch, LVGL access or teardown inside a draw task.
    // On failure BridgeSession enters Closing and poll() handles mustStop().
    pumpBridgeTx(true);
}
#endif
#ifdef OPENOSC_BRIDGE_TMC
bool InstrumentUsb::bridgeStopReady(uint32_t now, bool afterReply) {
    auto *data = bridge_.online();
    auto *debug = bridgeDebug();
    if (!data || !debug) return false;
    const bool quiet = data->bridgeQuiet(now);
    CriticalSection lock;
    const bool idle = quiet && bridgePipesIdle() && !usb::bridgeCoding.pending &&
                      usb::current(0,generation_) && !usb::tmcRecovery.holdsBulkOut() && data->bridgeTailHigh();
    if (!afterReply) return idle;
    const bool delivered = !tmc_.failed() && !tmc_.bulkInInProgress() && !tmc_.needsZlp() &&
                           !usb::instrument.pipes[0].transmitBusy;
    return debug->finishStop(now,delivered,idle);
}
usb::BridgeDebug *InstrumentUsb::bridgeDebug() {
    if (!bridging() || bridge_.blocked() || !connected() || !hostPresent_ || !tmc_.router().enabled) return nullptr;
    CriticalSection lock;
    if (!usb::current(0,generation_) || usb::tmcRecovery.holdsBulkOut() || usb::tmcRecovery.holdsBulkIn()) return nullptr;
    return &tmc_.router().debug;
}
#endif
bool InstrumentUsb::leaveBridge(uint32_t now) {
    if (!bridging()) return true;
    stop();
    if (!bridge_.leave()) return false;
    usb::bridgeCoding.abort();
    usb::bridgeSelected = false;
#ifdef OPENOSC_BRIDGE_TMC
    tmc_.router().enabled = false;
#else
    tmcPipe_.blockCommands(false);
#endif
    reattach(now);
    return true;
}
#endif
void InstrumentUsb::stop() {
#ifdef OPENOSC_BRIDGE_CHAIN
    generator::invalidateBridgeTx();
#endif
    CooperativeService::remove(this);
    releaseOutNak(); // Not left set when the controller stops.
    reattach_.cancel(); // Also when already stopped: a pending planned attach does not outlive a stop.
    attach_.stop();     // Nor an attach waiting for a quiet capture; the capture may run.
    watchdog_=usb::AddressWatchdog{};
    host_=usb::HostPresence{}; hostPresent_=false;
    release(active_ || initialized_); // initialized_: set up, never on the bus.
    if (active_) { active_ = false; reattach_.stopped(Board::milliseconds()); }
    initialized_ = false;
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    bridge_.detach();
#endif
    tmc_.reset(); tmcEngine_.closeFile();
    if (!companionSerial_) { serialEngine_.reset(); serialEngine_.closeFile(); serialZlp_ = false; }
}
bool InstrumentUsb::connected() const {
    return active_ && usb::instrument.configured && usbDevice.dev_state == USBD_STATE_CONFIGURED;
}
bool InstrumentUsb::hostActive(uint32_t now) const {
    return connected() || hostPresent_ || enumerating(now);
}
void InstrumentUsb::poll(uint32_t now) {
    const auto *registers = reinterpret_cast<const USB_OTG_DeviceTypeDef*>(
        reinterpret_cast<uintptr_t>(usbPcd.Instance) + USB_OTG_DEVICE_BASE);
    // The SOF stream at the tick of its read (the loop's `now` may be older than the register).
    const uint32_t at = Board::milliseconds();
    if (active_) host_.sample(at, (registers->DSTS & USB_OTG_DSTS_FNSOF) >> USB_OTG_DSTS_FNSOF_Pos);
    hostPresent_ = active_ && host_.present(at);
    // A bus reset opens the quiet window only once its host's SOFs prove it there; until then it
    // waits, so a host plugged in later still gets its window and resets without a proven host
    // (a pulled cable's lines) give none.
    if (hostPresent_ && usbResets != busResets_) { busResets_ = usbResets; attach_.window().reset(now); }
    if (polling_) return;
    Polling guard(polling_);
    if (connected()) attach_.configured(); // A healthy host: the capture runs again at once, no stale reconnect.
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (bridge_.mustStop(connected(), hostPresent_, host_.absentFor(at) >= HostLostMs)) {
        stop();
        return;
    }
    if (bridge_.blocked()) return;
#endif
    const bool attachedOk = reattach_.due(now) ? start() : attach_.service(now, hostPresent_);
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (!attachedOk && bridging()) { stop(); return; }
#else
    (void)attachedOk;
#endif
    if (!active_) return;
    // The watchdog's reconnects, and its hostSeen_, only for a host proven by its SOFs (a host that
    // lost the device's address keeps sending them). Without one - none plugged in, a pulled cable,
    // a suspended PC - the device stays passively attached: no periodic D+ toggling, and a host's own
    // reset and enumeration (or resume) take it as usual. A host gone HostLostMs ends the episode.
    if (!hostPresent_) {
        if (host_.absentFor(at) >= HostLostMs) watchdog_ = usb::AddressWatchdog{};
    } else {
        // A suspended host still owns the configured device, so it must not be reattached.
        const bool enumerated=connected() || (usb::instrument.configured && usbDevice.dev_state==USBD_STATE_SUSPENDED &&
                                              usbDevice.dev_old_state==USBD_STATE_CONFIGURED);
        if (watchdog_.update(now,usbResets,boot_diagnostics.usbReads,enumerated && (registers->DCFG & USB_OTG_DCFG_DAD))) {
            attach_.window().reset(now); // A retry of the same episode: no new budget.
            attach_.want(usb::QuietAttach::Kind::Reconnect);
            if (!attach_.service(Board::milliseconds(), hostPresent_) && bridging()) { stop(); return; }
        }
    }
    synchronize();
    if (!connected()) { // A host gone mid-reply: free its file or lease.
        tmcEngine_.idle(now); tmcEngine_.closeFile();
        if (!bridging() && !companionSerial_) { serialEngine_.idle(now); serialEngine_.closeFile(); }
        return;
    }
#ifdef OPENOSC_BRIDGE_CHAIN
    if (bridging() && usb::bridgeCoding.pending) serviceBridgeCoding(now);
#endif
    if (!bridging() && !companionSerial_) serialEngine_.poll(now);
    serviceTmc(now); // USBTMC: split transactions first, then the bulk pipe.
    transfer(now);
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (!pumpBridgeTx(false)) { stop(); return; }
#endif
    if (!bridging() && !companionSerial_) serialEngine_.refill();
    boot_diagnostics.usbState = usbDevice.dev_state;
}
}
extern "C" void *recovery_usb_allocate(uint32_t) { return nullptr; }
extern "C" void recovery_usb_free(void *) {}
extern "C" void recovery_usb_delay(uint32_t ms) { openosc::Board::delay(ms); }
