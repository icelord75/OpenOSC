#include "openosc/ui/external_fonts/external_fonts.hpp"
#include "openosc/application/controller.hpp"
#include "openosc/application/storage_check.hpp"
#include "openosc/i18n/text.hpp"
#include "openosc/application/decode_csv_file.hpp"
#include "openosc/application/bode_csv_file.hpp"
#include "openosc/platform/board.hpp"
#include "openosc/platform/watchdog.hpp"
#include "openosc/platform/input.hpp"
#include "openosc/platform/power.hpp"
#include "openosc/platform/clocks.hpp"
#include "openosc/platform/usb_trace.hpp"
#include "openosc/platform/recovery_request.hpp"
#include "openosc/ui/editors/confirmation.hpp"
#include "openosc/usb/instrument_usb.hpp"
#if defined(__arm__)
#include "openosc/companion/file_storage.hpp"
#include "openosc/companion/link.hpp"
#endif

namespace openosc {
static_assert(RecoveryRequest::NameBytes == FirmwareUpload::NameBytes, "Recovery request name");
void ApplicationController::confirmShutdown(ShutdownAction action) {
    confirmAction_=action;
    confirmOperation(ui::Confirmation(action),&ApplicationController::requestShutdown);
}
// Headless (no LVGL: the REL/Power hold works there too) nothing is drawn; a refused restart then
// shows only in its result (still running, USB back).
void ApplicationController::shutdownNotice(const char *text, uint32_t now) {
    if (uiReady_ && text) view_.notify(Tooltip::Critical, text, now);
}
// The controller's side of ShutdownSequence: what each step does on this instrument.
class ApplicationController::ShutdownSteps final : public ShutdownSequence::Steps {
public:
    static constexpr TextId DecodeCsvShutdown = TextId::DecodeCsvCancelledShutdown, BodeCsvShutdown = TextId::BodeCsvCancelledShutdown;
    explicit ShutdownSteps(ApplicationController &a) : a_(a) {}
    // Every background file user ends before the saves and the unmount: an unfinished decoded or FRA CSV or an
    // open firmware upload is closed and its .TMP removed now (its export ended), so nothing writes the volume
    // after it.
    bool prepare() override {
        a_.imageReader_.cancel(); a_.images_.cancelClear(); a_.upload_.cancel();
        a_.leaveRecorder(0, MeasurementMode::Count);
        a_.closeCaptures();
        a_.closeSessions(false);
        a_.closeAwgFiles(false);
        cancelCsvFiles();
#if defined(__arm__)
        return companion::suspendFileStorage();
#else
        return true;
#endif
    }
    bool screenshotBusy() override { return a_.shots_.busy(); }
    void cancelScreenshot() override {
        a_.shots_.cancel();
#ifdef OPENOSC_GD32H737
        a_.data_.pauseForScreenshot(false);
#endif
    }
    bool saveTheme() override { SettingsStore files(a_); return a_.saves_.flushTheme(files); }
    // The user's last confirmed output first (a confirmed OUTP ON in the same batch); the stop that follows
    // (stopInstruments) is the instrument's own and changes nothing kept.
    bool savePreferences() override {
        a_.followGeneratorOutput(Board::milliseconds());
        SettingsStore files(a_); return a_.saves_.flushSettings(files);
    }
    // USB first: the unconfirmed profile's "stopped" (one attempt) is written without a host, while
    // the volume is still mounted (BootGuard).
    void stopInstruments() override { if (a_.usb_) a_.usb_->stop(); a_.stopBootGuard(); a_.data_.beginShutdown(); }
    bool instrumentsStopped() override {
#if defined(__arm__)
        // The module keeps its supply through a restart or entry to Recovery.
        const auto &link = companion::link();
        if (a_.shutdownSequence_.action() != ShutdownAction::PowerOff &&
            (link.active() || link.state() == companion::Link::State::Stopping)) return false;
#endif
        return !a_.recorder_ && a_.data_.shutdownReady();
    }
    void cancelRecorders() override {
        a_.closeRecorder();
        a_.data_.scopeRecorder().cancel(true); a_.data_.meterLogger().cancel(true); // Out of time: the .TMPs stay.
        a_.data_.meterSession().cancel(true);
        cancelCsvFiles(); // Already ended in prepare(): idempotent.
    }
    // Finished steps, failed or not (each may end after a NOR timeout): watchdog progress.
    bool unmount() override {
        fonts::ExternalFonts::suspend(); // The font pack is read past FatFs: not after the volume goes.
        const bool done = a_.fs_.unmount();
#if defined(__arm__)
        auto& disk = a_.fs_.device();
        // Never borrow a frame that a refused restart may need. Avoid optional
        // erases on a low battery. A checkpoint failure cannot undo a completed sync.
        if (done && a_.shutdownSequence_.action() == ShutdownAction::PowerOff && !a_.battery_.state().low
            && disk.changed() && !disk.readOnly() && disk.journaled() && a_.data_.shutdownReady())
            checkApplicationStorage(disk, false);
#endif
        Watchdog::progress();
        return done;
    }
    bool restoreAddressing() override { const bool done = a_.nor_.restoreLegacyAddressing(); Watchdog::progress(); return done; }
    void notice(const char *text) override { a_.shutdownNotice(text, Board::milliseconds()); }
    void finish(ShutdownAction action) override {
        if (action == ShutdownAction::PowerOff) PowerControl::powerOff();
        if (action == ShutdownAction::Restart) NVIC_SystemReset();
        RecoveryRequest::restart(a_.recoveryInstall_[0] ? a_.recoveryInstall_ : nullptr); // Recovery re-initialises the NOR itself and repairs the volume.
    }
    bool resume() override;
private:
    ApplicationController &a_;
    static void cancelCsvFiles() {
        decodeCsvFile().cancel(DecodeCsvShutdown);
        bodeCsvFile().cancel(BodeCsvShutdown);
    }
};
// RefusedRestart's steps on this instrument: every clock user is still stopped (beginShutdown).
class ApplicationController::RefusedRestartSteps final : public RefusedRestart::Steps {
public:
    explicit RefusedRestartSteps(ApplicationController &a) : a_(a) {}
    bool mount() override {
        // An unmounted NOR may have accepted the exit command despite an I/O error. Probe its mode
        // again before mountPrepared reads or writes sectors beyond the three-byte address range.
        if (!a_.fs_.mounted() && !a_.nor_.initialize()) return false;
        const bool mounted = a_.fs_.mountPrepared(storage::DirectorySet::Application);
        if (mounted && fonts::ExternalFonts::needs(i18n::language())) fonts::ExternalFonts::activate(a_.fs_);
        return mounted;
    }
    bool guardedRuns() override { return ClockControl::activeMode() == GuardedRunMode; }
    bool arm() override { const bool armed = a_.guard_ && a_.guard_->arm(); Watchdog::progress(); return armed; }
    bool retimeSafe() override {
        const bool locked = ClockControl::selectPerformance(0);
        PowerControl::retime(); // From whatever runs now, also after a failed attempt.
        usbtrace::start();
        return locked && ClockControl::activeMode() == 0;
    }
    bool resumeUsers() override { return a_.data_.resume(); }
    void startUsb() override {
        if (!a_.usb_) return;
        a_.usb_->followClock(ClockControl::activeMode());
        a_.usb_->start();
    }
private:
    ApplicationController &a_;
};
bool ApplicationController::ShutdownSteps::resume() {
    RefusedRestartSteps steps(a_);
    const auto result = RefusedRestart::resume(a_.guardStopped_, steps);
    a_.guardStopped_ = false;
    switch (result.guard) {
    case RefusedRestart::Guard::Untouched: break;
    case RefusedRestart::Guard::Armed: a_.guardConfirmation_.armed(Board::milliseconds()); break;
    case RefusedRestart::Guard::Safe: a_.guardNotice_ = tr(TextId::MsgRestartRefused360MhzGuardUnavailable200); break;
    case RefusedRestart::Guard::SafeFailed: a_.guardNotice_ = tr(TextId::MsgRestartRefusedClockFailureRunningOnHsi); break;
    }
    a_.panel_ = Panel::None;
    if (a_.uiReady_) a_.view_.measurement(a_.state_);
    a_.dataRefresh_ = true;
    return result.resumed;
}
void ApplicationController::requestShutdown(uint32_t now) {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (bridgeUi_.root && !closeBridge(now)) return;
#endif
    if (recoveryPending_ && confirmAction_ == ShutdownAction::Recovery) return; // An earlier Recovery dialog can still be open.
    if (panel_ == Panel::Bode) finishBode(now, Tooltip::Done, nullptr); // Every source of a shutdown: the sweep ends, restored.
    ShutdownSteps steps(*this);
    shutdownSequence_.begin(confirmAction_, now, steps);
    shutdown_ = shutdownSequence_.action();
}
void ApplicationController::serviceShutdown(uint32_t now) {
    if (!shutdownSequence_.active()) return;
    ShutdownSteps steps(*this);
    shutdownSequence_.service(now, steps);
    shutdown_ = shutdownSequence_.action();
    if (shutdownBacklightOff_ && shutdownSequence_.phase() == ShutdownSequence::Phase::Holding) {
        // Keep the shutdown failure warning visible for its existing pause.
        shutdownBacklightOff_ = false;
        applyBrightness();
    }
    // Shown over the refusal's own line: the clock the instrument now runs matters more.
    if (guardNotice_ && !shutdownSequence_.active()) { shutdownNotice(guardNotice_, now); guardNotice_ = nullptr; }
}
} // namespace openosc
