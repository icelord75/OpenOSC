#include "openosc/ui/settings/menu.hpp"
#include "openosc/board/current.hpp"
#include "openosc/ui/settings/key_guide.hpp"

namespace openosc::ui {
namespace {
using Page = SettingsPage;
using Action = SettingsAction;
// GitHub #201 menu map: the first four rows keep their places, Language opens the second page.
constexpr SettingsEntry root[] = {
    {TextId::SettingsDisplay, Action::None, Page::Display},
    {TextId::SettingsFilesAndUsb, Action::None, Page::Files},
    {TextId::SettingsDevice, Action::None, Page::Device},
#if defined(__arm__)
    {TextId::SettingsWirelessModule, Action::Companion},
#endif
    // Each language names this row in itself and in English ("Язык / Language"): found whatever is in force.
    {TextId::SettingsLanguage, Action::Language},
    {TextId::SettingsKeysAndTips, Action::None, Page::KeysAndTips},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry display[] = {
    {TextId::SettingsBrightness, Action::Brightness},
    {TextId::SettingsMenuContrast, Action::MenuContrast}, // Menus black with white text (GitHub #44).
    {TextId::SettingsStatusBar, Action::None, Page::StatusBar},
    {TextId::SettingsAppearance, Action::None, Page::Appearance},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry statusBar[] = {
    {TextId::SettingsTopBarCounter, Action::ShowFps},
    {TextId::SettingsBattery, Action::BatteryDisplay},
    {TextId::SettingsClockIndicator, Action::ClockIndicator}, // The Scope top bar's L/M/H run profile glyph (GitHub #47).
    {TextId::Back, Action::Back},
};
// The instruments' looks: a second way into each one's own editor, Back returns here.
constexpr SettingsEntry appearance[] = {
    {TextId::SettingsTheme, Action::None, Page::Theme},
    {TextId::SettingsScopeLayout, Action::ScopeLayout},
    {TextId::SettingsScopeColors, Action::ScopeColors},
    {TextId::SettingsDmmAppearance, Action::MeterAppearance},
    {TextId::SettingsReadingDigitsSize, Action::MeterReadingSize},
    {TextId::SettingsGeneratorLayout, Action::GeneratorLayout},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry theme[] = {
    {TextId::SettingsReloadThemeJson, Action::ReloadTheme},
    {TextId::SettingsUseBuiltInTheme, Action::BuiltinTheme},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry keysAndTips[] = {
    {TextId::SettingsScopeShortcuts, Action::None, Page::ScopeKeys},
    {TextId::SettingsDmmFunctionKeys, Action::MeterFunctionKeys},
    {TextId::SettingsLeftKeyInMenus, Action::MenuLeftKey},
    {TextId::SettingsAdjustmentPopups, Action::AdjustmentPopups}, // Scope and DMM pop-ups (GitHub #395, #418).
    {TextId::SettingsTooltips, Action::None, Page::Tooltips},
    {TextId::SettingsKeyGuide, Action::None, Page::KeyGuide},
    {TextId::Back, Action::Back},
};
// AUTO, the holds and the channel keys of the Scope waveform screen (ScopeKeys, issue #96).
constexpr SettingsEntry scopeKeys[] = {
    {TextId::SettingsAutoKey, Action::AutoKey},
    {TextId::SettingsAutoOffset, Action::AutoOffset},
    {TextId::SettingsF2Hold, Action::ResetHold},
    {TextId::SettingsF4Hold, Action::ShortcutHold},
    {TextId::SettingsKeepScopeZoom, Action::KeepScopeZoom},
    {TextId::SettingsPanDirection, Action::PanDirection},
    {TextId::SettingsInvertScaleKeys, Action::InvertScaleKeys},
    {TextId::SettingsSwapCh1Ch2, Action::SwapChannels}, // The Scope view's channel labels, colours and slots (plot::ChannelView).
    {TextId::SettingsF1Hold, Action::F1Hold},
    {TextId::SettingsF3Hold, Action::F3Hold},
    {TextId::Back, Action::Back},
};
// The transient notices each kind of Tooltip shows (GitHub #108); critical ones always show.
constexpr SettingsEntry tooltips[] = {
    {TextId::SettingsUsageTips, Action::TooltipUsage},
    {TextId::SettingsActionUnavailable, Action::TooltipUnavailable},
    {TextId::SettingsProgress, Action::TooltipProgress},
    {TextId::SettingsCompletions, Action::TooltipDone},
    {TextId::SettingsAdvisoryWarnings, Action::TooltipAdvisory},
    {TextId::SettingsCriticalAlerts, Action::TooltipCritical},
    {TextId::Back, Action::Back},
};
// Each key tapped and held on the screen Settings was opened from (KeyGuide; the rows name the keys).
constexpr SettingsEntry keyGuide[] = {
    {TextId::Count, Action::GuideF1}, {TextId::Count, Action::GuideF1Hold}, {TextId::Count, Action::GuideF2},
    {TextId::Count, Action::GuideF2Hold}, {TextId::Count, Action::GuideF3}, {TextId::Count, Action::GuideF3Hold},
    {TextId::Count, Action::GuideF4}, {TextId::Count, Action::GuideF4Hold}, {TextId::Count, Action::GuideMode},
    {TextId::Count, Action::GuideModeHold}, {TextId::Count, Action::GuideMenu}, {TextId::Count, Action::GuideMenuHold},
    {TextId::Count, Action::GuideHold}, {TextId::Count, Action::GuideHoldHold}, {TextId::Count, Action::GuideRel},
    {TextId::Count, Action::GuideRelHold}, {TextId::Count, Action::GuideAuto}, {TextId::Count, Action::GuideAutoHold},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry files[] = {
    {TextId::SettingsScreenshots, Action::Images},
    {TextId::SettingsWaveforms, Action::Captures}, // The Analyze exports in /openosc/CAPTURES (GitHub #186).
    {TextId::SettingsRecoveryUsbFiles, Action::Recovery},
    {TextId::SettingsUsb, Action::None, Page::Usb},
    {TextId::SettingsStorage, Action::Storage, Page::Storage}, // Device > Storage; Back returns here.
    {TextId::SettingsReloadSettingsJson, Action::ReloadPreferences},
    {TextId::SettingsClearFiles, Action::None, Page::ClearFiles},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry usb[] = {
    {TextId::SettingsUsbController, Action::UsbController},
#if OPENOSC_BOARD == 703
    {TextId::Count, Action::UsbBridge},
#endif
    {TextId::SettingsUsbRemote, Action::UsbRemote},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry clearFiles[] = {
    {TextId::SettingsClearScreenshots, Action::ClearImages},
    {TextId::SettingsClearWaveforms, Action::ClearCaptures},
    {TextId::LogCsvFiles, Action::ClearCsvLogs},
    {TextId::LogSavedSessions, Action::ClearSessions},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry device[] = {
    {TextId::SettingsPerformance, Action::None, Page::Performance},
    {TextId::SettingsPower, Action::None, Page::Power},
    {TextId::SettingsAbout, Action::About, Page::About},
    {TextId::SettingsStorage, Action::Storage, Page::Storage},
    {TextId::SettingsMemory, Action::None, Page::Memory}, // GitHub #458: static RAM, Flash and the GUI heap.
    {TextId::SettingsScopeCalibration, Action::None, Page::Calibration},
    {TextId::SettingsRestoreSettings, Action::RestoreSettings},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry performance[] = {
    {TextId::SettingsRunMode, Action::RunProfile},
    {TextId::SettingsRecordMemory, Action::BufferSize}, // Total points of the enabled channels.
    {TextId::SettingsRestartDevice, Action::Restart},
    {TextId::Back, Action::Back},
};
// The interleave choice sits next to the run mode it uses.
constexpr SettingsEntry selectablePerformance[] = {
    {TextId::SettingsRunMode, Action::RunProfile},
    {TextId::SettingsInterleaveCh1, Action::Interleave},
    {TextId::SettingsRecordMemory, Action::BufferSize},
    {TextId::SettingsRestartDevice, Action::Restart},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry power[] = {
    {TextId::SettingsBacklightTimeout, Action::BacklightTimeout},
    {TextId::SettingsIdleBacklight, Action::BacklightIdleLevel},
    {TextId::SettingsAutoPowerOff, Action::PowerOffTimeout},
    {TextId::SettingsWakeOnMeasurement, Action::MeasurementWake}, // GitHub #169: DMM changes, Scope triggers.
    {TextId::SettingsPowerOffHold, Action::HoldTime},
    {TextId::SettingsGenerator, Action::None, Page::PowerGenerator},
    {TextId::SettingsBatteryCorrection, Action::None, Page::BatteryCorrection},
    {TextId::Back, Action::Back},
};
// What the generator output does by itself: at startup, and the automatic probe-compensation square.
constexpr SettingsEntry powerGenerator[] = {
    {TextId::SettingsGeneratorAtStartup, Action::GeneratorStartup},
    {TextId::SettingsGeneratorReference, Action::GeneratorReference}, // GitHub #362: the automatic 1 kHz square.
    {TextId::Back, Action::Back},
};
// The battery display trim (GitHub #107), apart from the Status bar's choice of how it is shown.
constexpr SettingsEntry batteryCorrection[] = {
    {TextId::SettingsBatteryGain, Action::BatteryGain},
    {TextId::SettingsBatteryOffset, Action::BatteryOffset},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry calibration[] = {
    {TextId::SettingsHardwareZeroPwm, Action::CalibrateHardwareZero},
    {TextId::SettingsSoftwareZero, Action::CalibrateZero},
    {TextId::SettingsGain, Action::None,Page::Gain},
    {TextId::SettingsInterleaveOffset, Action::CalibrateInterleave}, // The ZT703S's, per clock (the ZT706S page has its own).
    {TextId::SettingsInterleaveGainAndTiming, Action::CalibrateInterleaveMatch},
    {TextId::SettingsReloadCalibrationJson, Action::ReloadZero},
    {TextId::SettingsUseFactoryZero, Action::FactoryZero},
    {TextId::Back, Action::Back},
};
// The ZT706S's (interleaved CH1): the same page with its service offset, set by hand or measured.
constexpr SettingsEntry interleaveCalibration[] = {
    {TextId::SettingsHardwareZeroPwm, Action::CalibrateHardwareZero},
    {TextId::SettingsSoftwareZero, Action::CalibrateZero},
    {TextId::SettingsGain, Action::None,Page::Gain},
    {TextId::SettingsInterleaveOffset, Action::None,Page::Interleave},
    {TextId::SettingsReloadCalibrationJson, Action::ReloadZero},
    {TextId::SettingsUseFactoryZero, Action::FactoryZero},
    {TextId::Back, Action::Back},
};
// The cell and its reference first, what they give next, then the operations.
constexpr SettingsEntry gain[] = {
    {TextId::SettingsChannel, Action::GainChannel},
    {TextId::SettingsVDiv, Action::GainRange},
    {TextId::SettingsProbe, Action::GainProbe},
    {TextId::SettingsReferenceAtTip, Action::GainReference},
    {TextId::SettingsReferenceStep, Action::GainReferenceStep},
    {TextId::SettingsExpectedSpan, Action::GainSpan},
    {TextId::SettingsGainInForce, Action::GainInForce},
    {TextId::SettingsFactoryGain, Action::GainFactory},       // GitHub #80: each channel's scale from the factory record.
    {TextId::SettingsStartMeasurement, Action::CalibrateGain},
    {TextId::SettingsMatchToOtherChannel, Action::MatchGain}, // The Channel above to the other one, on one source.
    {TextId::SettingsUseFactoryGain, Action::FactoryGain},
    {TextId::Back, Action::Back},
};
constexpr SettingsEntry interleave[] = {
    {TextId::SettingsOffset, Action::InterleaveOffset},
    {TextId::SettingsInForce, Action::InterleaveInForce},
    {TextId::SettingsSaved, Action::InterleaveSaved},
    {TextId::SettingsStartMeasurement, Action::MeasureInterleave}, // GitHub #405: the offset measured on grounded CH1 and saved.
    {TextId::SettingsSave, Action::SaveInterleave},
    {TextId::Cancel, Action::CancelInterleave},
    {TextId::SettingsResetToFactory, Action::ResetInterleave},
    {TextId::Back, Action::Back},
};
template <size_t N>
constexpr SettingsPageDefinition page(TextId title, Page parent, const SettingsEntry (&entries)[N]) {
    static_assert(N <= UINT8_MAX + 1U); // SettingsMenu stores one row index per page.
    return {title, parent, entries, N};
}
constexpr SettingsPageDefinition pages[] = {
    page(TextId::PageSettings, Page::Root, root),
    page(TextId::PageDisplay, Page::Root, display),
    page(TextId::PageStatusBar, Page::Display, statusBar),
    page(TextId::PageAppearance, Page::Display, appearance),
    page(TextId::PageTheme, Page::Appearance, theme),
    page(TextId::PageKeysAndTips, Page::Root, keysAndTips),
    page(TextId::PageScopeShortcuts, Page::KeysAndTips, scopeKeys),
    page(TextId::PageTooltips, Page::KeysAndTips, tooltips),
    page(TextId::PageKeyGuide, Page::KeysAndTips, keyGuide),
    page(TextId::PageFilesAndUsb, Page::Root, files),
    page(TextId::PageUsb, Page::Files, usb),
    page(TextId::PageClearFiles, Page::Files, clearFiles),
    page(TextId::PageDevice, Page::Root, device),
    {TextId::PageAbout, Page::Device, nullptr, 0},
    {TextId::PageStorage, Page::Device, nullptr, 0},
    {TextId::PageMemory, Page::Device, nullptr, 0},
    board::Current::Features.interleaveControl()
        ? page(TextId::PagePerformance, Page::Device, selectablePerformance)
        : page(TextId::PagePerformance, Page::Device, performance),
    page(TextId::PagePower, Page::Device, power),
    page(TextId::PageGenerator, Page::Power, powerGenerator),
    page(TextId::PageBatteryCorrection, Page::Power, batteryCorrection),
    board::Current::Features.adcInterleave
        ? page(TextId::PageScopeCalibration, Page::Device, interleaveCalibration)
        : page(TextId::PageScopeCalibration, Page::Device, calibration),
    page(TextId::PageGain, Page::Calibration, gain),
    page(TextId::PageInterleaveOffset, Page::Calibration, interleave),
};
static_assert(sizeof pages / sizeof *pages == unsigned(Page::Count));
static_assert(sizeof keyGuide / sizeof *keyGuide == KeyGuide::Rows + 1 &&
              unsigned(Action::GuideAutoHold) - unsigned(Action::GuideF1) + 1 == KeyGuide::Rows);
}
const SettingsPageDefinition &SettingsMenu::definition(SettingsPage page) {
    return pages[unsigned(page)];
}
} // namespace openosc::ui
