#pragma once
#include "openosc/i18n/text.hpp"
#include <cstddef>
#include <cstdint>

namespace openosc::ui {
// Settings' pages (GitHub #201 menu map): each its canonical parent for open(page, action); Back climbs
// the path actually taken, so a row that leads to another branch's page (Files & USB > Storage) returns
// where it was chosen.
enum class SettingsPage : uint8_t {
    Root, Display, StatusBar, Appearance, KeysAndTips, ScopeKeys, Tooltips, KeyGuide, Files, Usb, ClearFiles,
    Device, About, Storage, Memory, Performance, Power, PowerGenerator, BatteryCorrection, Calibration, Gain, Interleave, Count
};
enum class SettingsAction : uint8_t {
    None, Close, Back, Brightness, ReloadPreferences, Themes, About, Storage, Recovery, UsbRemote,
    RunProfile, Restart, BacklightTimeout, BacklightIdleLevel, PowerOffTimeout, RestoreSettings, Images, ClearImages,
    CalibrateZero,ReloadZero,FactoryZero,ShowFps,BatteryDisplay,BufferSize,CalibrateHardwareZero,
    GainChannel,GainRange,GainReference,GainReferenceStep,GainProbe,GainSpan,GainInForce,CalibrateGain,FactoryGain,
    InterleaveOffset,InterleaveInForce,InterleaveSaved,SaveInterleave,CancelInterleave,ResetInterleave,
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    UsbBridge,
#endif
    GeneratorStartup, GeneratorLayout, PanDirection, HoldTime, UsbController, Interleave, CalibrateInterleave, CalibrateInterleaveMatch, ClockIndicator,
    GainFactory, MatchGain, AutoKey, BatteryGain, BatteryOffset, SwapChannels,
    // Settings > Display > Tooltips (GitHub #108): a row each, in Tooltip order, then the critical ones (always on).
    TooltipUsage, TooltipUnavailable, TooltipProgress, TooltipDone, TooltipAdvisory, TooltipCritical,
    MenuLeftKey,
    MenuContrast, // Settings > Display > Menu contrast (GitHub #44): Theme or High contrast.
    MeasurementWake, // Settings > Power > Wake on measurement (GitHub #169): Off, DMM, Scope or Both.
    Captures, ClearCaptures, // Settings > Files & USB > Waveforms and Clear waveforms (GitHub #186).
    Companion,
    KeepScopeZoom, InvertScaleKeys,
    ScaleSteps, // Settings > Keys & tips > Scope shortcuts > V/div steps (GitHub #649): 1-2-5 or all.
    AutoOffset, // Settings > Display > Scope shortcuts > AUTO vertical offset (GitHub #348): Auto or Keep 0 V.
    GeneratorReference, // Settings > Device > Power > 1 kHz reference (GitHub #362): the automatic probe-compensation square.
    Language, // Settings > Language: the user interface's language (i18n), in each language's own name.
    AdjustmentPopups, // Settings > Display > Adjustment pop-ups (GitHub #395, #418): Off, DMM, Scope or Both.
    MeasureInterleave, // Scope calibration > Interleave offset > Start measurement (ZT706S, GitHub #405).
    // Display > Appearance: the instruments' own editors, opened from Settings and back to their row here.
    ScopeLayout, ScopeColors, MeterAppearance,
    MeterFunctionKeys, // Keys & tips > DMM function keys: Measurement > Function keys, back to its row here.
    F1Hold, F2Hold, F3Hold, F4Hold, // ScopeKeys::Function order.
    // Keys & tips > Key guide: each key tapped, then held, in KeyGuide's row order (read only).
    GuideF1, GuideF1Hold, GuideF2, GuideF2Hold, GuideF3, GuideF3Hold, GuideF4, GuideF4Hold, GuideMode, GuideModeHold,
    GuideMenu, GuideMenuHold, GuideHold, GuideHoldHold, GuideRel, GuideRelHold, GuideAuto, GuideAutoHold, GuideHoldMode,
    ClearCsvLogs, ClearSessions, ChannelMenuCycle,
    BatteryColor // Settings > Display > Battery color (GitHub #502): Default or a named colour.
};
struct SettingsEntry {
    TextId name;
    SettingsAction action = SettingsAction::None;
    SettingsPage child = SettingsPage::Count;
};
struct SettingsPageDefinition {
    TextId title;
    SettingsPage parent;
    const SettingsEntry *entries;
    unsigned count;
};
// The Settings pages and where the user is in them; SettingsProperties shows a page's rows.
class SettingsMenu {
public:
    static constexpr unsigned PageRows = 4; // Rows on one screen page (SettingsView), F1/F2 step by them.
    void open();
    // Opened straight on `page` at the row of `action` (a shortcut); Back climbs its canonical parents.
    void open(SettingsPage page, SettingsAction action);
    void select(unsigned row) { if (row < count()) selected_[unsigned(page())] = uint8_t(row); }
    bool back(); // False at the root: return to where Settings was opened from.
    // Opens the row's page (if it has one) and returns its action (None for a plain page).
    SettingsAction enter(unsigned row);
    const char *title() const { return tr(definition().title); }
    TextId titleId() const { return definition().title; }
    // The page's place: "Settings / Device / Power", each part the name of the row that leads to it
    // (`depth` parts at most, the nearest ones; the root is Settings). The number of parts written.
    unsigned path(char *output, size_t capacity, unsigned depth = 8) const;
    // The page's rows. Its Back row only where it shares the last screen page with others: a full
    // last page leaves Back to F4.
    unsigned count() const;
    const SettingsEntry &entry(unsigned row) const;
    const SettingsEntry &current() const { return entry(selected()); }
    unsigned selected() const { return selected_[unsigned(page())]; }
    SettingsPage page() const { return trail_[depth_ - 1]; }
    bool root() const { return depth_ == 1; }
    bool information() const { return page() == SettingsPage::About || page() == SettingsPage::Storage || page() == SettingsPage::Memory; }

private:
    static constexpr unsigned MaxDepth = 6;
    static const SettingsPageDefinition &definition(SettingsPage page);
    const SettingsPageDefinition &definition() const { return definition(page()); }
    void push(SettingsPage page) { if (depth_ < MaxDepth) trail_[depth_++] = page; else trail_[MaxDepth - 1] = page; }
    SettingsPage trail_[MaxDepth]{SettingsPage::Root};
    uint8_t depth_ = 1;
    uint8_t selected_[unsigned(SettingsPage::Count)]{};
};
} // namespace openosc::ui
