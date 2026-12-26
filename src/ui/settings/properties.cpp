#include "openosc/ui/settings/properties.hpp"
#include "openosc/ui/settings/key_guide.hpp"
#include "openosc/acquisition/record_depths.hpp"
#include "openosc/platform/idle_policy.hpp"
#include "openosc/settings/run_mode.hpp"
#include "openosc/ui/scope/format.hpp"
#include "openosc/usb/clock_policy.hpp"
#include "openosc/settings/tooltips.hpp"
#include "openosc/acquisition/interleave.hpp"
#include "openosc/i18n/utf8.hpp"
#include "openosc/ui/editors/color_rows.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace openosc::ui {
namespace {
using Action = SettingsAction;
constexpr const auto &Backlight = IdleSettings::BacklightChoices;
constexpr unsigned BacklightCount = sizeof Backlight / sizeof *Backlight;
constexpr unsigned DimCount = sizeof IdleSettings::DimLevels / sizeof *IdleSettings::DimLevels;
constexpr unsigned OffCount = sizeof IdleSettings::OffChoices / sizeof *IdleSettings::OffChoices;
constexpr TextId Batteries[] = {TextId::BatteryIcon, TextId::BatteryVolts, TextId::BatteryPercent};
constexpr int32_t BatteryOffsetStepMv = 5;
// Settings > Keys & tips > Scope shortcuts (ScopeKeys), in the order of their enums.
constexpr TextId AutoKeys[] = {TextId::AutoKeyQuick, TextId::AutoKeyClassic};
static_assert(sizeof AutoKeys / sizeof *AutoKeys == unsigned(ScopeKeys::Auto::Count));
static_assert(unsigned(Action::F4Hold) - unsigned(Action::F1Hold) + 1 == ScopeKeys::FunctionCount);
unsigned holdKey(Action action) { return unsigned(action) - unsigned(Action::F1Hold); }
// Key guide's rows: KeyGuide's row of the action (KeyGuide::Rows for any other).
unsigned guideRow(Action action) {
    return action >= Action::GuideF1 && action <= Action::GuideHoldMode ? unsigned(action) - unsigned(Action::GuideF1) : KeyGuide::Rows;
}
// The Tooltips page's rows, in Tooltip order (TooltipUsage..TooltipAdvisory).
bool tooltipRow(Action action) { return action >= Action::TooltipUsage && action <= Action::TooltipAdvisory; }
Tooltip tooltipOf(Action action) { return Tooltip(unsigned(action) - unsigned(Action::TooltipUsage)); }
static_assert(unsigned(Action::TooltipAdvisory) - unsigned(Action::TooltipUsage) + 1 == Tooltips::Optional);
// Settings > Display > Adjustment pop-ups (GitHub #418): Off, DMM, Scope, Both, a bit per screen, named and
// ordered as Measurement wake's choices.
constexpr unsigned AdjustmentMeter = 1, AdjustmentScope = 2, AdjustmentScreenCount = 4;
static_assert(unsigned(IdleSettings::Wake::Meter) == AdjustmentMeter && unsigned(IdleSettings::Wake::Scope) == AdjustmentScope &&
              unsigned(IdleSettings::Wake::Both) == (AdjustmentMeter | AdjustmentScope) && IdleSettings::WakeCount == AdjustmentScreenCount);
template <size_t N> unsigned indexOf(uint32_t value, const uint32_t (&choices)[N]) {
    for (unsigned i = 0; i < N; ++i) if (choices[i] == value) return i;
    return N;
}
void seconds(uint32_t value, const char *unit, char *output, size_t capacity) {
    if (value) std::snprintf(output, capacity, "%lu %s", (unsigned long)value, unit);
    else i18n::copy(output, capacity, TextId::Off);
}
}
PropertyKind SettingsProperties::kind(unsigned row) const {
    const auto &entry = menu_.entry(row);
    if (entry.child != SettingsPage::Count) return PropertyKind::Page;
    if (CalibrationRows::handles(entry.action)) return calibration_.kind(entry.action);
    if (holdKey(entry.action) < ScopeKeys::FunctionCount) return PropertyKind::Choice;
    switch (entry.action) {
    case Action::Brightness: case Action::BatteryGain: case Action::BatteryOffset: return PropertyKind::Number;
    case Action::SwapChannels: case Action::KeepScopeZoom:
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    case Action::UsbBridge:
#endif

    case Action::InvertScaleKeys: case Action::ChannelMenuCycle: case Action::GeneratorReference: return PropertyKind::Toggle;
    case Action::AdjustmentPopups: case Action::ShowFps: case Action::ClockIndicator: case Action::PanDirection: case Action::MenuLeftKey: case Action::MenuContrast: case Action::HoldTime:
    case Action::BatteryDisplay: case Action::BatteryColor: case Action::RunProfile: case Action::BufferSize:
    case Action::BacklightTimeout: case Action::BacklightIdleLevel: case Action::PowerOffTimeout: case Action::MeasurementWake:
    case Action::GeneratorStartup: case Action::UsbController: case Action::Interleave:
    case Action::AutoKey: case Action::AutoOffset: case Action::ScaleSteps: case Action::Language:
        return PropertyKind::Choice;
    case Action::TooltipCritical: return PropertyKind::Info; // Nothing to choose.
    // A way into another screen's editor or the Wireless Module menu: opened as a page, Back returns here.
    case Action::ScopeLayout: case Action::ScopeColors: case Action::MeterAppearance: case Action::MeterFunctionKeys:
    case Action::GeneratorLayout: case Action::Companion: return PropertyKind::Page;
    default:
        if (guideRow(entry.action) < KeyGuide::Rows) return PropertyKind::Info;
        return tooltipRow(entry.action) ? PropertyKind::Choice : PropertyKind::Action;
    }
}
TextId SettingsProperties::nameId(unsigned row) const { return menu_.entry(row).name; }
void SettingsProperties::name(unsigned row, char *output, size_t capacity) const {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (action(row) == Action::UsbBridge) { utf8::copy(output, capacity, "USB-UART Bridge"); return; }
#endif
    if (const unsigned key = guideRow(action(row)); key < KeyGuide::Rows) KeyGuide::name(key, output, capacity); // The key as printed.
    else PropertyList::name(row, output, capacity);
}
unsigned SettingsProperties::options(unsigned row) const {
    if (holdKey(action(row)) < ScopeKeys::FunctionCount) return ScopeKeys::shortcutCount();
    if (CalibrationRows::handles(action(row))) return calibration_.options(action(row));
    switch (action(row)) {
    case Action::Language: return i18n::languageCount();
    case Action::ShowFps: return 3;
    case Action::ClockIndicator: case Action::SwapChannels: return 2;
    case Action::AdjustmentPopups: return AdjustmentScreenCount;
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    case Action::UsbBridge:
#endif

    case Action::PanDirection: case Action::MenuLeftKey: case Action::KeepScopeZoom:
    case Action::InvertScaleKeys: case Action::ChannelMenuCycle: case Action::GeneratorReference:
    case Action::AutoOffset: case Action::ScaleSteps: return 2;
    case Action::MenuContrast: return MenuContrastCount;
    case Action::HoldTime: return 3;
    case Action::BatteryDisplay: return 3;
    case Action::BatteryColor: return ColorRows::CustomOption; // Default and the named colours: no custom RGB.
    case Action::RunProfile: return RunModeCount;
    case Action::BufferSize: return scope::RecordBudget::StepCount;
    case Action::BacklightTimeout: return BacklightCount;
    case Action::BacklightIdleLevel: return DimCount;
    case Action::PowerOffTimeout: return OffCount;
    case Action::MeasurementWake: return IdleSettings::WakeCount;
    case Action::GeneratorStartup: return 2;
    case Action::UsbController: return Preferences::UsbControllerCount; // Disabled, Enabled, Auto (GitHub #170).
    case Action::Interleave: return board::Current::Features.interleaveControl() ? 3 : 2; // Off, On, Auto.
    case Action::AutoKey: return unsigned(ScopeKeys::Auto::Count);
    default: return tooltipRow(action(row)) ? 2 : 0; // Off, On.
    }
}
unsigned SettingsProperties::option(unsigned row) const {
    if (const auto key = holdKey(action(row)); key < ScopeKeys::FunctionCount)
        return ScopeKeys::shortcutIndex(prefs_.scope.keys.destination(key));
    if (CalibrationRows::handles(action(row))) return calibration_.option(action(row));
    switch (action(row)) {
    case Action::Language: return prefs_.language;
    case Action::ShowFps: return prefs_.showFps;
    case Action::ClockIndicator: return prefs_.clockIndicator;
    case Action::KeepScopeZoom: return prefs_.scope.keys.keepZoom;
    case Action::InvertScaleKeys: return prefs_.scope.keys.invertScale;
    case Action::ChannelMenuCycle: return prefs_.scope.keys.channelMenuCycle;
    case Action::AutoOffset: return prefs_.scope.keys.keepOffset;
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    case Action::UsbBridge: return prefs_.usbBridge;
#endif

    case Action::ScaleSteps: return prefs_.scope.keys.allScaleSteps;
    case Action::GeneratorReference: return prefs_.generatorReference != 0;
    case Action::SwapChannels: return prefs_.swapChannels;
    case Action::AdjustmentPopups: return (prefs_.scopeAdjustmentPopups ? AdjustmentScope : 0) | (prefs_.meterAdjustmentPopups ? AdjustmentMeter : 0);
    case Action::PanDirection: return prefs_.panReverse;
    case Action::MenuLeftKey: return prefs_.menuLeftStep;
    case Action::MenuContrast: return unsigned(prefs_.menuContrast);
    case Action::HoldTime: return prefs_.holdTime;
    case Action::BatteryDisplay: return prefs_.batteryDisplay;
    case Action::BatteryColor: return ColorRows::option(ColorValue::named(prefs_.batteryColor));
    case Action::RunProfile: return RunModeMenu::position(activeRunMode_ < RunModeCount ? activeRunMode_ : prefs_.scope.runMode);
    case Action::BufferSize: return indexOf(prefs_.scope.recordPoints, scope::RecordBudget::Steps);
    case Action::BacklightTimeout: return indexOf(prefs_.idle.backlightSeconds, Backlight);
    case Action::BacklightIdleLevel: return indexOf(prefs_.idle.dimPercent, IdleSettings::DimLevels);
    case Action::PowerOffTimeout: return indexOf(prefs_.idle.powerOffMinutes, IdleSettings::OffChoices); // An old value: none.
    case Action::MeasurementWake: return unsigned(prefs_.idle.wake);
    case Action::GeneratorStartup: return prefs_.generatorStartup;
    case Action::UsbController: return prefs_.usbController;
    case Action::Interleave: return prefs_.scope.interleave;
    case Action::AutoKey: return unsigned(prefs_.scope.keys.automatic);
    default: return tooltipRow(action(row)) && Tooltips::shown(prefs_.tooltipsHidden, tooltipOf(action(row)));
    }
}
void SettingsProperties::optionName(unsigned row, unsigned index, char *output, size_t capacity) const {
    if (holdKey(action(row)) < ScopeKeys::FunctionCount) return KeyGuide::shortcutName(index, output, capacity);
    if (CalibrationRows::handles(action(row))) { calibration_.optionName(action(row), index, output, capacity); return; }
    const auto text = [&](TextId id) { i18n::copy(output, capacity, id); };
    switch (action(row)) {
    case Action::Language: { // Each in its own name and in English ("Deutsch / German").
        const char *native = i18n::nativeName(uint8_t(index)), *english = tr(uint8_t(index), TextId::LanguageEnglishName, i18n::Variant::Full);
        if (!std::strcmp(native, english)) utf8::copy(output, capacity, native);
        else std::snprintf(output, capacity, "%s / %s", native, english);
        break;
    }
    case Action::BatteryDisplay: text(Batteries[index % 3]); break;
    case Action::BatteryColor: utf8::copy(output, capacity, index < ColorRows::CustomOption ? ColorRows::optionName(index) : ""); break;
    case Action::ShowFps: { static constexpr TextId counters[] = {TextId::Off, TextId::CounterFps, TextId::CounterSampleRate}; text(counters[index % 3]); break; }
    case Action::PanDirection: text(index ? TextId::PanMoveWaveform : TextId::PanMoveView); break;
    case Action::MenuLeftKey: text(index ? TextId::LeftKeyStep : TextId::Back); break;
    case Action::AutoOffset: text(index ? TextId::AutoOffsetKeepZero : TextId::Auto); break;
    case Action::ScaleSteps: if (index) text(TextId::ScaleStepsAll); else utf8::copy(output, capacity, "1-2-5"); break;
    case Action::MenuContrast: text(MenuContrastNames[index % MenuContrastCount]); break;
    case Action::AdjustmentPopups: text(IdleSettings::WakeNames[index % AdjustmentScreenCount]); break;
    case Action::ClockIndicator: case Action::SwapChannels:
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    case Action::UsbBridge:
#endif

    case Action::KeepScopeZoom: case Action::InvertScaleKeys: case Action::ChannelMenuCycle:
    case Action::GeneratorReference: case Action::TooltipUsage: case Action::TooltipUnavailable: case Action::TooltipProgress:
    case Action::TooltipDone: case Action::TooltipAdvisory: text(index ? TextId::On : TextId::Off); break;
    case Action::HoldTime: { static constexpr const char *holds[] = {"1 s", "1.5 s", "2 s"}; std::snprintf(output, capacity, "%s", holds[index % 3]); break; }
    case Action::RunProfile: {
        const auto &mode = RunModes[RunModeMenu::mode(index)];
        i18n::format<TextId::RunProfileOption>(output, capacity, i18n::Integer(long(mode.coreHz / 1000000UL)),
                                               i18n::Integer(long(mode.maximumSampleRate() / 1000000UL))); // The capture maximum, MS/s.
        break;
    }
    case Action::BufferSize: {
        char points[10];
        plot::Format::points(scope::RecordBudget::Steps[index % scope::RecordBudget::StepCount], points, sizeof points);
        i18n::format<TextId::TotalPoints>(output, capacity, points);
        break;
    }
    case Action::BacklightTimeout: {
        const auto timeout = Backlight[index % BacklightCount];
        const bool minutes = timeout > 120 && timeout % 60 == 0;
        seconds(minutes ? timeout / 60 : timeout, minutes ? "min" : "s", output, capacity);
        break;
    }
    case Action::BacklightIdleLevel:
        if (IdleSettings::DimLevels[index % DimCount]) std::snprintf(output, capacity, "%lu%%", (unsigned long)IdleSettings::DimLevels[index % DimCount]);
        else text(TextId::Off);
        break;
    case Action::PowerOffTimeout: seconds(IdleSettings::OffChoices[index % OffCount], "min", output, capacity); break;
    case Action::MeasurementWake: text(IdleSettings::WakeNames[index % IdleSettings::WakeCount]); break;
    case Action::GeneratorStartup: text(index ? TextId::RestoreLast : TextId::Off); break;
    case Action::Interleave: // On says when it runs.
        // Auto: the ZT706S factory's rule, the ZT703S's as MKR firmware (CH1 alone at 10/25 ns, 200/280 MHz).
        text(index == 2 ? (board::Current::Features.adcInterleave ? TextId::InterleaveAutoFactory : TextId::InterleaveAutoCh1)
             : index ? TextId::InterleaveOnAlone : TextId::Off);
        break;
    case Action::AutoKey: text(AutoKeys[index % unsigned(ScopeKeys::Auto::Count)]); break;
    case Action::UsbController:
        text(index == Preferences::UsbAuto ? TextId::Auto : index ? TextId::Enabled : TextId::Disabled);
        break;
    default: PropertyList::optionName(row, index, output, capacity); break;
    }
}
void SettingsProperties::value(unsigned row, char *output, size_t capacity) const {
    if (CalibrationRows::handles(action(row))) { calibration_.value(action(row), output, capacity); return; }
    const auto text = [&](TextId id) { i18n::copy(output, capacity, id); };
    switch (action(row)) {
    case Action::Brightness: std::snprintf(output, capacity, "%lu%%", (unsigned long)prefs_.brightness); break;
    case Action::TooltipCritical: text(TextId::AlwaysOn); break;
    case Action::BatteryGain: { // +1.5 %: 0.1 % steps.
        const int gain = prefs_.batteryGainPermille;
        std::snprintf(output, capacity, "%s%d.%d %%", gain < 0 ? "-" : gain ? "+" : "", std::abs(gain) / 10, std::abs(gain) % 10);
        break;
    }
    case Action::BatteryOffset: std::snprintf(output, capacity, prefs_.batteryOffsetMv ? "%+d mV" : "%d mV", int(prefs_.batteryOffsetMv)); break;
    case Action::RunProfile: { // What runs; the saved profile only where it differs (one that did not lock).
        const i18n::Integer saved{long(RunModes[prefs_.scope.runMode].coreHz / 1000000UL)};
        if (activeRunMode_ >= RunModeCount) i18n::format<TextId::RunProfileHsiSaved>(output, capacity, saved);
        else if (activeRunMode_ != prefs_.scope.runMode)
            i18n::format<TextId::RunProfileSaved>(output, capacity, i18n::Integer(long(RunModes[activeRunMode_].coreHz / 1000000UL)), saved);
        else std::snprintf(output, capacity, "%lu MHz", (unsigned long)RunModes[activeRunMode_].coreHz / 1000000UL);
        break;
    }
    case Action::PowerOffTimeout:
        if (option(row) < OffCount) optionName(row, option(row), output, capacity);
        else i18n::format<TextId::MinutesOld>(output, capacity, i18n::Integer(long(prefs_.idle.powerOffMinutes)));
        break;
    case Action::GeneratorStartup: // The choice, and with Restore last what the next boot does.
        if (prefs_.generatorStartup) i18n::format<TextId::RestoreLastState>(output, capacity, tr(prefs_.generatorLastOutput ? TextId::OutputOn : TextId::OutputOff));
        else text(TextId::Off);
        break;
    case Action::Interleave: { // Off, or On and what it does now: its rate, or the first thing it waits for.
        using C = scope::InterleaveConditions;
        const uint32_t b = interleave_.blockers;
        const char *mode = tr(prefs_.scope.interleave == 2 ? TextId::Auto : TextId::On);
        if (!prefs_.scope.interleave) text(TextId::Off);
        else if (!b && interleave_.calibrated) i18n::format<TextId::InterleaveActive>(output, capacity, mode);
        else if (!b) i18n::format<TextId::InterleaveActiveUncalibrated>(output, capacity, mode);
        else i18n::format<TextId::InterleaveWaits>(output, capacity, mode,
                                                   b & C::Channels ? tr(TextId::InterleaveWaitCh2) : b & C::Timebase ? "10/25 ns" : b & C::Rolling ? tr(TextId::InterleaveWaitRoll) :
                                                   b & C::BusLoaded ? tr(TextId::InterleaveWaitGeneratorDac) : b & C::Internal ? tr(TextId::InterleaveWaitTrial)
                                                   : tr(TextId::InterleaveWaitRunMode));
        break;
    }
    case Action::CalibrateInterleave: // The offset of the clock that runs, or that it has none yet.
        if (interleave_.measuring) text(TextId::Measuring);
        else if (!interleave_.calibrated) text(TextId::NotMeasured);
        else {
            const int tenths = int(interleave_.offset * 10 + (interleave_.offset < 0 ? -0.5f : 0.5f));
            char number[16];
            std::snprintf(number, sizeof number, "%c%d.%d", tenths < 0 ? '-' : '+', std::abs(tenths) / 10, std::abs(tenths) % 10);
            i18n::format<TextId::AdcCodes>(output, capacity, number);
        }
        break;
    case Action::MeasureInterleave: if (interleave_.measuring) text(TextId::Measuring); else if (capacity) *output = 0; break; // ZT706S.
    case Action::UsbController: { // The choice, and with Enabled or Auto whether the clock that runs allows it.
        const char *mode = tr(prefs_.usbController == Preferences::UsbAuto ? TextId::Auto : TextId::Enabled);
        if (!prefs_.usbController) text(TextId::Disabled);
        else if (usb::ClockPolicy::allows(activeRunMode_)) utf8::copy(output, capacity, mode);
        else i18n::format<TextId::UsbOffOnHsi>(output, capacity, mode);
        break;
    }
    case Action::BufferSize: case Action::BacklightTimeout: case Action::BacklightIdleLevel:
        if (option(row) < options(row)) optionName(row, option(row), output, capacity);
        else if (action(row) == Action::BufferSize) {
            char points[10]; plot::Format::points(prefs_.scope.recordPoints, points, sizeof points);
            i18n::format<TextId::TotalPoints>(output, capacity, points);
        } else seconds(action(row) == Action::BacklightTimeout ? prefs_.idle.backlightSeconds : prefs_.idle.dimPercent,
                       action(row) == Action::BacklightTimeout ? "s" : "%", output, capacity);
        break;
    default:
        if (const unsigned key = guideRow(action(row)); key < KeyGuide::Rows)
            KeyGuide::value(key, mode_, prefs_.scope.keys, output, capacity, prefs_.meter.f4);
        else PropertyList::value(row, output, capacity);
        break;
    }
}
bool SettingsProperties::choose(unsigned row, unsigned index) {
    if (index >= options(row)) return false;
    if (const auto key = holdKey(action(row)); key < ScopeKeys::FunctionCount) {
        prefs_.scope.keys.holds[key] = ScopeKeys::shortcutAt(index);
        return true;
    }
    if (CalibrationRows::handles(action(row))) return calibration_.choose(action(row), index);
    switch (action(row)) {
    case Action::Language: prefs_.language = uint8_t(index); break;
    case Action::ShowFps: prefs_.showFps = index; break;
    case Action::ClockIndicator: prefs_.clockIndicator = index; break;
    case Action::KeepScopeZoom: prefs_.scope.keys.keepZoom = index != 0; break;
    case Action::InvertScaleKeys: prefs_.scope.keys.invertScale = index != 0; break;
    case Action::ChannelMenuCycle: prefs_.scope.keys.channelMenuCycle = index != 0; break;
    case Action::AutoOffset: prefs_.scope.keys.keepOffset = index != 0; break;
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    case Action::UsbBridge: prefs_.usbBridge = index != 0; break;
#endif

    case Action::ScaleSteps: prefs_.scope.keys.allScaleSteps = index != 0; break;
    case Action::GeneratorReference: prefs_.generatorReference = index != 0; break;
    case Action::SwapChannels: prefs_.swapChannels = index; break;
    case Action::AdjustmentPopups:
        prefs_.scopeAdjustmentPopups = index & AdjustmentScope;
        prefs_.meterAdjustmentPopups = index & AdjustmentMeter;
        break;
    case Action::PanDirection: prefs_.panReverse = index; break;
    case Action::MenuLeftKey: prefs_.menuLeftStep = index != 0; break;
    case Action::MenuContrast: prefs_.menuContrast = MenuContrast(index); break;
    case Action::HoldTime: prefs_.holdTime = index; break;
    case Action::BatteryDisplay: prefs_.batteryDisplay = index; break;
    case Action::BatteryColor: prefs_.batteryColor = index ? uint8_t(index - 1) : ColorValue::Inherit; break;
    case Action::RunProfile: prefs_.scope.runMode = RunModeMenu::mode(index); break;
    case Action::BufferSize: prefs_.scope.recordPoints = scope::RecordBudget::Steps[index]; break;
    case Action::BacklightTimeout: prefs_.idle.backlightSeconds = Backlight[index]; break;
    case Action::BacklightIdleLevel: prefs_.idle.dimPercent = IdleSettings::DimLevels[index]; break;
    case Action::PowerOffTimeout: prefs_.idle.powerOffMinutes = IdleSettings::OffChoices[index]; break;
    case Action::MeasurementWake: prefs_.idle.wake = IdleSettings::Wake(index); break;
    case Action::GeneratorStartup: prefs_.generatorStartup = index; break;
    case Action::UsbController: prefs_.usbController = index; break;
    case Action::Interleave: prefs_.scope.interleave = index; break;
    case Action::AutoKey: prefs_.scope.keys.automatic = ScopeKeys::Auto(index); break;
    default:
        if (!tooltipRow(action(row))) return false;
        prefs_.tooltipsHidden = Tooltips::set(prefs_.tooltipsHidden, tooltipOf(action(row)), index != 0);
        break;
    }
    return true;
}
void SettingsProperties::adjust(unsigned row, int direction) {
    if (CalibrationRows::handles(action(row))) { calibration_.adjust(action(row), direction); return; }
    const auto field = action(row);
    if (field == Action::BatteryGain || field == Action::BatteryOffset) {
        using Gauge = power::BatteryGauge;
        const bool offset = field == Action::BatteryOffset;
        const int32_t limit = offset ? Gauge::TrimOffsetMv : Gauge::TrimGainPermille;
        const int32_t step = offset ? BatteryOffsetStepMv : 1;
        setNumber(row, std::clamp(number(row) + direction * step, -limit, limit));
        return;
    }
    if (action(row) != Action::Brightness || !direction) return;
    uint32_t value = prefs_.brightness;
    if (direction < 0 && value >= 15) value -= 5;
    if (direction > 0 && value <= 95) value += 5;
    prefs_.brightness = value;
}
// Battery gain: 0.1 % a step, 1 % on Up/Down; offset: 5 mV a step, 50 mV on Up/Down.
int SettingsProperties::coarseStep(unsigned row) const {
    return action(row) == Action::BatteryGain || action(row) == Action::BatteryOffset ? 10 : 1;
}
int32_t SettingsProperties::number(unsigned row) const {
    if (CalibrationRows::handles(action(row))) return calibration_.number(action(row));
    switch (action(row)) {
    case Action::Brightness: return int32_t(prefs_.brightness);
    case Action::BatteryGain: return prefs_.batteryGainPermille;
    case Action::BatteryOffset: return prefs_.batteryOffsetMv;
    default: return 0;
    }
}
void SettingsProperties::setNumber(unsigned row, int32_t value) {
    if (CalibrationRows::handles(action(row))) { calibration_.setNumber(action(row), value); return; }
    using Gauge = power::BatteryGauge;
    switch (action(row)) {
    case Action::Brightness:
        prefs_.brightness = uint32_t(value);
        break;
    case Action::BatteryGain:
        if (Gauge::trimValid(value, 0)) prefs_.batteryGainPermille = int8_t(value);
        break;
    case Action::BatteryOffset:
        if (Gauge::trimValid(0, value)) prefs_.batteryOffsetMv = int16_t(value);
        break;
    default: break;
    }
}
bool SettingsProperties::range(unsigned row, int32_t &minimum, int32_t &maximum) const {
    if (action(row) != Action::Brightness) return false; // Calibration values need their signed text.
    minimum = 10; maximum = 100;
    return true;
}
// Battery color (GitHub #502): each named colour's swatch; Default has none (it differs per screen).
bool SettingsProperties::optionSwatch(unsigned row, unsigned index, uint32_t &rgb) const {
    return action(row) == Action::BatteryColor && index < ColorRows::CustomOption &&
           ColorRows::optionSwatch(index, ColorValue::named(prefs_.batteryColor), ColorRows::Unknown, rgb);
}
bool SettingsProperties::valueSwatch(unsigned row, uint32_t &rgb) const {
    return action(row) == Action::BatteryColor && ColorRows::valueSwatch(ColorValue::named(prefs_.batteryColor), ColorRows::Unknown, rgb);
}
} // namespace openosc::ui
