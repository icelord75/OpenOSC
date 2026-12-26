#include "openosc/settings/preferences_json.hpp"
#include "openosc/settings/arrangement_json.hpp"
#include "openosc/settings/json_input.hpp"
#include "openosc/settings/json_workspace.hpp"
#include "openosc/settings/instrument_json.hpp"
#include "openosc/acquisition/timebases.hpp"
#include "openosc/generator/awg_filename.hpp"
#include <ArduinoJson.h>
#include <cstring>
#include <cstdio>

namespace openosc {
namespace {
constexpr size_t DocumentBytes = JSON_OBJECT_SIZE(PreferencesJson::DocumentSlots) + PreferencesJson::StringBytes;
// Older firmware rejects the whole file if the main timeout exceeds 120 seconds.
constexpr uint32_t LegacyBacklightMax = 120;
constexpr const char *ExactBacklight = "backlight_timeout_exact_s";
constexpr const char *generatorShapes[] = {"sine",      "square",        "triangle",
                                           "half_sine", "positive_sine", "sawtooth", "arbitrary"};
static_assert(sizeof generatorShapes / sizeof *generatorShapes == generator::ShapeCount);
constexpr const char *generatorLevels[] = {"dedicated","low","high","custom"};
// A Dedicated square's drive (generator::SquareDrive); absent in older files: factory.
constexpr const char *generatorDrives[] = {"factory","pwm"};
// Startup output (GeneratorStartup); absent in older files: off.
constexpr const char *generatorStartups[] = {"off","restore"};
constexpr const char *batteryDisplays[] = {"icon","volts","percent"};
// usb.controller (Preferences::usbController, the index); absent in older files: enabled. "auto"
// (GitHub #170) is unknown to firmware before it, which then refuses the whole file.
constexpr const char *usbControllers[] = {"disabled","enabled","auto"};
static_assert(sizeof usbControllers / sizeof *usbControllers == Preferences::UsbControllerCount);
// companion.wifi_mode (Preferences::companionWifiMode()): the protocol::Mode index {Off, Station,
// AccessPoint}; absent in older files: off.
constexpr const char *companionWifiModes[] = {"off","station","access_point"};
template<class T> bool number(JsonObjectConst object, const char *key, T &value) {
    if (!object.containsKey(key))
        return true;
    if (!object[key].is<T>())
        return false;
    value = object[key].as<T>();
    return true;
}
// The original settings index 16 denotes 200 kHz. Inserting 129 kHz just below it
// exchanges these two indices in both directions. The remaining indices match.
static_assert(generator::Program::Hertz[16] == 129000 && generator::Program::Hertz[17] == 200000);
constexpr uint8_t sweepIndex(unsigned i) {
    return uint8_t(i == 16 ? 17 : i == 17 ? 16 : i);
}
// One string instead of seven JSON slots leaves room for a maximum-length
// AWG filename in a fully populated settings file on the MCU.
bool readProgram(const char *text, generator::Program &program) {
    if (!text) return false;
    unsigned fields[7]{};
    for (unsigned i = 0; i < 7; ++i) {
        if (*text < '0' || *text > '9') return false;
        do {
            fields[i] = fields[i] * 10 + unsigned(*text++ - '0');
            if (fields[i] > (i == 4 ? 6000U : 255U)) return false;
        } while (*text >= '0' && *text <= '9');
        if (*text++ != (i == 6 ? '\0' : ',')) return false;
    }
    program = {generator::Program::Mode(fields[0]), generator::Program::Direction(fields[1]), sweepIndex(fields[2]),
               sweepIndex(fields[3]), uint16_t(fields[4]), uint8_t(fields[5]), uint8_t(fields[6])};
    return program.valid();
}
bool section(JsonObjectConst root, const char *key) {
    return !root.containsKey(key) || root[key].is<JsonObjectConst>();
}
} // namespace
bool PreferencesJson::parse(const char *input, size_t bytes, Preferences &output, generator::AwgFilename *file) {
    if (bytes > MaxBytes || !JsonInput::completeObject(input, bytes, 6))
        return false;
    JsonWorkspace::Document<DocumentBytes> lease; // Off the stack (JsonWorkspace).
    if (!lease || deserializeJson(*lease, input, bytes, DeserializationOption::NestingLimit(6)))
        return false;
    JsonObjectConst root = lease->as<JsonObjectConst>();
    if (!root["schema"].is<unsigned>() || root["schema"].as<unsigned>() != 1 || !section(root, "display") ||
        !section(root, "scope") || !section(root, "multimeter") || !section(root, "generator") || !section(root, "usb") ||
        !section(root, "power"))
        return false;
    Preferences candidate;
    if (!number(root["display"], "brightness", candidate.brightness) ||
        !number(root["display"],"backlight_timeout_s",candidate.idle.backlightSeconds) ||
        !number(root["display"],"backlight_idle_percent",candidate.idle.dimPercent) ||
        !number(root,"power_off_minutes",candidate.idle.powerOffMinutes))
        return false;
    const auto indicators = root["display"].as<JsonObjectConst>();
    // A changed base value takes precedence. Ignore an invalid or unsupported extension.
    if (candidate.idle.backlightSeconds == LegacyBacklightMax) {
        const uint32_t exact = indicators[ExactBacklight] | uint32_t(0);
        if (exact > LegacyBacklightMax && IdleSettings::offered(exact, IdleSettings::BacklightChoices))
            candidate.idle.backlightSeconds = exact;
    }
    if (indicators.containsKey("show_fps")) {
        if (!indicators["show_fps"].is<bool>()) return false;
        candidate.showFps = indicators["show_fps"].as<bool>();
    }
    if (indicators.containsKey("show_sample_rate")) {
        if (!indicators["show_sample_rate"].is<bool>()) return false;
        if (indicators["show_sample_rate"].as<bool>()) candidate.showFps = 2;
    }
    if (indicators.containsKey("clock_indicator")) { // Absent in older files: off.
        if (!indicators["clock_indicator"].is<bool>()) return false;
        candidate.clockIndicator = indicators["clock_indicator"].as<bool>();
    }
    if (indicators.containsKey("swap_channels")) { // Absent in older files: as wired.
        if (!indicators["swap_channels"].is<bool>()) return false;
        candidate.swapChannels = indicators["swap_channels"].as<bool>();
    }
    if (indicators.containsKey("scope_adjustment_popups")) { // GitHub #395; absent in older files: off.
        if (!indicators["scope_adjustment_popups"].is<bool>()) return false;
        candidate.scopeAdjustmentPopups = indicators["scope_adjustment_popups"].as<bool>();
    }
    // GitHub #418: absent in files from before the DMM had its own choice, where the Scope's covered both.
    candidate.meterAdjustmentPopups = candidate.scopeAdjustmentPopups;
    if (indicators.containsKey("dmm_adjustment_popups")) {
        if (!indicators["dmm_adjustment_popups"].is<bool>()) return false;
        candidate.meterAdjustmentPopups = indicators["dmm_adjustment_popups"].as<bool>();
    }
    if (indicators.containsKey("tooltips_off")) { // GitHub #108; absent in older files: every kind shown.
        if (!indicators["tooltips_off"].is<unsigned>() || !Tooltips::valid(indicators["tooltips_off"].as<unsigned>())) return false;
        candidate.tooltipsHidden = uint8_t(indicators["tooltips_off"].as<unsigned>());
    }
    if (indicators.containsKey("pan_moves_waveform")) {
        if (!indicators["pan_moves_waveform"].is<bool>()) return false;
        candidate.panReverse = indicators["pan_moves_waveform"].as<bool>();
    }
    if (indicators.containsKey("menu_left_step")) {
        if (!indicators["menu_left_step"].is<bool>()) return false;
        candidate.menuLeftStep = indicators["menu_left_step"].as<bool>();
    }
    if (indicators.containsKey("menu_contrast")) { // GitHub #44; absent in older files: the theme's colours.
        const char *name = indicators["menu_contrast"].is<const char *>() ? indicators["menu_contrast"].as<const char *>() : "";
        unsigned index = 0;
        while (index < MenuContrastCount && std::strcmp(name, MenuContrastKeys[index])) ++index;
        if (index == MenuContrastCount) return false;
        candidate.menuContrast = MenuContrast(index);
    }
    // display.language: absent in older files, not a text, or a language this firmware does not have:
    // English. Never a reason to refuse the file (the other settings stay). The whole JSON string is the
    // code: one with an embedded NUL ("es\u0000x") is not "es".
    if (indicators.containsKey("language")) {
        const JsonString code = indicators["language"].as<JsonString>();
        const bool whole = code && !std::memchr(code.c_str(), '\0', code.size());
        candidate.language = whole ? i18n::find(code.c_str()) : i18n::English;
    }
    // power.wake (GitHub #169): absent in older files, or a value this firmware does not know: off.
    if (root["power"].as<JsonObjectConst>().containsKey("wake")) {
        const auto value = root["power"]["wake"];
        const char *name = value.is<const char *>() ? value.as<const char *>() : "";
        unsigned index = 0;
        while (index < IdleSettings::WakeCount && std::strcmp(name, IdleSettings::WakeKeys[index])) ++index;
        candidate.idle.wake = index < IdleSettings::WakeCount ? IdleSettings::Wake(index) : IdleSettings::Wake::Off;
    }
    // utc_offset_minutes (Settings > Wireless Module > Time zone): absent in older files, not a whole number
    // or not one of the time zones' offsets (a hand-edited file): UTC. Never a reason to refuse the file.
    if (root["utc_offset_minutes"].is<long>())
        candidate.utcOffsetQuarters = companion::TimeZone::fromMinutes(root["utc_offset_minutes"].as<long>());
    if (root.containsKey("hold_ms")) {
        if (!root["hold_ms"].is<unsigned>()) return false;
        const unsigned ms = root["hold_ms"].as<unsigned>();
        unsigned index = 0;
        while (index < 3 && Preferences::HoldTimes[index] != ms) ++index;
        if (index == 3) return false;
        candidate.holdTime = index;
    }
    if (indicators.containsKey("battery")) {
        const char *name = indicators["battery"].is<const char *>() ? indicators["battery"].as<const char *>() : "";
        unsigned index = 0;
        while (index < 3 && std::strcmp(name, batteryDisplays[index])) ++index;
        if (index == 3) return false;
        candidate.batteryDisplay = index;
    }
    // display.battery_color (GitHub #502): a ColorCatalog key; absent, "default" or an unknown name:
    // the screen's own colour, as the DMM voltage warning's colour reads.
    if (const char *name = indicators["battery_color"].as<const char *>()) {
        const uint8_t named = ColorCatalog::byKey(name);
        candidate.batteryColor = named < ColorCatalog::Swatches ? named : ColorValue::Inherit;
    }
    { // power: the battery display trim (GitHub #107); absent in older files: none.
        int gain = 0, offset = 0;
        const auto power = root["power"].as<JsonObjectConst>();
        if (!number(power, "battery_gain_permille", gain) || !number(power, "battery_offset_mv", offset) ||
            !power::BatteryGauge::trimValid(gain, offset)) return false;
        candidate.batteryGainPermille = int8_t(gain); candidate.batteryOffsetMv = int16_t(offset);
    }
    const auto usb = root["usb"].as<JsonObjectConst>();
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (usb.containsKey("bridge") && !usb["bridge"].is<bool>()) return false;
    candidate.usbBridge = usb["bridge"] | false;
#endif
    if (usb.containsKey("controller")) {
        const char *name = usb["controller"].is<const char *>() ? usb["controller"].as<const char *>() : "";
        unsigned index = 0;
        while (index < Preferences::UsbControllerCount && std::strcmp(name, usbControllers[index])) ++index;
        if (index == Preferences::UsbControllerCount) return false;
        candidate.usbController = index;
    }
    if (usb.containsKey("legacy_identity")) { // GitHub #551: older files keep the profile identity.
        if (!usb["legacy_identity"].is<bool>()) return false;
        candidate.legacyIdentity = usb["legacy_identity"].as<bool>();
    }
    // companion: Wireless Module retention (power, Wi-Fi mode, whether one is fitted). Absent in older
    // files, or a value this firmware does not know: power off, mode off, none fitted. Never a reason to
    // refuse the file.
    if (root.containsKey("companion")) {
        const auto companion = root["companion"].as<JsonObjectConst>();
        if (companion["power"].is<bool>()) candidate.setCompanionPower(companion["power"].as<bool>());
        if (companion["installed"].is<bool>()) candidate.setCompanionInstalled(companion["installed"].as<bool>());
        if (companion["wifi_mode"].is<const char *>()) {
            const char *name = companion["wifi_mode"].as<const char *>();
            unsigned index = 0;
            while (index < 3 && std::strcmp(name, companionWifiModes[index])) ++index;
            if (index < 3) candidate.setCompanionWifiMode(uint8_t(index)); // Unknown: off.
        }
    }
    const auto timing = root["scope"].as<JsonObjectConst>();
    if (timing.containsKey("timebase_ns")) {
        if (timing.containsKey("timebase_us") || !number(timing,"timebase_ns",candidate.timebaseNs)) return false;
    } else if (timing.containsKey("timebase_us")) {
        uint32_t microseconds=0;
        if (!number(timing,"timebase_us",microseconds)) return false;
        candidate.timebaseNs=uint64_t(microseconds)*1000;
    }
    if (candidate.timebaseNs >= 10 && candidate.timebaseNs <= 20000000000ULL)
        candidate.timebaseNs = scope::Timebases::nearest(double(candidate.timebaseNs));
    if (root.containsKey("mode")) {
        if (!root["mode"].is<const char *>())
            return false;
        const char *mode = root["mode"];
        unsigned index = 0;
        while (index < InstrumentModeCount && std::strcmp(mode, InstrumentModeKeys[index]))
            ++index;
        if (index == InstrumentModeCount)
            return false;
        candidate.mode = index;
    }
    auto display = root["display"].as<JsonObjectConst>();
    if (display.containsKey("theme")) {
        if (!display["theme"].is<const char *>())
            return false;
        const char *theme = display["theme"];
        if (!std::strcmp(theme, "custom"))
            candidate.theme = Preferences::ThemeMode::Custom;
        else if (!std::strcmp(theme, "builtin"))
            candidate.theme = display["remember_plot"] == true ? Preferences::ThemeMode::Builtin
                                                               : Preferences::ThemeMode::BuiltinDefaults;
        else
            return false;
    }
    auto scope = root["scope"].as<JsonObjectConst>();
    if (scope.containsKey("millivolts_per_division")) {
        auto channels = scope["millivolts_per_division"].as<JsonArrayConst>();
        if (channels.size() != 2 || !channels[0].is<uint32_t>() || !channels[1].is<uint32_t>())
            return false;
        candidate.millivolts[0] = channels[0];
        candidate.millivolts[1] = channels[1];
    }
    auto meter = root["multimeter"].as<JsonObjectConst>();
    if (!InstrumentJson::readFunction(meter, "function", "function_exact", candidate.meterFunction)) return false;
    const auto generator = root["generator"].as<JsonObjectConst>();
    if (!number(generator, "frequency_millihz", candidate.generatorMillihertz) ||
        !number(generator, "duty_permille", candidate.generatorDutyPermille) ||
        !number(generator, "amplitude_mv", candidate.generatorAmplitudeMillivolts) ||
        !number(generator,"minimum_code",candidate.generatorMinimumCode) ||
        !number(generator,"maximum_code",candidate.generatorMaximumCode) ||
        !number(generator, "arbitrary_rate_sps", candidate.generatorArbitraryRate)) // AWG (both boards); absent: the default.
        return false;
    // A damaged display calibration must not discard the saved output codes or other preferences.
    if (!number(generator, "full_scale_mv", candidate.generatorFullScaleMillivolts) ||
        !generator::DacScale::valid(candidate.generatorFullScaleMillivolts))
        candidate.generatorFullScaleMillivolts = generator::DacScale::Default;
    if (generator.containsKey("level")) {
        if (!generator["level"].is<const char *>()) return false;
        unsigned index=0;
        while (index<4 && std::strcmp(generator["level"],generatorLevels[index])) ++index;
        if (index==4) return false;
        candidate.generatorLevel=index;
    }
    if (generator.containsKey("square_drive")) {
        if (!generator["square_drive"].is<const char *>()) return false;
        unsigned index=0;
        while (index<2 && std::strcmp(generator["square_drive"],generatorDrives[index])) ++index;
        if (index==2) return false;
        candidate.generatorSquareDrive=index;
    }
    if (generator.containsKey("startup_output")) {
        if (!generator["startup_output"].is<const char *>()) return false;
        unsigned index=0;
        while (index<2 && std::strcmp(generator["startup_output"],generatorStartups[index])) ++index;
        if (index==2) return false;
        candidate.generatorStartup=index;
    }
    arrangement(generator, "arrangement", candidate.generatorArrangement); // Missing or damaged: the default.
    if (generator.containsKey("last_output")) {
        if (!generator["last_output"].is<bool>()) return false;
        candidate.generatorLastOutput=generator["last_output"].as<bool>();
    }
    if (generator.containsKey("reference_output")) {
        if (!generator["reference_output"].is<bool>()) return false;
        candidate.generatorReference = generator["reference_output"].as<bool>();
    }
    if (generator.containsKey("shape")) {
        if (!generator["shape"].is<const char *>())
            return false;
        unsigned index = 0;
        while (index < generator::ShapeCount && std::strcmp(generator["shape"], generatorShapes[index]))
            ++index;
        if (index == generator::ShapeCount)
            return false;
        candidate.generatorShape = index;
    }
    constexpr unsigned shapes = sizeof generator::ShapeNames / sizeof *generator::ShapeNames, levels = unsigned(generator::Level::Custom) + 1;
    if (candidate.generatorShape < shapes && candidate.generatorLevel < levels) { // A limit lowered since the save: clamped, the rest kept.
        const uint64_t limit = generator::Capabilities::maximumMillihertz(generator::Shape(candidate.generatorShape), generator::Level(candidate.generatorLevel));
        if (limit && candidate.generatorMillihertz > limit) candidate.generatorMillihertz = limit;
    }
    if (generator.containsKey("program")) {
        const JsonString text = generator["program"].as<JsonString>();
        if (!generator::Capabilities::Levels || !text || text.size() != std::strlen(text.c_str()) ||
            !readProgram(text.c_str(), candidate.generatorProgram) || !candidate.validProgram()) {
            // Never substitute a continuous output for a damaged or unsupported program at startup.
            candidate.generatorProgram = {};
            candidate.generatorLastOutput = 0;
        }
    }
    if (!InstrumentJson::parse(scope, meter, candidate) || !candidate.valid())
        return false;
    // A bad optional filename must not invalidate unrelated settings or select a backup waveform.
    if (file) {
        const JsonString name = generator["awg_file"].as<JsonString>();
        file->set(name && name.size() == std::strlen(name.c_str()) ? name.c_str() : nullptr);
    }
    output = candidate;
    return true;
}
size_t PreferencesJson::encode(const Preferences &values, char *output, size_t capacity, bool pretty, const char *file, Form form) {
    if (!values.valid())
        return 0;
    JsonWorkspace::Document<DocumentBytes> lease; // Off the stack (JsonWorkspace).
    if (!lease) return 0;
    auto &document = *lease;
    document["schema"] = 1;
    document["mode"] = InstrumentModeKeys[values.mode];
    document["display"]["brightness"] = values.brightness;
    const uint32_t timeout = values.idle.backlightSeconds;
    const bool extended = form != Form::Paths && timeout > LegacyBacklightMax;
    document["display"]["backlight_timeout_s"] = extended ? LegacyBacklightMax : timeout;
    if (extended) document["display"][ExactBacklight] = timeout;
    document["display"]["backlight_idle_percent"]=values.idle.dimPercent;
    document["power_off_minutes"]=values.idle.powerOffMinutes;
    document["display"]["theme"] = values.useBuiltinTheme() ? "builtin" : "custom";
    if (values.theme == Preferences::ThemeMode::Builtin) document["display"]["remember_plot"] = true;
    document["display"]["show_fps"] = values.showFps == 1;
    document["display"]["show_sample_rate"] = values.showFps == 2;
    document["display"]["pan_moves_waveform"] = values.panReverse == 1;
    if (values.menuLeftStep) document["display"]["menu_left_step"] = true;
    if (values.menuContrast != MenuContrast::Theme) document["display"]["menu_contrast"] = MenuContrastKeys[unsigned(values.menuContrast)];
    if (values.language != i18n::English) document["display"]["language"] = i18n::code(values.language); // English: as older files.
    document["display"]["tooltips_off"] = unsigned(values.tooltipsHidden); // A bit per kind hidden (Tooltips).
    document["display"]["clock_indicator"] = values.clockIndicator == 1;
    document["display"]["swap_channels"] = values.swapChannels == 1;
    if (values.scopeAdjustmentPopups) document["display"]["scope_adjustment_popups"] = true; // Off: as older files.
    // Both off: as older files. Written beside the Scope's key (which older files read as both screens).
    if (values.scopeAdjustmentPopups || values.meterAdjustmentPopups)
        document["display"]["dmm_adjustment_popups"] = values.meterAdjustmentPopups;
    if (values.utcOffsetQuarters) document["utc_offset_minutes"] = companion::TimeZone::minutes(values.utcOffsetQuarters); // UTC: as older files.
    document["hold_ms"] = values.holdMs();
    document["display"]["battery"] = batteryDisplays[values.batteryDisplay];
    if (values.batteryColor < ColorCatalog::Swatches) document["display"]["battery_color"] = ColorCatalog::swatch(values.batteryColor).key;
    document["power"]["battery_gain_permille"] = int(values.batteryGainPermille);
    document["power"]["battery_offset_mv"] = int(values.batteryOffsetMv);
    if (values.idle.wake != IdleSettings::Wake::Off) document["power"]["wake"] = IdleSettings::WakeKeys[unsigned(values.idle.wake)];
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    if (values.usbBridge) document["usb"]["bridge"] = true;
#endif
    document["usb"]["controller"] = usbControllers[values.usbController];
    if (!values.legacyIdentity) document["usb"]["legacy_identity"] = false;
    // companion: Wireless Module retention. Written only when it differs from the defaults (power off,
    // mode off, none fitted), so default settings and older files stay unchanged.
    if (values.companionState) {
        auto companion = document.createNestedObject("companion");
        if (values.companionPower()) companion["power"] = true;
        if (values.companionWifiMode()) companion["wifi_mode"] = companionWifiModes[values.companionWifiMode()];
        if (values.companionInstalled()) companion["installed"] = true;
    }
    document["scope"]["timebase_ns"] = values.timebaseNs;
    auto channels = document["scope"].createNestedArray("millivolts_per_division");
    channels.add(values.millivolts[0]);
    channels.add(values.millivolts[1]);
    InstrumentJson::writeFunction(document.createNestedObject("multimeter"), "function", "function_exact", values.meterFunction);
    InstrumentJson::encode(document["scope"], document["multimeter"], values, form != Form::File);
    const auto &program = values.generatorProgram;
    if (generator::Capabilities::Levels && !program.same({})) {
        char text[32];
        std::snprintf(text, sizeof text, "%u,%u,%u,%u,%u,%u,%u", unsigned(program.mode), unsigned(program.direction),
                      unsigned(sweepIndex(program.low)), unsigned(sweepIndex(program.high)), unsigned(program.tenths), unsigned(program.cycles), unsigned(program.idle));
        document["generator"]["program"] = text;
    }
    document["generator"]["shape"] = generatorShapes[values.generatorShape];
    document["generator"]["frequency_millihz"] = values.generatorMillihertz;
    document["generator"]["duty_permille"] = values.generatorDutyPermille;
    document["generator"]["amplitude_mv"] = values.generatorAmplitudeMillivolts;
    if (values.generatorFullScaleMillivolts != generator::DacScale::Default)
        document["generator"]["full_scale_mv"] = values.generatorFullScaleMillivolts;
    document["generator"]["level"] = generatorLevels[values.generatorLevel];
    document["generator"]["square_drive"] = generatorDrives[values.generatorSquareDrive];
    document["generator"]["startup_output"] = generatorStartups[values.generatorStartup];
    document["generator"]["last_output"] = bool(values.generatorLastOutput);
    if (!values.generatorReference) document["generator"]["reference_output"] = false;
    arrangement(document["generator"].as<JsonObject>(), "arrangement", values.generatorArrangement);
    document["generator"]["minimum_code"] = values.generatorMinimumCode;
    document["generator"]["maximum_code"] = values.generatorMaximumCode;
    document["generator"]["arbitrary_rate_sps"] = values.generatorArbitraryRate;
    if (file && *file) document["generator"]["awg_file"] = file;
    if (document.overflowed()) return 0;
    if (pretty && measureJsonPretty(document) >= capacity) pretty = false; // Every field, compact.
    if ((pretty ? measureJsonPretty(document) : measureJson(document)) >= capacity)
        return 0;
    return pretty ? serializeJsonPretty(document, output, capacity)
                  : serializeJson(document, output, capacity);
}
size_t PreferencesJson::encodeFile(const Preferences &values, char *output, size_t capacity, const char *file) {
    if (capacity <= MaxBytes) return 0;
    if (const size_t bytes = encode(values, output, PrettyBytes + 1, true, file)) return bytes; // As v0.23.21 saved it.
    if (const size_t bytes = encode(values, output, MaxBytes + 1, false, file)) return bytes;
    return encode(values, output, MaxBytes + 1, false, file, Form::Packed);
}
} // namespace openosc
