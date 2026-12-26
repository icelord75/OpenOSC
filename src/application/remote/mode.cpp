#include "openosc/application/controller.hpp"
#include "openosc/platform/board.hpp"
#include "openosc/platform/power.hpp"
#include "openosc/platform/clocks.hpp"

namespace openosc {
// Remote keeps the profile that runs, and a host may change it as in Standalone. The HSI fallback has
// no USB data: no Remote on it.
bool ApplicationController::setRemote(bool enabled, const char *left) {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (enabled && bridgeUi_.root) return false;
#endif
    // Without a UI the keys are locked anyway; leaving Remote then means bringing the display up.
    if (enabled == remote_ && (enabled || uiReady_)) return true;
    if (recorder_ || shots_.busy() || data_.scopeRecording() || data_.dmmBusy() || data_.zeroBusy() || panel_ == Panel::InterleaveMatch) return false;
    const auto now = Board::milliseconds(); if (!cancelAuto(now)) return false;
    if (enabled && panel_ == Panel::Bode) finishBode(now, Tooltip::Done, nullptr); // Restored before the host takes over.
    if (enabled && bodeOwns()) return false; // Its restore refused (busy) or unconfirmed: tried again, then Remote.
    if (enabled) {
        if (images_.clearing() || (captures_ && captures_->clearing()) || logsClearing()) return false;
        // Refused before anything is cancelled.
        if (imageReader_.busy() || recoveryPending_ || shutdown_ != Shutdown::None || ClockControl::activeMode() >= RunModeCount)
            return false;
        // The local panels, menus and image view close (their keys are locked); the display stays on.
        imageReader_.cancel(); imageShowing_ = false;
        dropEdit(now);
        panel_ = Panel::None; state_.settingsOpen = false;
        remote_ = true;
        if (uiReady_) { view_.measurement(state_); dataRefresh_ = true; }
    } else {
        if (!uiReady_) { // The headless fallback: the display is brought up now.
            uiReady_ = display_.initialize();
            if (!uiReady_) return false;
            if (prefs_.useBuiltinTheme()) themes_.loadBuiltin();
            else themes_.reload();
            buildView();
            display_.enabled(true);
        }
        remote_ = false;
        idle_.activity(now); dimmed_=false;
        applyBrightness();
        dataRefresh_ = true; view_.measurement(state_);
        if (left) view_.notify(Tooltip::Done, left, now);
    }
    return true;
}
} // namespace openosc
