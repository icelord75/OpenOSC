#include "openosc/settings/setting_paths.hpp"
#include "openosc/settings/json_workspace.hpp"
#include "openosc/settings/preferences_json.hpp"
#include "openosc/acquisition/record_depths.hpp"
#include <ArduinoJson.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace openosc {
namespace {
enum class Kind : uint8_t { Bool, Number, Name };
enum : uint8_t { Capture = 1, RunModeRow = 2 };
} // namespace
struct SettingPaths::Setting {
    const char *path;
    Kind kind;
    uint8_t flags;
    const char *absent; // What the file means without the key (written only otherwise); nullptr: always written.
    const char *clears; // A sibling key set false when this one is set true (one of two keys of one choice).
    void (*copy)(Preferences &to, const Preferences &from);
    bool (*option)(Preferences &values, unsigned index); // The menu's choices in its order; nullptr: true/false, or a number in its range.
};
namespace {
using Setting = SettingPaths::Setting;
using Status = SettingPaths::Status;
template <class T> bool indexed(T &field, unsigned index, unsigned count) {
    if (index >= count) return false;
    field = T(index);
    return true;
}
template <class T, class V, size_t N> bool listed(T &field, unsigned index, const V (&values)[N]) {
    if (index >= N) return false;
    field = T(values[index]);
    return true;
}
using P = Preferences;
template <ScopeKeys::Function Key> constexpr Setting hold(const char *path, const char *absent = nullptr) {
    return {path, Kind::Name, 0, absent, nullptr,
            [](P &t, const P &f) { t.scope.keys.holds[Key] = f.scope.keys.holds[Key]; },
            [](P &v, unsigned i) {
                if (i >= ScopeKeys::shortcutCount()) return false;
                v.scope.keys.holds[Key] = ScopeKeys::shortcutAt(i);
                return true;
            }};
}
// The Settings pages' rows that take a value, in the menu's order: Language, Display (and its Scope
// shortcuts and Tooltips), Files & USB, Device > Performance and Power.
constexpr Setting Settings[] = {
    {"display.language", Kind::Name, 0, "\"en\"", nullptr, [](P &t, const P &f) { t.language = f.language; },
     [](P &v, unsigned i) { return indexed(v.language, i, i18n::languageCount()); }},
    {"display.brightness", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.brightness = f.brightness; }, nullptr},
    {"display.show_fps", Kind::Bool, 0, nullptr, "show_sample_rate", [](P &t, const P &f) { t.showFps = f.showFps; }, nullptr},
    {"display.show_sample_rate", Kind::Bool, 0, nullptr, "show_fps", [](P &t, const P &f) { t.showFps = f.showFps; }, nullptr},
    {"display.battery", Kind::Name, 0, nullptr, nullptr, [](P &t, const P &f) { t.batteryDisplay = f.batteryDisplay; },
     [](P &v, unsigned i) { return indexed(v.batteryDisplay, i, 3); }},
    // GitHub #502: "default" (the screen's own colour), then the named colours in ColorCatalog's order.
    {"display.battery_color", Kind::Name, 0, "\"default\"", nullptr, [](P &t, const P &f) { t.batteryColor = f.batteryColor; },
     [](P &v, unsigned i) {
         if (i > ColorCatalog::Swatches) return false;
         v.batteryColor = i ? uint8_t(i - 1) : ColorValue::Inherit;
         return true;
     }},
    {"display.clock_indicator", Kind::Bool, 0, nullptr, nullptr, [](P &t, const P &f) { t.clockIndicator = f.clockIndicator; }, nullptr},
    {"display.pan_moves_waveform", Kind::Bool, 0, nullptr, nullptr, [](P &t, const P &f) { t.panReverse = f.panReverse; }, nullptr},
    {"display.menu_left_step", Kind::Bool, 0, "false", nullptr, [](P &t, const P &f) { t.menuLeftStep = f.menuLeftStep; }, nullptr},
    {"display.swap_channels", Kind::Bool, 0, nullptr, nullptr, [](P &t, const P &f) { t.swapChannels = f.swapChannels; }, nullptr},
    {"display.scope_adjustment_popups", Kind::Bool, 0, "false", nullptr,
     [](P &t, const P &f) { t.scopeAdjustmentPopups = f.scopeAdjustmentPopups; }, nullptr},
    {"display.dmm_adjustment_popups", Kind::Bool, 0, "false", nullptr, // Written whenever either screen's is on.
     [](P &t, const P &f) { t.meterAdjustmentPopups = f.meterAdjustmentPopups; }, nullptr},
    {"scope.keys.auto", Kind::Name, 0, nullptr, nullptr, [](P &t, const P &f) { t.scope.keys.automatic = f.scope.keys.automatic; },
     [](P &v, unsigned i) { return indexed(v.scope.keys.automatic, i, unsigned(ScopeKeys::Auto::Count)); }},
    {"scope.keys.keep_offset", Kind::Bool, 0, "false", nullptr,
     [](P &t, const P &f) { t.scope.keys.keepOffset = f.scope.keys.keepOffset; }, nullptr},
    hold<ScopeKeys::F1>("scope.keys.f1_hold", "\"probe\""), hold<ScopeKeys::F2>("scope.keys.f2_hold"),
    hold<ScopeKeys::F3>("scope.keys.f3_hold", "\"trigger_midpoint\""), hold<ScopeKeys::F4>("scope.keys.f4_hold"),
    {"scope.keys.keep_zoom", Kind::Bool, 0, "false", nullptr, [](P &t, const P &f) { t.scope.keys.keepZoom = f.scope.keys.keepZoom; }, nullptr},
    {"scope.keys.invert_scale", Kind::Bool, 0, "false", nullptr,
     [](P &t, const P &f) { t.scope.keys.invertScale = f.scope.keys.invertScale; }, nullptr},
    {"display.tooltips_off", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.tooltipsHidden = f.tooltipsHidden; }, nullptr},
    {"display.menu_contrast", Kind::Name, 0, "\"theme\"", nullptr, [](P &t, const P &f) { t.menuContrast = f.menuContrast; },
     [](P &v, unsigned i) { return indexed(v.menuContrast, i, MenuContrastCount); }},
    {"multimeter.large_reading", Kind::Bool, 0, nullptr, nullptr, [](P &t, const P &f) { t.meter.largeReading = f.meter.largeReading; }, nullptr},
    {"multimeter.remember_function", Kind::Bool, 0, "false", nullptr,
     [](P &t, const P &f) { t.meterRememberFunction = f.meterRememberFunction; }, nullptr},
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    {"usb.bridge", Kind::Bool, 0, "false", nullptr, [](P &t, const P &f) { t.usbBridge = f.usbBridge; }, nullptr},
#endif
    {"usb.controller", Kind::Name, 0, nullptr, nullptr, [](P &t, const P &f) { t.usbController = f.usbController; },
     [](P &v, unsigned i) { return indexed(v.usbController, i, Preferences::UsbControllerCount); }},
    {"scope.run_mode", Kind::Number, Capture | RunModeRow, nullptr, nullptr, [](P &t, const P &f) { t.scope.runMode = f.scope.runMode; },
     [](P &v, unsigned i) { return indexed(v.scope.runMode, i, RunModeCount); }},
    // Only where the board has the choice (InstrumentJson writes the key there alone).
    {"scope.interleave_mode", Kind::Number, Capture, nullptr, nullptr, [](P &t, const P &f) { t.scope.interleave = f.scope.interleave; },
     [](P &v, unsigned i) { return indexed(v.scope.interleave, i, 3); }},
    {"scope.record_points", Kind::Number, Capture, nullptr, nullptr, [](P &t, const P &f) { t.scope.recordPoints = f.scope.recordPoints; },
     [](P &v, unsigned i) { return listed(v.scope.recordPoints, i, scope::RecordBudget::Steps); }},
    {"display.backlight_timeout_s", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.idle.backlightSeconds = f.idle.backlightSeconds; },
     [](P &v, unsigned i) { return listed(v.idle.backlightSeconds, i, IdleSettings::BacklightChoices); }},
    {"display.backlight_idle_percent", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.idle.dimPercent = f.idle.dimPercent; },
     [](P &v, unsigned i) { return listed(v.idle.dimPercent, i, IdleSettings::DimLevels); }},
    // The offered choices: an older file's 1/10/120 minutes is read, never chosen.
    {"power_off_minutes", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.idle.powerOffMinutes = f.idle.powerOffMinutes; },
     [](P &v, unsigned i) { return listed(v.idle.powerOffMinutes, i, IdleSettings::OffChoices); }},
    {"power.wake", Kind::Name, 0, "\"off\"", nullptr, [](P &t, const P &f) { t.idle.wake = f.idle.wake; },
     [](P &v, unsigned i) { return indexed(v.idle.wake, i, IdleSettings::WakeCount); }},
    {"hold_ms", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.holdTime = f.holdTime; },
     [](P &v, unsigned i) { return indexed(v.holdTime, i, 3); }},
    {"generator.startup_output", Kind::Name, 0, nullptr, nullptr, [](P &t, const P &f) { t.generatorStartup = f.generatorStartup; },
     [](P &v, unsigned i) { return indexed(v.generatorStartup, i, 2); }},
    {"generator.reference_output", Kind::Bool, 0, "true", nullptr, [](P &t, const P &f) { t.generatorReference = f.generatorReference; }, nullptr},
    {"power.battery_gain_permille", Kind::Number, 0, nullptr, nullptr,
     [](P &t, const P &f) { t.batteryGainPermille = f.batteryGainPermille; }, nullptr},
    {"power.battery_offset_mv", Kind::Number, 0, nullptr, nullptr, [](P &t, const P &f) { t.batteryOffsetMv = f.batteryOffsetMv; }, nullptr},
    {"scope.keys.channel_menu_cycle", Kind::Bool, 0, "false", nullptr,
     [](P &t, const P &f) { t.scope.keys.channelMenuCycle = f.scope.keys.channelMenuCycle; }, nullptr},
    {"usb.legacy_identity", Kind::Bool, 0, "true", nullptr, [](P &t, const P &f) { t.legacyIdentity = f.legacyIdentity; }, nullptr},
    {"scope.keys.all_scale_steps", Kind::Bool, 0, "false", nullptr,
     [](P &t, const P &f) { t.scope.keys.allScaleSteps = f.scope.keys.allScaleSteps; }, nullptr},
};
constexpr size_t PathBytes = 48, ValueBytes = 32;
constexpr size_t FileBytes = PreferencesJson::MaxBytes + 1;
static_assert(FileBytes <= JsonWorkspace::TextCapacity);
using Tree = JsonWorkspace::Document<JSON_OBJECT_SIZE(PreferencesJson::DocumentSlots) + PreferencesJson::StringBytes>; // As PreferencesJson's.

// A written value: its kind's JSON (typed for the tree) and its text as the file has it.
struct Value {
    bool flag = false;
    long number = 0;
    unsigned long natural = 0;
    bool negative = false;
    char name[24]{};
    char text[ValueBytes]{};
    template <class Target> void assign(Kind kind, Target &&target) const { // Made when the file leaves the key out.
        if (kind == Kind::Bool) target = flag;
        else if (kind == Kind::Name) target = static_cast<const char *>(name); // Not copied: serialized while held.
        else if (negative) target = number;
        else target = natural;
    }
};
bool word(const char *text, const char *a, const char *b, const char *c) {
    return !strcasecmp(text, a) || !strcasecmp(text, b) || !strcmp(text, c);
}
// true/false/ON/OFF/1/0, a decimal integer (no fraction, exponent or unit), or a quoted name.
Status literal(Kind kind, const char *in, Value &value) {
    const bool quoted = *in == '"' || *in == '\'';
    if (kind == Kind::Name) {
        if (!quoted) return Status::Type;
        const char quote = *in++;
        size_t n = 0;
        while (*in && *in != quote) {
            const char ch = *in++;
            const bool plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
            if (!plain || n + 1 >= sizeof value.name) return Status::Illegal;
            value.name[n++] = ch;
        }
        if (*in != quote || in[1]) return Status::Type;
        if (!n) return Status::Illegal;
        std::snprintf(value.text, sizeof value.text, "\"%s\"", value.name);
        return Status::Ok;
    }
    if (quoted || !*in) return Status::Type;
    if (kind == Kind::Bool) {
        if (word(in, "true", "on", "1")) value.flag = true;
        else if (!word(in, "false", "off", "0")) return Status::Illegal;
        std::snprintf(value.text, sizeof value.text, "%s", value.flag ? "true" : "false");
        return Status::Ok;
    }
    value.negative = *in == '-';
    const char *digits = in + value.negative;
    const size_t n = std::strspn(digits, "0123456789");
    if (!n || digits[n]) return Status::Type;
    if (n > 10) return Status::Range;
    const unsigned long long magnitude = std::strtoull(digits, nullptr, 10);
    if (value.negative ? magnitude > 2147483648ULL : magnitude > 4294967295ULL) return Status::Range;
    if (value.negative) value.number = magnitude ? -long(magnitude - 1) - 1 : 0;
    else value.natural = (unsigned long)magnitude;
    if (value.negative && !magnitude) value.negative = false; // -0 is 0.
    if (value.negative) std::snprintf(value.text, sizeof value.text, "%ld", value.number);
    else std::snprintf(value.text, sizeof value.text, "%lu", value.natural);
    return Status::Ok;
}
// The object holding the setting's key (null: the file has none) and the key, in `copy`.
JsonObject parent(JsonDocument &tree, const char *path, char (&copy)[PathBytes], char *&key) {
#ifdef OPENOSC_GD32H737
    // Keep the public SCPI path stable across MCU-specific settings files.
    if (!std::strcmp(path, "scope.run_mode")) path = "scope.run_mode_gd32";
#endif
    std::snprintf(copy, sizeof copy, "%s", path);
    JsonObject object = tree.as<JsonObject>();
    key = copy;
    for (char *dot; (dot = std::strchr(key, '.')); key = dot + 1) {
        *dot = 0;
        object = object[key].as<JsonObject>();
    }
    return object;
}
Status valueIn(JsonDocument &tree, const Setting &s, char *out, size_t size) {
    char copy[PathBytes], *key;
    const JsonObject object = parent(tree, s.path, copy, key);
    if (object.isNull()) return Status::Unavailable;
    const JsonVariantConst value = JsonObjectConst(object)[static_cast<const char *>(key)];
    if (value.isNull()) {
        if (!s.absent) return Status::Unavailable; // A row this board does not show (its key not written).
        std::snprintf(out, size, "%s", s.absent);
        return Status::Ok;
    }
    if (measureJson(value) >= size) return Status::Range;
    serializeJson(value, out, size);
    return Status::Ok;
}
// Parse from const input so the tree owns its strings. The callback can reuse the text buffer
// for the edited file even when the original takes more than half the lease.
template <class Use> Status withTree(const Preferences &values, char *work, Use use) {
    const size_t bytes = PreferencesJson::encode(values, work, FileBytes, false, nullptr, PreferencesJson::Form::Paths);
    if (!bytes) return Status::Busy;
    Tree tree;
    if (!tree || deserializeJson(*tree, static_cast<const char *>(work), bytes)) return Status::Busy;
    return use(*tree);
}
Status valueOf(const Preferences &values, const Setting &s, char *work, char *out, size_t size) {
    return withTree(values, work, [&](JsonDocument &tree) { return valueIn(tree, s, out, size); });
}
bool under(const char *path, const char *prefix, size_t length) {
    return !length || (!std::strncmp(path, prefix, length) && path[length] == '.');
}
} // namespace

const SettingPaths::Setting *SettingPaths::find(const char *path) {
    for (const auto &s : Settings) if (!std::strcmp(s.path, path)) return &s;
    return nullptr;
}
const char *SettingPaths::path(const Setting &setting) { return setting.path; }
bool SettingPaths::capture(const Setting &setting) { return setting.flags & Capture; }
bool SettingPaths::runMode(const Setting &setting) { return setting.flags & RunModeRow; }
SettingPaths::Status SettingPaths::read(const Preferences &values, const Setting &setting, char *out, size_t size) {
    if (size) *out = 0;
    if (!JsonWorkspace::idle()) return Status::Busy;
    JsonWorkspace::Text text;
    if (!text) return Status::Busy;
    return valueOf(values, setting, text.data(), out, size);
}
bool SettingPaths::same(const Preferences &a, const Preferences &b, const Setting &setting) {
    char first[ValueBytes], second[ValueBytes];
    return read(a, setting, first, sizeof first) == Status::Ok && read(b, setting, second, sizeof second) == Status::Ok &&
           !std::strcmp(first, second);
}
SettingPaths::Status SettingPaths::choose(const Preferences &current, const Setting &s, const char *input, Preferences &chosen, bool &changes) {
    changes = false;
    Value value;
    if (const auto status = literal(s.kind, input, value); status != Status::Ok) return status;
    if (!JsonWorkspace::idle()) return Status::Busy; // Nothing else then refuses the parse below.
    JsonWorkspace::Text text;
    if (!text) return Status::Busy;
    char *const work = text.data();
    char before[ValueBytes];
    size_t bytes = 0;
    // The file in force with this one value (and its pair's other key false), as a host would write it.
    const auto edit = withTree(current, work, [&](JsonDocument &tree) {
        if (const auto status = valueIn(tree, s, before, sizeof before); status != Status::Ok) return status;
        char copy[PathBytes], *key;
        JsonObject object = parent(tree, s.path, copy, key);
        value.assign(s.kind, object[key]);
        if (s.clears && value.flag) object[s.clears] = false;
        bytes = measureJson(tree);
        if (tree.overflowed() || bytes >= FileBytes) return Status::Busy;
        serializeJson(tree, work, FileBytes);
        return Status::Ok;
    });
    if (edit != Status::Ok) return edit;
    changes = std::strcmp(before, value.text) != 0;
    const Status refused = s.kind == Kind::Number ? Status::Range : Status::Illegal;
    Preferences parsed;
    if (!PreferencesJson::parse(work, bytes, parsed)) return refused; // As at power-on.
    // Read back as it would be saved: a value the file reads as another one (an unknown language as
    // English, a shortcut this board lacks) is refused, never taken as that other one.
    char after[ValueBytes];
    if (valueOf(parsed, s, work, after, sizeof after) != Status::Ok || std::strcmp(after, value.text)) return refused;
    chosen = current;
    s.copy(chosen, parsed);
    if (!s.option) return Status::Ok;
    for (unsigned i = 0;; ++i) { // One of the menu's own choices.
        parsed = current;
        if (!s.option(parsed, i)) return refused;
        if (parsed.valid() && valueOf(parsed, s, work, after, sizeof after) == Status::Ok && !std::strcmp(after, value.text)) return Status::Ok;
    }
}
SettingPaths::Status SettingPaths::keys(const Preferences &values, const char *path, uint32_t start, char *out, size_t size,
                                        uint32_t &count, uint32_t &total) {
    count = total = 0;
    if (size) *out = 0;
    if (!JsonWorkspace::idle()) return Status::Busy;
    JsonWorkspace::Text text;
    if (!text) return Status::Busy;
    char *const work = text.data();
    size_t used = 0;
    bool full = false;
    const auto add = [&](const char *item) { // From `start`, while whole items fit.
        if (total++ < start || full) return;
        const size_t n = std::strlen(item), need = n + (used ? 1 : 0);
        if (used + need >= size) { full = true; return; }
        if (used) out[used++] = ',';
        std::memcpy(out + used, item, n + 1);
        used += n; ++count;
    };
    char item[ValueBytes];
    if (const Setting *s = find(path)) {
        if (const auto status = valueOf(values, *s, work, item, sizeof item); status != Status::Ok) return status;
        if (s->kind == Kind::Bool) { add("false"); add("true"); }
        else if (s->option) {
            Preferences probe;
            for (unsigned i = 0; probe = values, s->option(probe, i); ++i)
                if (probe.valid() && valueOf(probe, *s, work, item, sizeof item) == Status::Ok) add(item);
        }
        return Status::Ok;
    }
    const size_t length = std::strlen(path);
    bool known = false;
    for (const auto &s : Settings) known = known || under(s.path, path, length);
    if (!known) return Status::Unknown;
    return withTree(values, work, [&](JsonDocument &tree) {
        for (const auto &s : Settings) {
            if (!under(s.path, path, length) || valueIn(tree, s, item, sizeof item) != Status::Ok) continue; // Not on this board.
            char quoted[PathBytes + 2];
            std::snprintf(quoted, sizeof quoted, "\"%s\"", s.path);
            add(quoted);
        }
        return Status::Ok;
    });
}
} // namespace openosc
