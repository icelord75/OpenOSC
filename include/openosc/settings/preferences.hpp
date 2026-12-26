#pragma once
#include "openosc/settings/run_mode.hpp"
#include "openosc/companion/time_zone.hpp"
#include "openosc/i18n/text.hpp"
#include "openosc/acquisition/ranges.hpp"
#include "openosc/acquisition/sample_plan.hpp"
#include "openosc/instrument/mode.hpp"
#include "openosc/measurement/meter_function.hpp"
#include "openosc/settings/instrument_preferences.hpp"
#include "openosc/generator/capabilities.hpp"
#include "openosc/platform/idle_policy.hpp"
#include "openosc/power/battery.hpp"
#include "openosc/settings/tooltips.hpp"
#include "openosc/settings/bode_preferences.hpp"
#include "openosc/settings/menu_contrast.hpp"
#include <cstdint>

namespace openosc {
struct Preferences {
    uint32_t brightness = 65, mode = 0;
    uint64_t timebaseNs = 1000000;
    uint32_t millivolts[2] = {500, 500}, meterFunction = 0;
    enum class ThemeMode : uint8_t { Custom, BuiltinDefaults, Builtin }; // One byte: the three after it make room for utcOffsetQuarters.
    ThemeMode theme = ThemeMode::Custom;
    // Settings > Wireless Module > Time zone: the fixed offset from UTC in quarter hours (companion::TimeZone);
    // 0 (UTC, older files) leaves the module's time as it is. Applied to the time shown and to new file
    // timestamps. Saved as utc_offset_minutes.
    int8_t utcOffsetQuarters = 0;
    bool useBuiltinTheme() const { return theme != ThemeMode::Custom; }
    uint8_t showFps = 1; // 0 off, 1 FPS, 2 sample rate (scope).
    // Settings > Display > Tooltips (GitHub #108): the kinds hidden, a bit each (Tooltips); 0 (older
    // files) shows all. In showFps's word: the layout keeps its size.
    uint8_t tooltipsHidden = 0;
    uint8_t batteryDisplay = 0; // 0 icon, 1 volts, 2 percent.
    // The battery display trim (power::BatteryGauge::trim, GitHub #107), per instrument: gain in 0.1 %
    // steps and offset in mV; zero (older files) shows the factory scale. One word with batteryDisplay.
    int8_t batteryGainPermille = 0;
    int16_t batteryOffsetMv = 0;
    // Bytes beside batteryOffsetMv, with bode after them: the space four 32-bit words took (sizeof checked below).
    uint8_t panReverse = 0;                   // Left/Right pan: 0 moves the view, 1 the waveform.
    uint8_t clockIndicator = 0;               // Scope top bar L/M/H run profile glyph: 0 off (older files), 1 on.
    uint8_t holdTime = 2;                     // REL power-off hold: HoldTimes index.
    static constexpr uint32_t HoldTimes[] = {1000, 1500, 2000};
    uint32_t holdMs() const { return HoldTimes[holdTime < 3 ? holdTime : 2]; }
    // Settings > Files & USB > USB controller: 1 enabled (USB data at every clock profile),
    // 0 disabled (the OTG controller stays off; Recovery's USB disk is not affected), 2 Auto (GitHub
    // #170: on while a computer is there, usb::AutoPolicy). Older files: enabled.
    static constexpr uint8_t UsbDisabled = 0, UsbEnabled = 1, UsbAuto = 2, UsbControllerCount = 3;
    uint8_t usbController = UsbEnabled;
    BodePreferences bode; // Analyze > Bode setup (GitHub #124), in the file's scope object.
    // Shape and duty in 16 bits each: the word they free holds the ZT703S AWG sample rate, S/s
    // (generator::Settings::arbitrarySamplesPerSecond), so the size stays.
    uint8_t generatorShape = 0, generatorLevel = 0;
    uint16_t generatorDutyPermille = 500;
    // Status bar > Battery color (#502). Use the padding before generatorArbitraryRate.
    // Inherit keeps the current screen's text color. The low-battery warning always takes priority.
    uint8_t batteryColor = ColorValue::Inherit;
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    bool usbBridge = false;
#endif
    static constexpr bool batteryColorValid(uint8_t color) { return color < ColorCatalog::Swatches || color == ColorValue::Inherit; }
    uint32_t generatorArbitraryRate = 1024000;
    bool menuLeftStep = false; // Settings > Display > Left key in menus. Uses the padding before generatorMillihertz.
    MenuContrast menuContrast = MenuContrast::Theme; // Settings > Display > Menu contrast (GitHub #44). The same padding.
    // Settings > Language: the i18n language index (i18n::find of settings.json display.language;
    // absent in older files, or unknown: English). The same padding.
    uint8_t language = 0;
    // Settings > Display > DMM: remember function (GitHub #228). F1-F4 from another key's group return to
    // that group's last function instead of its first. Uses the last byte of padding before generatorMillihertz.
    bool meterRememberFunction = false;
    uint64_t generatorMillihertz = 1000000; // uint64: the ZT706S module reaches 10 MHz = 1e10 mHz.
    uint16_t generatorMinimumCode = 1000, generatorMaximumCode = 3000;
    generator::Program generatorProgram;
    uint8_t generatorSquareDrive = 0; // generator::SquareDrive (ZT703S Dedicated square): 0 factory, 1 PWM.
    bool generatorReference = true; // Automatic 1 kHz while the Scope is active and the user's output is off.
    // Settings > Display > Adjustment pop-ups (GitHub #395, #418): Off, DMM, Scope or Both. Scope: a value
    // pop-up on the Scope view while a setting changes; DMM: the function the DMM settles on after F1-F4.
    // Absent from older files: none; their On (the Scope's key alone) covers both screens (PreferencesJson).
    // In the padding after generatorReference.
    bool scopeAdjustmentPopups = false, meterAdjustmentPopups = false;
    // Startup output (GeneratorStartup): 0 off after power-up, 1 restore the last confirmed state;
    // generatorLastOutput is that state (1 on). A byte each, with companionState
    // after them: the word they free holds it (the struct is at its size limit, 632).
    uint8_t generatorStartup = 0, generatorLastOutput = 0;
    // Wireless Module retention: bit 0 = the last user-confirmed link power (0 off, 1 on); bits 1-2 = the
    // last confirmed Wi-Fi mode (protocol::Mode: 0 Off, 1 Station, 2 AccessPoint). At startup
    // serviceCompanion restores the power and re-applies the mode when the power bit is 1. Bit 3 = a
    // module is fitted: set once one answers, cleared when a start this boot gets no answer; only then
    // does the status bar show the wireless glyph (companion::wirelessGlyph). Bits 4-7 are free.
    uint8_t companionState = 0;
    uint8_t companionPower() const { return companionState & 1; }
    uint8_t companionWifiMode() const { return (companionState >> 1) & 3; }
    bool companionInstalled() const { return (companionState & 8) != 0; }
    void setCompanionPower(bool on) { companionState = (uint8_t)((companionState & ~1u) | (on ? 1u : 0u)); }
    void setCompanionWifiMode(uint8_t mode) { companionState = (uint8_t)((companionState & ~6u) | ((mode & 3u) << 1)); }
    void setCompanionInstalled(bool fitted) { companionState = (uint8_t)((companionState & ~8u) | (fitted ? 8u : 0u)); }
    GeneratorArrangement generatorArrangement; // The main GEN screen's blocks (default: frequency, preview, buttons).
    // Settings > Keys & tips > Scope shortcuts > Swap CH1/CH2: 1 shows input CH1 as the on-screen CH2
    // and CH2 as CH1 in the Scope view (plot::ChannelView); 0 (older files) as wired. In the padding
    // after the 3-byte arrangement.
    uint8_t swapChannels = 0;
    // Older clients expect the SCPI profile in the model field of *IDN? (#551).
    bool legacyIdentity = true;
    uint16_t generatorAmplitudeMillivolts = 3000; // ZT706S module, 0..5000 mV.
    uint16_t generatorFullScaleMillivolts = generator::DacScale::Default; // ZT703S DAC, independent of the codes.
    ScopePreferences scope;
    MeterPreferences meter;
    IdleSettings idle;
    bool validProgram() const {
        if (!generatorProgram.valid()) return false;
        if (!generatorProgram.active()) return true;
        if (!generator::Capabilities::Levels || generatorShape >= generator::StandardShapes) return false;
        const auto top = generator::Capabilities::maximumMillihertz(generator::Shape(generatorShape), generator::Level::Custom);
        return generatorProgram.bursting() ? generatorMillihertz <= top
                                           : uint64_t(generator::Program::Hertz[generatorProgram.high]) * 1000 <= top;
    }
    bool valid() const {
        scope::SamplePlan sampling;
        return brightness >= 10 && brightness <= 100 && mode < InstrumentModeCount && timebaseNs >= 10 &&
               timebaseNs <= 20000000000ULL && scope::VoltageRanges::contains(millivolts[0]) &&
               scope::VoltageRanges::contains(millivolts[1]) && meterFunction < MeterFunctionCount &&
               theme <= ThemeMode::Builtin && showFps <= 2 && Tooltips::valid(tooltipsHidden) && batteryDisplay < 3 && batteryColorValid(batteryColor) && power::BatteryGauge::trimValid(batteryGainPermille, batteryOffsetMv) && panReverse < 2 && clockIndicator <= 1 && swapChannels <= 1 && companion::TimeZone::known(utcOffsetQuarters) && unsigned(menuContrast) < MenuContrastCount && language < i18n::LanguageCount && holdTime < 3 && usbController < UsbControllerCount && bode.valid() &&
               validProgram() && generator::DacScale::valid(generatorFullScaleMillivolts) &&
               generatorShape < generator::ShapeCount && generator::ArbitraryLimits::rate(generatorArbitraryRate) &&
               generatorMillihertz >= generator::Capabilities::MinimumMillihertz &&
               generatorMillihertz <= generator::Capabilities::maximumMillihertz(generator::Shape(generatorShape),generator::Level(generatorLevel)) &&
               generatorDutyPermille >= generator::Capabilities::MinimumDutyPermille &&
               generatorDutyPermille <= generator::Capabilities::MaximumDutyPermille &&
               generatorAmplitudeMillivolts <= generator::Capabilities::amplitudeLimitMillivolts(generator::Shape(generatorShape), generatorMillihertz) &&
               (!generator::Capabilities::AmplitudeStepMillivolts || !(generatorAmplitudeMillivolts % (generator::Capabilities::AmplitudeStepMillivolts ? generator::Capabilities::AmplitudeStepMillivolts : 1))) &&
               generatorLevel<4 && generatorSquareDrive<2 && generatorStartup<2 && generatorLastOutput<2 && companionWifiMode()<3 && generatorArrangement.valid() && generatorMinimumCode<=generatorMaximumCode &&
               generatorMaximumCode<=4095 && scope.valid() && meter.valid() && idle.valid() &&
               scope::SamplePlan::calculate(timebaseNs,
                    scope::RecordBudget::perChannel(scope.recordPoints,scope::RecordBudget::channels(scope.enabled[0],scope.enabled[1])),
                    RunModes[scope.runMode].maximumSampleRate(),scope::RecordBudget::Maximum,sampling);
    }
};
#if defined(__arm__)
// Several stacks hold a Preferences (the load's candidate and its parse's, the defaults): it must not grow.
static_assert(sizeof(Preferences) <= 632, "Preferences grew: it sits on the stack");
#endif
} // namespace openosc
