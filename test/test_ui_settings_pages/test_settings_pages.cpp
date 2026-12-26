// Every Settings page in every language, drawn by the real views (ui::SettingsView, MenuRow,
// PropertyRows) with the firmware's fonts, page by page of rows, and the Language list open:
// - no setting, value or title is cut (TextDiagnostics: no critical overflow, no clipped label);
// - every visible label stays inside the 320x240 screen and its parent;
// - names that end in an ellipsis are listed (allowed for names, never for values).
// With OPENOSC_SCREENSHOTS=<directory>, every page is also written there as settings-<code>-<n>.bmp.
#include "openosc/i18n/text.hpp"
#include "openosc/platform/input.hpp"
#include "openosc/settings/preferences_json.hpp"
#include "openosc/ui/editors/meter_properties.hpp"
#include "openosc/ui/components/menu_palette.hpp"
#include "openosc/ui/components/text_fit.hpp"
#include "openosc/ui/editors/property_navigator.hpp"
#include "openosc/ui/settings/key_guide.hpp"
#include "openosc/ui/settings/menu.hpp"
#include "openosc/ui/settings/properties.hpp"
#include "openosc/ui/settings/view.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <unity.h>

using namespace openosc;

namespace {
lv_display_t *display;
uint16_t pixels[320 * 240];
lv_obj_t *menu;
unsigned shots = 0, clipped = 0, ellipses = 0;
std::string failures;

void flush(lv_display_t *d, const lv_area_t *area, uint8_t *data) {
    const auto *source = reinterpret_cast<const uint16_t *>(data);
    for (int y = area->y1; y <= area->y2; ++y)
        for (int x = area->x1; x <= area->x2; ++x) pixels[y * 320 + x] = *source++;
    lv_display_flush_ready(d);
}
void bmp(const std::string &path) { // 24-bit BMP, bottom-up rows.
    auto *file = std::fopen(path.c_str(), "wb");
    if (!file) return;
    const uint32_t row = 320 * 3, size = 54 + row * 240;
    const uint8_t header[54] = {'B', 'M', uint8_t(size), uint8_t(size >> 8), uint8_t(size >> 16), 0, 0, 0, 0, 0, 54, 0, 0, 0,
                                40, 0, 0, 0, 0x40, 1, 0, 0, 240, 0, 0, 0, 1, 0, 24, 0};
    std::fwrite(header, 1, sizeof header, file);
    for (int y = 239; y >= 0; --y)
        for (int x = 0; x < 320; ++x) {
            const uint16_t p = pixels[y * 320 + x];
            const uint8_t bgr[3] = {uint8_t((p & 0x1F) << 3), uint8_t(((p >> 5) & 0x3F) << 2), uint8_t((p >> 11) << 3)};
            std::fwrite(bgr, 1, 3, file);
        }
    std::fclose(file);
}
bool visible(lv_obj_t *o) {
    for (; o; o = lv_obj_get_parent(o)) if (lv_obj_is_hidden(o)) return false;
    return true;
}
void labels(lv_obj_t *object, const char *where) {
    if (!visible(object)) return;
    if (lv_obj_check_type(object, &lv_label_class)) {
        const char *text = lv_label_get_text(object);
        lv_area_t area, parent;
        lv_obj_get_coords(object, &area);
        lv_obj_get_coords(lv_obj_get_parent(object), &parent);
        const auto *font = lv_obj_get_style_text_font(object, LV_PART_MAIN);
        const bool wraps = lv_label_get_long_mode(object) == LV_LABEL_LONG_MODE_WRAP;
        const int w = lv_obj_get_content_width(object), h = lv_obj_get_content_height(object);
        const auto size = ui::TextFit::measure(text, font, wraps ? w : LV_COORD_MAX);
        const bool dots = lv_label_get_long_mode(object) == LV_LABEL_LONG_MODE_DOTS;
        if (text && *text && lv_obj_get_style_width(object, LV_PART_MAIN) != LV_SIZE_CONTENT && (size.x > w || (wraps && size.y > h))) {
            if (dots) ++ellipses;
            else { ++clipped; failures += std::string(where) + ": clipped \"" + text + "\"\n"; }
        }
        if (area.x1 < 0 || area.y1 < 0 || area.x2 >= 320 || area.y2 >= 240 ||
            (!lv_obj_is_overflow_visible(lv_obj_get_parent(object)) &&
             (area.x1 < parent.x1 || area.y1 < parent.y1 || area.x2 > parent.x2 || area.y2 > parent.y2))) {
            ++clipped;
            failures += std::string(where) + ": outside \"" + (text ? text : "") + "\"\n";
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i) labels(lv_obj_get_child(object, int32_t(i)), where);
}
void shot(const char *where) {
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(display);
    labels(lv_screen_active(), where);
    ++shots;
    if (const char *directory = std::getenv("OPENOSC_SCREENSHOTS"))
        bmp(std::string(directory) + "/settings-" + i18n::code(i18n::language()) + "-" + std::to_string(shots) + ".bmp");
}
// Settings > Device > Memory as the ZT703S links it (GitHub #458): DTCM to its stack, a full AXI,
// AHB and SRAM4, ITCM's null guard and DTCM's shared records counted as used, Flash with the image's
// header and trailer, and the GUI heap's pool in AXI.
MemoryReport memoryReport(bool heap) {
    MemoryReport report;
    const struct { const char *name; uint32_t bank, bytes, origin, end, limit; bool stack; } banks[] = {
        {"DTCM", 0x20000000, 128u << 10, 0x20000000, 0x200139b8, 0x2001ff00, true},
        {"AXI", 0x24000000, 1024u << 10, 0x24000000, 0x240fffe0, 0x24100000, false},
        {"AHB", 0x30000000, 128u << 10, 0x30000000, 0x30020000, 0x30020000, false},
        {"SRAM4", 0x38000000, 32u << 10, 0x38000000, 0x38008000, 0x38008000, false},
        {"ITCM", 0, 64u << 10, 0x400, 0xfe10, 0x10000, false},
        {"Flash", 0x08040000, 0x1c0000, 0x08040400, 0x081c7060, 0x08200000, false},
    };
    for (const auto &b : banks) {
        MemoryRegion region;
        TEST_ASSERT_TRUE(MemoryRegion::of(region, b.name, b.bank, b.bytes, b.origin, b.end, b.limit, b.stack));
        TEST_ASSERT_TRUE(report.add(region));
    }
    report.heapBank = "AXI";
    report.heapValid = heap;
    if (heap) report.heap = {61160, 23400, 43100, 37760, 30720, 19};
    return report;
}
// The fixture's menu colours, on the menu box as ApplicationView::menuFrame puts them: its labels inherit the text colour.
ui::MenuPalette fixturePalette() {
    ui::MenuPalette palette;
    palette.surface = 0x0f172a; palette.frame = 0x334155; palette.text = 0xe2e8f0; palette.secondary = 0x94a3b8;
    palette.selection = 0x1e293b; palette.accent = 0x38bdf8; palette.track = 0x334155; palette.knob = 0xe2e8f0; palette.knobOn = 0x0f172a;
    return palette;
}
// The texts of the labels drawn in the menu, in drawing order.
std::vector<std::string> menuTexts() {
    std::vector<std::string> texts;
    for (unsigned i = 0; i < lv_obj_get_child_count(menu); ++i) {
        auto *child = lv_obj_get_child(menu, int32_t(i));
        if (lv_obj_check_type(child, &lv_label_class)) texts.emplace_back(lv_label_get_text(child));
    }
    return texts;
}
void page(ui::SettingsMenu &settings, const Preferences &prefs, const ui::MenuPalette &palette,
          MeasurementMode mode = MeasurementMode::Oscilloscope) {
    char where[96];
    for (unsigned row = 0; row < settings.count() || (!settings.count() && row == 0); row += 4) {
        lv_obj_clean(menu);
        ui::PropertyNavigator navigator;
        navigator.reset(row);
        ui::SettingsProperties rows(settings, prefs, prefs.scope.runMode);
        rows.mode(mode);
        if (settings.page() == ui::SettingsPage::Memory) { // Without a GUI heap reading too (no display).
            ui::SettingsView(menu, palette).memory(settings, memoryReport(false));
            std::snprintf(where, sizeof where, "%s %s without heap", i18n::code(i18n::language()), settings.title());
            shot(where);
            lv_obj_clean(menu);
            ui::SettingsView(menu, palette).memory(settings, memoryReport(true));
        } else if (settings.information()) ui::SettingsView(menu, palette).information(settings, {0x852018, 16u << 20, 12000u << 10, true});
        else ui::SettingsView(menu, palette).menu(settings, rows, navigator, tr(TextId::MsgSavedAtPowerOff));
        std::snprintf(where, sizeof where, "%s %s row %u", i18n::code(i18n::language()), settings.title(), row);
        shot(where);
        if (settings.information()) break;
    }
}
void walk(ui::SettingsMenu &settings, const Preferences &prefs, const ui::MenuPalette &palette, unsigned depth) {
    page(settings, prefs, palette);
    if (settings.page() == ui::SettingsPage::KeyGuide) {
        page(settings, prefs, palette, MeasurementMode::Multimeter);
        page(settings, prefs, palette, MeasurementMode::Generator);
        auto classic = prefs;
        classic.scope.keys.automatic = ScopeKeys::Auto::Classic;
        page(settings, classic, palette);
    }
    if (depth > 4) return;
    for (unsigned row = 0; row < settings.count(); ++row) {
        if (settings.entry(row).child == ui::SettingsPage::Count) continue;
        settings.enter(row);
        walk(settings, prefs, palette, depth + 1);
        settings.back();
    }
}
} // namespace

void setUp() {}
void tearDown() { i18n::select(i18n::English); }

void test_short_settings_path_uses_ascii_ellipsis() {
    ui::SettingsMenu settings;
    settings.open(ui::SettingsPage::ScopeKeys, ui::SettingsAction::AutoKey);
    char path[96];
    TEST_ASSERT_EQUAL_UINT(1, settings.path(path, sizeof path, 1));
    TEST_ASSERT_EQUAL_INT(0, std::strncmp(path, "... / ", 6));
}

// Settings > Device > Memory (GitHub #458): next to Storage, read-only like it, and each bank's static use
// counts the bytes outside its linker region (guards, headers, shared records) without the heap again.
void test_memory_page_accounting() {
    ui::SettingsMenu settings;
    settings.open(ui::SettingsPage::Device, ui::SettingsAction::Storage);
    TEST_ASSERT_EQUAL(int(ui::SettingsPage::Memory), int(settings.entry(settings.selected() + 1).child));
    settings.enter(settings.selected() + 1);
    TEST_ASSERT_EQUAL(int(ui::SettingsPage::Memory), int(settings.page()));
    TEST_ASSERT_TRUE(settings.information());
    TEST_ASSERT_TRUE(settings.back());
    TEST_ASSERT_EQUAL(int(ui::SettingsPage::Device), int(settings.page()));

    const auto report = memoryReport(true);
    TEST_ASSERT_EQUAL_UINT(6, report.count);
    const auto &dtcm = report.regions[0], &axi = report.regions[1], &itcm = report.regions[4], &flash = report.regions[5];
    TEST_ASSERT_TRUE(dtcm.stack);
    TEST_ASSERT_EQUAL_UINT32(0x2001ff00 - 0x200139b8, dtcm.free());          // The main stack's room.
    TEST_ASSERT_EQUAL_UINT32(0x139b8 + 256, dtcm.used);                      // With the reset and Recovery records.
    TEST_ASSERT_EQUAL_UINT32(32, axi.free());                                // The GUI heap's pool is inside, not added.
    TEST_ASSERT_EQUAL_UINT32(1024 + (0xfe10 - 0x400), itcm.used);            // With the unused first 1 KiB.
    TEST_ASSERT_EQUAL_UINT32(1024 + (0x081c7060 - 0x08040400), flash.used);  // Header, program and trailer.
    TEST_ASSERT_EQUAL_UINT32(0x08200000 - 0x081c7060, flash.free());
    TEST_ASSERT_EQUAL_UINT32(0x1c0000, flash.size);
    uint32_t total = 0;
    for (unsigned i = 0; i < report.count; ++i) total += report.regions[i].used + report.regions[i].free();
    TEST_ASSERT_EQUAL_UINT32((128u + 1024 + 128 + 32 + 64) * 1024 + 0x1c0000, total);

    // Drawn: AXI's 32 free bytes stay visibly nonzero, a full bank (AHB) reads zero.
    settings.open(ui::SettingsPage::Memory, ui::SettingsAction::None);
    lv_obj_clean(menu);
    ui::SettingsView(menu, fixturePalette()).memory(settings, report);
    const auto texts = menuTexts();
    const auto row = [&](const char *name) {
        for (size_t i = 0; i + 3 < texts.size(); ++i)
            if (texts[i] == name) return std::vector<std::string>(texts.begin() + long(i) + 1, texts.begin() + long(i) + 4);
        return std::vector<std::string>();
    };
    TEST_ASSERT_TRUE(row("AXI") == (std::vector<std::string>{"1023.969", "0.031", "1024.000"}));
    TEST_ASSERT_TRUE(row("AHB") == (std::vector<std::string>{"128.000", "0.000", "128.000"}));
    TEST_ASSERT_TRUE(row("Flash") == (std::vector<std::string>{"1564.094", "227.906", "1792.000"}));
    lv_obj_clean(menu);

    MemoryRegion untouched;
    TEST_ASSERT_FALSE(MemoryRegion::of(untouched, "X", 0x1000, 0x100, 0x1000, 0x1200, 0x1100)); // End past the limit.
    TEST_ASSERT_FALSE(MemoryRegion::of(untouched, "X", 0x1000, 0x100, 0x0f00, 0x1000, 0x1100)); // Origin below the bank.
    TEST_ASSERT_FALSE(MemoryRegion::of(untouched, "X", 0x1000, 0x100, 0x1000, 0x1000, 0x1200)); // Limit past the bank.
    TEST_ASSERT_EQUAL_STRING("", untouched.name);
    MemoryReport full;
    for (unsigned i = 0; i < MemoryReport::Capacity; ++i) TEST_ASSERT_TRUE(full.add(dtcm));
    TEST_ASSERT_FALSE(full.add(dtcm));
}

void test_every_settings_page_in_every_language() {
    const auto palette = fixturePalette();
    ui::TextDiagnostics::clear();
    for (unsigned l = 0; l < i18n::languageCount(); ++l) {
        TEST_ASSERT_TRUE(i18n::select(uint8_t(l)));
        Preferences prefs;
        prefs.language = uint8_t(l);
        ui::SettingsMenu settings;
        settings.open();
        walk(settings, prefs, palette, 0);
        // All four holds share the same list. Scroll it to include the longer translated actions.
        settings.open(ui::SettingsPage::ScopeKeys, ui::SettingsAction::F1Hold);
        ui::SettingsProperties shortcuts(settings, prefs, prefs.scope.runMode);
        ui::PropertyNavigator picker;
        picker.reset(settings.selected());
        picker.keys(Keypad::Menu, shortcuts);
        for (unsigned i = 0; i < shortcuts.options(settings.selected()); ++i) {
            TEST_ASSERT_EQUAL(int(ui::PropertyNavigator::Mode::Choice), int(picker.mode()));
            TEST_ASSERT_EQUAL_UINT(i, picker.draft());
            lv_obj_clean(menu);
            ui::SettingsView(menu, palette).menu(settings, shortcuts, picker, tr(TextId::MsgSavedAtPowerOff));
            shot("Scope hold actions");
            picker.keys(Keypad::Down, shortcuts);
        }
        for (unsigned option = 1; option < 4; ++option) { // Adjustment pop-ups' other values: DMM, Scope, Both (GitHub #418).
            Preferences chosen = prefs;
            settings.open(ui::SettingsPage::KeysAndTips, ui::SettingsAction::AdjustmentPopups);
            ui::SettingsProperties choices(settings, chosen, chosen.scope.runMode);
            TEST_ASSERT_TRUE(choices.choose(settings.selected(), option));
            page(settings, choices.preferences(), palette);
        }
        settings.open(); // Each native name with its English equivalent, without "English / English".
        unsigned row = 0;
        while (row < settings.count() && settings.entry(row).action != ui::SettingsAction::Language) ++row;
        TEST_ASSERT_TRUE(row < settings.count());
        ui::PropertyNavigator navigator;
        navigator.reset(row);
        ui::SettingsProperties rows(settings, prefs, prefs.scope.runMode);
        TEST_ASSERT_EQUAL(int(ui::PropertyNavigator::Outcome::None), int(navigator.keys(Keypad::Menu, rows)));
        TEST_ASSERT_EQUAL(int(ui::PropertyNavigator::Mode::Choice), int(navigator.mode()));
        char name[48];
        for (unsigned i = 0; i < i18n::languageCount(); ++i) {
            rows.optionName(row, i, name, sizeof name);
            const std::string native = i18n::nativeName(uint8_t(i));
            const std::string english = tr(uint8_t(i), TextId::LanguageEnglishName, i18n::Variant::Full);
            const std::string both = native == english ? native : native + " / " + english;
            TEST_ASSERT_EQUAL_STRING(both.c_str(), name);
        }
    }
    unsigned critical = 0;
    for (unsigned i = 0; i < ui::TextDiagnostics::count(); ++i) {
        const auto &r = ui::TextDiagnostics::at(i);
        if (r.outcome == ui::TextChoice::Outcome::Overflow) {
            ++critical;
            failures += std::string(i18n::code(r.language)) + " " + r.component + ": does not fit \"" + r.text + "\"\n";
        }
        if (r.outcome == ui::TextChoice::Outcome::Ellipsis)
            std::printf("ellipsis (allowed for a name): %s %s \"%s\"\n", i18n::code(r.language), r.component, r.text);
    }
    std::printf("%u Settings pages drawn in %u languages, %u labels ended in an ellipsis\n", shots, i18n::languageCount(), ellipses);
    TEST_ASSERT_GREATER_THAN_UINT(20 * i18n::languageCount(), shots);
    if (critical || clipped) TEST_FAIL_MESSAGE(failures.c_str());
}

void test_dmm_function_memory_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::KeysAndTips, Action::MeterFunctionKeys);
    TEST_ASSERT_EQUAL(int(Action::MeterFunctionKeys), int(settings.current().action));
    TEST_ASSERT_TRUE(settings.back());
    TEST_ASSERT_EQUAL(int(Page::KeysAndTips), int(settings.current().child));

    Preferences initial, decoded;
    static char json[PreferencesJson::MaxBytes + 1];
    TEST_ASSERT_FALSE(initial.meterRememberFunction);
    TEST_ASSERT_EQUAL_UINT(0, initial.meter.f2Priority);
    // Reuse the destination so a file without either key must clear an earlier selection.
    const char *const stored[] = {"default", "resistance", "continuity", "diode", "capacitance"};
    for (unsigned option : {1u, 0u}) {
        initial.meterRememberFunction = option;
        for (unsigned priority : {1u, 2u, 3u, 4u, 0u}) {
            initial.meter.f2Priority = priority;
            const size_t bytes = PreferencesJson::encode(initial, json, sizeof json);
            TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
            TEST_ASSERT_EQUAL(option != 0, std::strstr(json, "\"remember_function\"") != nullptr);
            TEST_ASSERT_EQUAL(priority != 0, std::strstr(json, "\"f2_priority\"") != nullptr);
            if (priority) TEST_ASSERT_NOT_NULL(std::strstr(json, stored[priority]));
            TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
            TEST_ASSERT_EQUAL(option != 0, decoded.meterRememberFunction);
            TEST_ASSERT_EQUAL_UINT(priority, decoded.meter.f2Priority);
        }
    }
    TEST_ASSERT_TRUE(initial.meter.f4.temperature && initial.meter.f4.currentLoop);
    for (const MeterF4 f4 : {MeterF4{false, true}, MeterF4{true, false}, MeterF4{false, false}, MeterF4{}}) {
        initial.meter.f4 = f4;
        const size_t bytes = PreferencesJson::encode(initial, json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_EQUAL(!f4.temperature, std::strstr(json, "\"f4_temperature\"") != nullptr);
        TEST_ASSERT_EQUAL(!f4.currentLoop, std::strstr(json, "\"f4_current_loop\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(f4.temperature, decoded.meter.f4.temperature);
        TEST_ASSERT_EQUAL(f4.currentLoop, decoded.meter.f4.currentLoop);
    }
    initial.meter.f2Priority = MeterPreferences::F2Priorities;
    TEST_ASSERT_FALSE(initial.valid());
}

// Measurement > Current clamp (GitHub #741): in the file as the clamp's mV/A, only while it is on; a file
// without the key, or with a clamp this firmware does not know, reads as Off.
void test_meter_current_clamp_round_trip() {
    using Clamp = dmm::CurrentClamp;
    Preferences initial, decoded;
    static char json[PreferencesJson::MaxBytes + 1];
    TEST_ASSERT_EQUAL_UINT(Clamp::Off, initial.meter.clamp);
    const char *const stored[] = {"", "\"clamp_mv_per_a\":100", "\"clamp_mv_per_a\":10", "\"clamp_mv_per_a\":1"};
    for (const auto scale : {Clamp::MillivoltsPerAmpere100, Clamp::MillivoltsPerAmpere10, Clamp::MillivoltsPerAmpere1, Clamp::Off}) {
        initial.meter.clamp = scale;
        const size_t bytes = PreferencesJson::encode(initial, json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        std::string text(json, bytes);
        text.erase(std::remove_if(text.begin(), text.end(), [](char c) { return std::strchr(" \r\n", c); }), text.end());
        const auto at = text.find("\"clamp_mv_per_a\"");
        TEST_ASSERT_EQUAL(scale != Clamp::Off, at != std::string::npos);
        if (scale != Clamp::Off) {
            const std::string key = stored[scale];
            TEST_ASSERT_EQUAL_STRING_LEN(key.c_str(), text.c_str() + at, key.size());
            TEST_ASSERT_TRUE(text[at + key.size()] == ',' || text[at + key.size()] == '}');
        }
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL_UINT(scale, decoded.meter.clamp);
    }
    initial.meter.clamp = Clamp::MillivoltsPerAmpere100;
    const std::string base(json, PreferencesJson::encode(initial, json, sizeof json));
    const auto key = base.find("\"clamp_mv_per_a\""), value = base.find("100", key);
    TEST_ASSERT_TRUE(key != std::string::npos && value != std::string::npos);
    for (const char *unknown : {"50", "0", "-10", "\"100\"", "true"}) {
        const std::string file = std::string(base).replace(value, 3, unknown);
        TEST_ASSERT_TRUE_MESSAGE(PreferencesJson::parse(file.c_str(), file.size(), decoded), unknown);
        TEST_ASSERT_EQUAL_UINT_MESSAGE(Clamp::Off, decoded.meter.clamp, unknown);
    }
    initial.meter.clamp = Clamp::Count;
    TEST_ASSERT_FALSE(initial.valid());
}

// Measurement > dBm reference (GitHub #747): the ohms in force and the user's own, in the file only away
// from the defaults; anything but whole ohms in the range reads as that one's default. The menu's two rows.
void test_meter_dbm_reference() {
    using Reference = dmm::DbmReference;
    using Row = ui::MeterProperties;
    static char json[PreferencesJson::MaxBytes + 1];
    Preferences initial, decoded;
    for (const Reference reference : {Reference{}, Reference{600, 100}, Reference{1200, 1200}, Reference{4, 9999}, Reference{50, 1}}) {
        initial.meter.dbm(reference);
        const std::string text(json, PreferencesJson::encode(initial, json, sizeof json, false));
        char stored[40];
        std::snprintf(stored, sizeof stored, "\"dbm_ohms\":[%u,%u]", reference.ohms, reference.custom);
        TEST_ASSERT_EQUAL_MESSAGE(!(reference == Reference{}), text.find(stored) != std::string::npos, stored);
        TEST_ASSERT_EQUAL_MESSAGE(!(reference == Reference{}), text.find("dbm_ohms") != std::string::npos, stored);
        TEST_ASSERT_TRUE(PreferencesJson::parse(text.c_str(), text.size(), decoded));
        TEST_ASSERT_TRUE_MESSAGE(reference == decoded.meter.dbm(), stored);
    }
    for (unsigned i = 0; i < Reference::PresetCount; ++i) { // Every preset is kept, and the user's own ohms beside it.
        initial.meter.dbm({Reference::Presets[i], 1200});
        const std::string text(json, PreferencesJson::encode(initial, json, sizeof json));
        TEST_ASSERT_TRUE(PreferencesJson::parse(text.c_str(), text.size(), decoded));
        TEST_ASSERT_TRUE((decoded.meter.dbm() == Reference{Reference::Presets[i], 1200}));
    }
    initial.meter.dbm({1234, 100}); // Ohms of no preset are the user's own.
    initial.meter.display = 2; // A neighbour that a damaged reference leaves alone.
    const std::string base(json, PreferencesJson::encode(initial, json, sizeof json, false));
    const std::string field = "[1234,1234]";
    const auto value = base.find(field, base.find("\"dbm_ohms\""));
    TEST_ASSERT_TRUE(value != std::string::npos);
    const auto read = [&](const std::string &damaged, Reference expected) {
        const std::string file = std::string(base).replace(value, field.size(), damaged);
        TEST_ASSERT_TRUE_MESSAGE(PreferencesJson::parse(file.c_str(), file.size(), decoded), damaged.c_str());
        TEST_ASSERT_TRUE_MESSAGE(expected == decoded.meter.dbm(), damaged.c_str());
        TEST_ASSERT_EQUAL_UINT_MESSAGE(2, decoded.meter.display, damaged.c_str());
    };
    for (const char *bad : {"0", "10000", "65586", "-50", "7.5", "\"600\"", "true", "null"}) { // Each element stands alone.
        read("[" + std::string(bad) + ",1200]", {50, 1200});
        read("[600," + std::string(bad) + "]", {600, 100});
    }
    for (const char *bad : {"600", "\"600\"", "{}", "[]", "null"}) read(bad, {});
    read("[600]", {600, 100});
    initial.meter.dbm({0, 100});
    TEST_ASSERT_FALSE(initial.valid());

    ui::MeterProperties menu{dmm::Result{}};
    char text[24];
    TEST_ASSERT_TRUE(menu.choose(Row::DbmReference, Reference::PresetCount - 1));
    menu.value(Row::DbmReference, text, sizeof text);
    TEST_ASSERT_EQUAL_STRING("600 Ω", text);
    menu.setNumber(Row::DbmCustom, 1000); // Entered while a preset is in force: it stays until committed.
    TEST_ASSERT_EQUAL_UINT(600, menu.dbm().ohms);
    TEST_ASSERT_EQUAL_INT(100, menu.coarseStep(Row::DbmCustom));
    menu.adjust(Row::DbmCustom, -100);
    TEST_ASSERT_EQUAL_INT(900, menu.number(Row::DbmCustom));
    TEST_ASSERT_EQUAL_INT(10, menu.coarseStep(Row::DbmCustom));
    menu.setNumber(Row::DbmCustom, 1);
    menu.adjust(Row::DbmCustom, -10);
    TEST_ASSERT_EQUAL_INT(1, menu.number(Row::DbmCustom));
    menu.setNumber(Row::DbmCustom, 9999);
    menu.adjust(Row::DbmCustom, 100);
    TEST_ASSERT_EQUAL_INT(9999, menu.number(Row::DbmCustom));
    TEST_ASSERT_TRUE(menu.choose(Row::DbmReference, Reference::PresetCount));
    TEST_ASSERT_EQUAL_UINT(9999, menu.dbm().ohms);
    TEST_ASSERT_FALSE(menu.choose(Row::DbmReference, Reference::PresetCount + 1));
}

// Wireless Module retention: the last confirmed power and Wi-Fi mode in companion.power/wifi_mode, written
// only when either differs from off; an unknown mode reads as off and never refuses the file.
void test_companion_retention_round_trip() {
    Preferences values, decoded;
    static char json[PreferencesJson::MaxBytes + 1];
    size_t bytes = PreferencesJson::encode(values, json, sizeof json);
    TEST_ASSERT_NULL(std::strstr(json, "\"companion\""));
    values.setCompanionPower(true);
    values.setCompanionWifiMode(2);
    values.setCompanionInstalled(true);
    TEST_ASSERT_EQUAL_UINT(1, values.companionPower());
    TEST_ASSERT_EQUAL_UINT(2, values.companionWifiMode());
    TEST_ASSERT_TRUE(values.companionInstalled());
    bytes = PreferencesJson::encode(values, json, sizeof json);
    TEST_ASSERT_NOT_NULL(std::strstr(json, "\"access_point\""));
    TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
    TEST_ASSERT_EQUAL_UINT(1, decoded.companionPower());
    TEST_ASSERT_EQUAL_UINT(2, decoded.companionWifiMode());
    TEST_ASSERT_TRUE(decoded.companionInstalled());
    TEST_ASSERT_TRUE(decoded.valid());
    // A module once fitted, power and mode off: the fitted bit alone is kept, so the glyph stays.
    Preferences fitted, fittedDecoded;
    fitted.setCompanionInstalled(true);
    bytes = PreferencesJson::encode(fitted, json, sizeof json);
    TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, fittedDecoded));
    TEST_ASSERT_TRUE(fittedDecoded.companionInstalled());
    TEST_ASSERT_EQUAL_UINT(0, fittedDecoded.companionPower());
    TEST_ASSERT_EQUAL_UINT(0, fittedDecoded.companionWifiMode());
    const char unknown[] = R"({"schema":1,"display":{"brightness":41},"companion":{"power":true,"wifi_mode":"mesh"}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(unknown, sizeof unknown - 1, decoded));
    TEST_ASSERT_EQUAL_UINT(1, decoded.companionPower());
    TEST_ASSERT_EQUAL_UINT(0, decoded.companionWifiMode());
    TEST_ASSERT_FALSE(decoded.companionInstalled()); // Absent: none fitted.
    TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
}

// GitHub #395, #418: Settings > Keys & tips > Adjustment pop-ups: Off, DMM, Scope or
// Both, Off by default. Off leaves both keys out (older builds never see them); Both writes the Scope's key
// as older builds did, which they read as both screens; a file without the DMM's key keeps that meaning.
// A non-boolean value refuses the file; a missing one keeps Off and every other key of the file.
void test_adjustment_popups_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::KeysAndTips, Action::AdjustmentPopups);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::AdjustmentPopups), int(settings.entry(row).action));
    TEST_ASSERT_EQUAL(int(Action::MenuLeftKey), int(settings.entry(row - 1).action));
    TEST_ASSERT_EQUAL(int(TextId::SettingsAdjustmentPopups), int(settings.entry(row).name));

    Preferences initial, decoded;
    TEST_ASSERT_FALSE(initial.scopeAdjustmentPopups);
    TEST_ASSERT_FALSE(initial.meterAdjustmentPopups);
    initial.swapChannels = 1;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Choice), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(4, rows.options(row));
    TEST_ASSERT_EQUAL_UINT(0, rows.option(row));
    const char *names[] = {"Off", "DMM", "Scope", "Both"};
    char name[24];
    for (unsigned option = 0; option < 4; ++option) {
        rows.optionName(row, option, name, sizeof name);
        TEST_ASSERT_EQUAL_STRING(names[option], name);
    }
    struct Case { unsigned option; bool scope, meter, scopeKey, meterKey; };
    static char json[PreferencesJson::MaxBytes + 1];
    for (const Case c : {Case{1, false, true, false, true}, Case{2, true, false, true, true}, Case{3, true, true, true, true},
                         Case{0, false, false, false, false}}) {
        TEST_ASSERT_TRUE(rows.choose(row, c.option));
        TEST_ASSERT_EQUAL_UINT(c.option, rows.option(row));
        TEST_ASSERT_EQUAL(c.scope, rows.preferences().scopeAdjustmentPopups);
        TEST_ASSERT_EQUAL(c.meter, rows.preferences().meterAdjustmentPopups);
        rows.value(row, name, sizeof name);
        TEST_ASSERT_EQUAL_STRING(names[c.option], name);
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_EQUAL(c.scopeKey, std::strstr(json, "\"scope_adjustment_popups\"") != nullptr);
        TEST_ASSERT_EQUAL(c.meterKey, std::strstr(json, "\"dmm_adjustment_popups\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(c.scope, decoded.scopeAdjustmentPopups);
        TEST_ASSERT_EQUAL(c.meter, decoded.meterAdjustmentPopups);
        TEST_ASSERT_EQUAL_UINT(1, decoded.swapChannels); // The neighbouring setting stays as it was.
    }
    const char on[] = R"({"schema":1,"display":{"brightness":41,"scope_adjustment_popups":true}})"; // Older On: both.
    TEST_ASSERT_TRUE(PreferencesJson::parse(on, sizeof on - 1, decoded));
    TEST_ASSERT_TRUE(decoded.scopeAdjustmentPopups);
    TEST_ASSERT_TRUE(decoded.meterAdjustmentPopups);
    TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
    const char off[] = R"({"schema":1,"display":{"brightness":41,"scope_adjustment_popups":false}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(off, sizeof off - 1, decoded));
    TEST_ASSERT_FALSE(decoded.scopeAdjustmentPopups);
    TEST_ASSERT_FALSE(decoded.meterAdjustmentPopups);
    const char older[] = R"({"schema":1,"display":{"brightness":41}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(older, sizeof older - 1, decoded));
    TEST_ASSERT_FALSE(decoded.scopeAdjustmentPopups);
    TEST_ASSERT_FALSE(decoded.meterAdjustmentPopups);
    const char meter[] = R"({"schema":1,"display":{"brightness":41,"dmm_adjustment_popups":true}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(meter, sizeof meter - 1, decoded));
    TEST_ASSERT_FALSE(decoded.scopeAdjustmentPopups);
    TEST_ASSERT_TRUE(decoded.meterAdjustmentPopups);
    const char numeric[] = R"({"schema":1,"display":{"brightness":41,"scope_adjustment_popups":1}})";
    TEST_ASSERT_FALSE(PreferencesJson::parse(numeric, sizeof numeric - 1, decoded));
    const char meterNumeric[] = R"({"schema":1,"display":{"brightness":41,"dmm_adjustment_popups":1}})";
    TEST_ASSERT_FALSE(PreferencesJson::parse(meterNumeric, sizeof meterNumeric - 1, decoded));
}

void test_scope_keep_zoom_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::ScopeKeys, Action::KeepScopeZoom);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::KeepScopeZoom), int(settings.entry(row).action));

    Preferences initial, decoded;
    initial.scope.keys.automatic = ScopeKeys::Auto::Classic;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Toggle), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(0, rows.option(row));
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option : {1u, 0u}) {
        TEST_ASSERT_TRUE(rows.choose(row, option));
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_EQUAL(option != 0, std::strstr(json, "\"keep_zoom\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(option != 0, decoded.scope.keys.keepZoom);
        TEST_ASSERT_EQUAL(int(ScopeKeys::Auto::Classic), int(decoded.scope.keys.automatic));
    }
}

// Issue #317: Settings > Keys & tips > Scope shortcuts > Invert scale keys, between Pan direction and V/div steps (#649).
// Off by default and absent from the file while off (older builds never see the key); a malformed or
// missing value keeps Off and every other key of the file.
void test_scope_invert_scale_keys_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::ScopeKeys, Action::InvertScaleKeys);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::InvertScaleKeys), int(settings.entry(row).action));
    TEST_ASSERT_TRUE(row > 0);
    TEST_ASSERT_EQUAL(int(Action::PanDirection), int(settings.entry(row - 1).action));
    TEST_ASSERT_EQUAL(int(Action::ScaleSteps), int(settings.entry(row + 1).action));

    Preferences initial, decoded;
    TEST_ASSERT_FALSE(initial.scope.keys.invertScale);
    initial.scope.keys.automatic = ScopeKeys::Auto::Classic;
    initial.scope.keys.keepZoom = true;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Toggle), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(2, rows.options(row));
    TEST_ASSERT_EQUAL_UINT(0, rows.option(row));
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option : {1u, 0u}) {
        TEST_ASSERT_TRUE(rows.choose(row, option));
        TEST_ASSERT_EQUAL(option != 0, rows.preferences().scope.keys.invertScale);
        TEST_ASSERT_EQUAL_UINT(option, rows.option(row));
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_EQUAL(option != 0, std::strstr(json, "\"invert_scale\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(option != 0, decoded.scope.keys.invertScale);
        TEST_ASSERT_TRUE(decoded.scope.keys.keepZoom); // The neighbouring keys stay as they were.
        TEST_ASSERT_EQUAL(int(ScopeKeys::Auto::Classic), int(decoded.scope.keys.automatic));
        TEST_ASSERT_TRUE(decoded.scope.keys == rows.preferences().scope.keys);
    }
    // ScopeKeys::operator== sees the new field (the settings flow compares before saving).
    ScopeKeys a, b;
    b.invertScale = true;
    TEST_ASSERT_FALSE(a == b);

    // A file from before #317 (no key) and malformed values: Off, and the rest of the file loads.
    const char *values[] = {nullptr, "\"yes\"", "1", "null", "{}", "[true]"};
    for (const char *value : values) {
        const int bytes = value
            ? std::snprintf(json, sizeof json,
                  "{\"schema\":1,\"display\":{\"brightness\":41},\"scope\":{\"keys\":{\"auto\":\"classic\","
                  "\"f2_hold\":\"reset_zoom_pan\",\"keep_zoom\":true,\"invert_scale\":%s}}}", value)
            : std::snprintf(json, sizeof json,
                  "{\"schema\":1,\"display\":{\"brightness\":41},\"scope\":{\"keys\":{\"auto\":\"classic\","
                  "\"f2_hold\":\"reset_zoom_pan\",\"keep_zoom\":true}}}");
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, size_t(bytes), decoded));
        TEST_ASSERT_FALSE(decoded.scope.keys.invertScale);
        TEST_ASSERT_TRUE(decoded.scope.keys.keepZoom);
        TEST_ASSERT_EQUAL(int(ScopeKeys::Auto::Classic), int(decoded.scope.keys.automatic));
        TEST_ASSERT_EQUAL(int(ScopeKeys::Shortcut::ZoomPan), int(decoded.scope.keys.holds[ScopeKeys::F2]));
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
    }
    const char on[] = R"({"schema":1,"scope":{"keys":{"invert_scale":true}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(on, sizeof on - 1, decoded));
    TEST_ASSERT_TRUE(decoded.scope.keys.invertScale);
    TEST_ASSERT_FALSE(decoded.scope.keys.keepZoom);
}

// GitHub #649: Settings > Keys & tips > Scope shortcuts > V/div steps, after Invert scale keys: 1-2-5 by
// default, All also stops at 40 mV and 2.5 V. Written only as all (older builds never see the key); a
// file without it or with a malformed value keeps 1-2-5 and every other key of the file.
void test_scope_scale_steps_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::ScopeKeys, Action::ScaleSteps);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::ScaleSteps), int(settings.entry(row).action));
    TEST_ASSERT_EQUAL(int(Action::InvertScaleKeys), int(settings.entry(row - 1).action));
    TEST_ASSERT_EQUAL(int(Action::SwapChannels), int(settings.entry(row + 1).action));

    Preferences initial, decoded;
    TEST_ASSERT_FALSE(initial.scope.keys.allScaleSteps);
    initial.scope.keys.invertScale = true;
    initial.scope.keys.channelMenuCycle = true;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Choice), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(2, rows.options(row));
    TEST_ASSERT_EQUAL_UINT(0, rows.option(row));
    char name[32];
    rows.optionName(row, 0, name, sizeof name);
    TEST_ASSERT_EQUAL_STRING("1-2-5", name);
    rows.optionName(row, 1, name, sizeof name);
    TEST_ASSERT_EQUAL_STRING("All", name);
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option : {1u, 0u}) {
        TEST_ASSERT_TRUE(rows.choose(row, option));
        TEST_ASSERT_EQUAL(option != 0, rows.preferences().scope.keys.allScaleSteps);
        TEST_ASSERT_EQUAL_UINT(option, rows.option(row));
        rows.value(row, name, sizeof name);
        TEST_ASSERT_EQUAL_STRING(option ? "All" : "1-2-5", name);
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_EQUAL(option != 0, std::strstr(json, "\"all_scale_steps\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(option != 0, decoded.scope.keys.allScaleSteps);
        TEST_ASSERT_TRUE(decoded.scope.keys.invertScale && decoded.scope.keys.channelMenuCycle); // The other bits stay.
        TEST_ASSERT_TRUE(decoded.scope.keys == rows.preferences().scope.keys);
    }
    TEST_ASSERT_FALSE(rows.choose(row, 2));
    ScopeKeys a, b;
    b.allScaleSteps = true;
    TEST_ASSERT_FALSE(a == b); // The settings flow compares before saving.

    const char *values[] = {nullptr, "\"yes\"", "1", "null", "{}", "[true]"};
    for (const char *value : values) {
        const int bytes = value
            ? std::snprintf(json, sizeof json,
                  "{\"schema\":1,\"display\":{\"brightness\":41},\"scope\":{\"keys\":{\"invert_scale\":true,"
                  "\"keep_offset\":true,\"all_scale_steps\":%s}}}", value)
            : std::snprintf(json, sizeof json,
                  "{\"schema\":1,\"display\":{\"brightness\":41},\"scope\":{\"keys\":{\"invert_scale\":true,"
                  "\"keep_offset\":true}}}");
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, size_t(bytes), decoded));
        TEST_ASSERT_FALSE(decoded.scope.keys.allScaleSteps);
        TEST_ASSERT_TRUE(decoded.scope.keys.invertScale && decoded.scope.keys.keepOffset);
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
    }
    const char on[] = R"({"schema":1,"scope":{"keys":{"all_scale_steps":true}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(on, sizeof on - 1, decoded));
    TEST_ASSERT_TRUE(decoded.scope.keys.allScaleSteps);
    TEST_ASSERT_FALSE(decoded.scope.keys.invertScale);
}

// #658: the shortcut list, key guide and saved names describe the same assignments.
void test_scope_hold_assignments() {
    using Shortcut = ScopeKeys::Shortcut;
    using Action = ui::SettingsAction;
    Preferences initial, decoded;
    const char old[] = R"({"schema":1,"scope":{"keys":{"f2_hold":"reset_zoom_pan","f4_hold":"record_memory"}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(old, sizeof old - 1, initial));
    static char json[PreferencesJson::MaxBytes + 1];
    TEST_ASSERT_TRUE(PreferencesJson::encodeFile(initial, json, sizeof json));
    TEST_ASSERT_NULL(std::strstr(json, "f1_hold"));
    TEST_ASSERT_NULL(std::strstr(json, "f3_hold"));
    const Shortcut expected[] = {Shortcut::Probe, Shortcut::ZoomPan, Shortcut::Midpoint, Shortcut::RecordMemory};
    ui::SettingsMenu menu;
    menu.open(ui::SettingsPage::ScopeKeys, Action::F1Hold);
    ui::SettingsProperties rows(menu, initial, initial.scope.runMode);
    const Action actions[] = {Action::F1Hold, Action::F2Hold, Action::F3Hold, Action::F4Hold};
    const Shortcut assigned[] = {Shortcut::Coupling, Shortcut::Probe, Shortcut::Acquisition, Shortcut::Home};
    for (unsigned key = 0; key < ScopeKeys::FunctionCount; ++key) {
        TEST_ASSERT_EQUAL(int(actions[key]), int(menu.entry(key).action));
        TEST_ASSERT_EQUAL(int(ui::PropertyKind::Choice), int(rows.kind(key)));
        TEST_ASSERT_EQUAL_UINT(unsigned(expected[key]), rows.option(key));
        TEST_ASSERT_EQUAL_UINT(ScopeKeys::shortcutCount(), rows.options(key));
        TEST_ASSERT_FALSE(rows.choose(key, rows.options(key)));
        TEST_ASSERT_TRUE(rows.choose(key, unsigned(assigned[key])));
    }
    const auto bytes = PreferencesJson::encodeFile(rows.preferences(), json, sizeof json);
    TEST_ASSERT_TRUE(bytes && PreferencesJson::parse(json, bytes, decoded));
    TEST_ASSERT_TRUE(decoded.scope.keys == rows.preferences().scope.keys);
    for (unsigned key = 0; key < ScopeKeys::FunctionCount; ++key) {
        char name[96], guide[96];
        TEST_ASSERT_EQUAL(int(assigned[key]), int(decoded.scope.keys.destination(key)));
        rows.value(key, name, sizeof name);
        ui::KeyGuide::value(2 * key + 1, MeasurementMode::Oscilloscope, decoded.scope.keys, guide, sizeof guide);
        TEST_ASSERT_EQUAL_STRING(name, guide);
        if (key == ScopeKeys::F1) TEST_ASSERT_EQUAL_STRING("AC/DC / MATH", name);
    }
    // #681: Recorder is a destination of any of the four keys, saved by its name. A file that names it
    // keeps the default destinations of the other keys.
    TEST_ASSERT_TRUE(ScopeKeys::available(Shortcut::Recorder));
    TEST_ASSERT_TRUE(rows.choose(ScopeKeys::F3, unsigned(Shortcut::Recorder)));
    {
        char name[96], guide[96];
        rows.value(ScopeKeys::F3, name, sizeof name);
        ui::KeyGuide::value(2 * ScopeKeys::F3 + 1, MeasurementMode::Oscilloscope, rows.preferences().scope.keys, guide, sizeof guide);
        TEST_ASSERT_EQUAL_STRING("Recorder", name);
        TEST_ASSERT_EQUAL_STRING(name, guide);
        const auto size = PreferencesJson::encodeFile(rows.preferences(), json, sizeof json);
        TEST_ASSERT_TRUE(size && std::strstr(json, "\"recorder\"") && PreferencesJson::parse(json, size, decoded));
        TEST_ASSERT_EQUAL(int(Shortcut::Recorder), int(decoded.scope.keys.destination(ScopeKeys::F3)));
        const char only[] = R"({"schema":1,"scope":{"keys":{"f1_hold":"recorder"}}})";
        TEST_ASSERT_TRUE(PreferencesJson::parse(only, sizeof only - 1, decoded));
        TEST_ASSERT_EQUAL(int(Shortcut::Recorder), int(decoded.scope.keys.destination(ScopeKeys::F1)));
        for (unsigned key = ScopeKeys::F2; key < ScopeKeys::FunctionCount; ++key)
            TEST_ASSERT_EQUAL(int(ScopeKeys::Defaults[key]), int(decoded.scope.keys.destination(key)));
    }
    // #578: Decoder is a destination of any of the four keys. It is last in the list, so the numbers of the earlier
    // ones stay; Interleave keeps its own where the board has the control and is left out elsewhere.
    TEST_ASSERT_EQUAL_UINT(ScopeKeys::InterleaveControl ? 12 : 11, ScopeKeys::shortcutCount());
    for (unsigned index = 0; index < ScopeKeys::shortcutCount(); ++index) {
        TEST_ASSERT_TRUE(rows.choose(ScopeKeys::F4, index));
        TEST_ASSERT_EQUAL_UINT(index, rows.option(ScopeKeys::F4));
        TEST_ASSERT_TRUE(ScopeKeys::available(rows.preferences().scope.keys.destination(ScopeKeys::F4)));
        char name[96], option[96];
        rows.value(ScopeKeys::F4, name, sizeof name);
        rows.optionName(ScopeKeys::F4, index, option, sizeof option);
        TEST_ASSERT_EQUAL_STRING(name, option);
    }
    for (unsigned key = 0; key < ScopeKeys::FunctionCount; ++key) {
        Preferences chosen;
        ui::SettingsProperties choices(menu, chosen, chosen.scope.runMode);
        TEST_ASSERT_TRUE(choices.choose(key, ScopeKeys::shortcutCount() - 1));
        TEST_ASSERT_EQUAL(int(Shortcut::Decoder), int(choices.preferences().scope.keys.destination(key)));
        char name[96], guide[96], saved[32];
        choices.value(key, name, sizeof name);
        ui::KeyGuide::value(2 * key + 1, MeasurementMode::Oscilloscope, choices.preferences().scope.keys, guide, sizeof guide);
        TEST_ASSERT_EQUAL_STRING("Decoder", name);
        TEST_ASSERT_EQUAL_STRING(name, guide);
        const auto size = PreferencesJson::encodeFile(choices.preferences(), json, sizeof json);
        TEST_ASSERT_TRUE(size);
        const char *assignment = std::strstr(json, "\"keys\"");
        std::snprintf(saved, sizeof saved, "\"f%u_hold\"", key + 1);
        TEST_ASSERT_NOT_NULL(assignment);
        TEST_ASSERT_NOT_NULL(assignment = std::strstr(assignment, saved));
        TEST_ASSERT_NOT_NULL(assignment = std::strchr(assignment, ':'));
        assignment += 1 + std::strspn(assignment + 1, " ");
        TEST_ASSERT_EQUAL_INT(0, std::strncmp(assignment, "\"decoder\"", 9));
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, size, decoded));
        TEST_ASSERT_TRUE(decoded.scope.keys == choices.preferences().scope.keys);
    }
    const char bad[] = R"({"schema":1,"scope":{"keys":{"f1_hold":"unknown","f2_hold":"coupling","f3_hold":true,"f4_hold":"probe"}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(bad, sizeof bad - 1, decoded));
    TEST_ASSERT_EQUAL(int(Shortcut::Probe), int(decoded.scope.keys.destination(ScopeKeys::F1)));
    TEST_ASSERT_EQUAL(int(Shortcut::Coupling), int(decoded.scope.keys.destination(ScopeKeys::F2)));
    TEST_ASSERT_EQUAL(int(Shortcut::Midpoint), int(decoded.scope.keys.destination(ScopeKeys::F3)));
    TEST_ASSERT_EQUAL(int(Shortcut::Probe), int(decoded.scope.keys.destination(ScopeKeys::F4)));
}

// Issue #348: Settings > Keys & tips > Scope shortcuts > AUTO vertical offset, right after AUTO key. Auto
// (centre each waveform) by default and absent from the file; Keep 0 V is saved as keep_offset true. A
// malformed or missing value keeps Auto and every other key of the file.
void test_scope_auto_offset_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::ScopeKeys, Action::AutoOffset);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::AutoOffset), int(settings.entry(row).action));
    TEST_ASSERT_EQUAL(int(TextId::SettingsAutoOffset), int(settings.entry(row).name));
    TEST_ASSERT_TRUE(row > 0);
    TEST_ASSERT_EQUAL(int(Action::AutoKey), int(settings.entry(row - 1).action));
    TEST_ASSERT_EQUAL(int(Action::KeepScopeZoom), int(settings.entry(row + 1).action));

    Preferences initial, decoded;
    TEST_ASSERT_FALSE(initial.scope.keys.keepOffset);
    initial.scope.keys.automatic = ScopeKeys::Auto::Classic;
    initial.scope.keys.invertScale = true;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Choice), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(2, rows.options(row));
    TEST_ASSERT_EQUAL_UINT(0, rows.option(row));
    char name[32];
    rows.optionName(row, 0, name, sizeof name);
    TEST_ASSERT_EQUAL_STRING("Auto", name);
    rows.optionName(row, 1, name, sizeof name);
    TEST_ASSERT_EQUAL_STRING("Keep 0 V", name);
    TEST_ASSERT_FALSE(rows.choose(row, 2));
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option : {1u, 0u}) {
        TEST_ASSERT_TRUE(rows.choose(row, option));
        TEST_ASSERT_EQUAL(option != 0, rows.preferences().scope.keys.keepOffset);
        TEST_ASSERT_EQUAL_UINT(option, rows.option(row));
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_EQUAL(option != 0, std::strstr(json, "\"keep_offset\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(option != 0, decoded.scope.keys.keepOffset);
        TEST_ASSERT_TRUE(decoded.scope.keys.invertScale); // The neighbouring keys stay as they were.
        TEST_ASSERT_EQUAL(int(ScopeKeys::Auto::Classic), int(decoded.scope.keys.automatic));
        TEST_ASSERT_TRUE(decoded.scope.keys == rows.preferences().scope.keys);
    }
    // ScopeKeys::operator== sees the new field (the settings flow compares before saving).
    ScopeKeys a, b;
    b.keepOffset = true;
    TEST_ASSERT_FALSE(a == b);

    // A file from before #348 (no key) and malformed values: Auto, and the rest of the file loads.
    const char *values[] = {nullptr, "false", "\"keep\"", "1", "null", "{}", "[true]"};
    for (const char *value : values) {
        const int bytes = value
            ? std::snprintf(json, sizeof json,
                  "{\"schema\":1,\"display\":{\"brightness\":41},\"scope\":{\"keys\":{\"auto\":\"classic\","
                  "\"keep_zoom\":true,\"keep_offset\":%s}}}", value)
            : std::snprintf(json, sizeof json,
                  "{\"schema\":1,\"display\":{\"brightness\":41},\"scope\":{\"keys\":{\"auto\":\"classic\",\"keep_zoom\":true}}}");
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, size_t(bytes), decoded));
        TEST_ASSERT_FALSE(decoded.scope.keys.keepOffset);
        TEST_ASSERT_TRUE(decoded.scope.keys.keepZoom);
        TEST_ASSERT_EQUAL(int(ScopeKeys::Auto::Classic), int(decoded.scope.keys.automatic));
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
    }
    const char on[] = R"({"schema":1,"scope":{"keys":{"keep_offset":true}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(on, sizeof on - 1, decoded));
    TEST_ASSERT_TRUE(decoded.scope.keys.keepOffset);
    TEST_ASSERT_FALSE(decoded.scope.keys.keepZoom);
    TEST_ASSERT_EQUAL(int(ScopeKeys::Auto::Quick), int(decoded.scope.keys.automatic));
}

void test_bridge_toggle() {
    ui::SettingsMenu settings;
    settings.open(ui::SettingsPage::Usb, ui::SettingsAction::UsbBridge);
    const auto row = settings.selected();
    Preferences initial, decoded;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    char label[32];
    rows.name(row, label, sizeof label);
    TEST_ASSERT_EQUAL_STRING("USB-UART Bridge", label);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Toggle), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(0, rows.option(row));
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option : {1u, 0u}) {
        TEST_ASSERT_TRUE(rows.choose(row, option));
        const auto n = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_TRUE(n && PreferencesJson::parse(json, n, decoded));
        TEST_ASSERT_EQUAL(option != 0, decoded.usbBridge);
        TEST_ASSERT_EQUAL_UINT(initial.usbController, decoded.usbController);
        TEST_ASSERT_EQUAL_UINT(initial.mode, decoded.mode);
    }
}

// Issue #362: only the automatic reference square changes.
void test_power_generator_reference_setting_round_trip() {
    using Page = ui::SettingsPage;
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(Page::PowerGenerator, Action::GeneratorReference);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::GeneratorReference), int(settings.entry(row).action));
    TEST_ASSERT_TRUE(row > 0);
    TEST_ASSERT_EQUAL(int(Action::GeneratorStartup), int(settings.entry(row - 1).action));
    TEST_ASSERT_EQUAL(int(TextId::SettingsGeneratorReference), int(settings.entry(row).name));

    Preferences initial, decoded;
    TEST_ASSERT_TRUE(initial.generatorReference != 0);
    initial.generatorStartup = 1;
    initial.generatorLastOutput = 1;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Toggle), int(rows.kind(row)));
    TEST_ASSERT_EQUAL_UINT(2, rows.options(row));
    TEST_ASSERT_EQUAL_UINT(1, rows.option(row));
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option : {0u, 1u}) {
        TEST_ASSERT_TRUE(rows.choose(row, option));
        TEST_ASSERT_EQUAL(option != 0, rows.preferences().generatorReference != 0);
        TEST_ASSERT_EQUAL_UINT(option, rows.option(row));
        TEST_ASSERT_EQUAL_UINT(1, rows.preferences().generatorStartup); // The manual generator's settings stay.
        TEST_ASSERT_EQUAL_UINT(1, rows.preferences().generatorLastOutput);
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL(option != 0, decoded.generatorReference != 0);
        TEST_ASSERT_EQUAL_UINT(1, decoded.generatorStartup);
    }
    TEST_ASSERT_FALSE(rows.choose(row, 2));
}

// Backlight timeout (GitHub #436): minutes after the seconds, shown and saved as chosen.
void test_backlight_timeout_minutes_round_trip() {
    using Action = ui::SettingsAction;
    ui::SettingsMenu settings;
    settings.open(ui::SettingsPage::Power, Action::BacklightTimeout);
    const auto row = settings.selected();
    TEST_ASSERT_EQUAL(int(Action::BacklightTimeout), int(settings.entry(row).action));
    Preferences initial, decoded;
    ui::SettingsProperties rows(settings, initial, initial.scope.runMode);
    const char *names[] = {"Off", "30 s", "60 s", "120 s", "5 min", "10 min", "30 min"};
    const uint32_t seconds[] = {0, 30, 60, 120, 300, 600, 1800};
    TEST_ASSERT_EQUAL_UINT(7, rows.options(row));
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned option = 0; option < 7; ++option) {
        char name[32];
        rows.optionName(row, option, name, sizeof name);
        TEST_ASSERT_EQUAL_STRING(names[option], name);
        TEST_ASSERT_TRUE(rows.choose(row, option));
        TEST_ASSERT_EQUAL_UINT32(seconds[option], rows.preferences().idle.backlightSeconds);
        rows.value(row, name, sizeof name);
        TEST_ASSERT_EQUAL_STRING(names[option], name);
        const size_t bytes = PreferencesJson::encode(rows.preferences(), json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL_UINT32(seconds[option], decoded.idle.backlightSeconds);
    }
    TEST_ASSERT_FALSE(rows.choose(row, 7));
}

void test_thermocouple_settings_keep_the_selected_curve() {
    using dmm::ThermocoupleType;
    Preferences settings, decoded;
    settings.meter.temperature = {-450, true, dmm::JunctionSource::Manual};
    static char json[PreferencesJson::MaxBytes + 1];
    for (unsigned type = 0; type < unsigned(ThermocoupleType::Count); ++type) {
        settings.meter.temperature.type = ThermocoupleType(type);
        const size_t bytes = PreferencesJson::encode(settings, json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        const char *temperature = std::strstr(json, "\"temperature\":");
        TEST_ASSERT_NOT_NULL(temperature);
        TEST_ASSERT_EQUAL(type != unsigned(ThermocoupleType::K), std::strstr(temperature, "\"type\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_TRUE(decoded.meter.temperature == settings.meter.temperature);
    }
    const char upper[] = R"({"schema":1,"multimeter":{"temperature":{"junction_deci_c":250,"type":"B"}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(upper, sizeof upper - 1, decoded));
    TEST_ASSERT_TRUE(decoded.meter.temperature.configured());
    TEST_ASSERT_EQUAL_UINT8(unsigned(ThermocoupleType::B), unsigned(decoded.meter.temperature.type));
    for (const char *type : {"\"unknown\"", "\"b\\u0000x\"", "null", "3"}) {
        const int bytes = std::snprintf(json, sizeof json,
            "{\"schema\":1,\"display\":{\"brightness\":41},\"multimeter\":{\"temperature\":"
            "{\"junction_deci_c\":250,\"fahrenheit\":true,\"source\":\"live\",\"type\":%s}}}", type);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
        TEST_ASSERT_TRUE(decoded.meter.temperature.fahrenheit);
        TEST_ASSERT_FALSE(decoded.meter.temperature.configured());
    }
}

// GitHub #641: the RTD sensor and lead resistance are kept, absent at their defaults (a file older
// builds read as before), and a damaged one is dropped while the rest of the file still loads.
void test_rtd_settings_round_trip() {
    using dmm::TemperatureSensor;
    Preferences settings, decoded;
    static char json[PreferencesJson::MaxBytes + 1];
    settings.meter.temperature = {};
    size_t bytes = PreferencesJson::encode(settings, json, sizeof json);
    TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
    TEST_ASSERT_NULL(std::strstr(json, "\"sensor\""));
    TEST_ASSERT_NULL(std::strstr(json, "\"lead_centi_ohm\""));
    settings.meter.temperature.fahrenheit = true; // An object to write in: the defaults write none.
    constexpr const char *keys[] = {"", "\"pt100\"", "\"pt200\"", "\"pt500\"", "\"pt1000\"", "\"pt2000\""};
    for (unsigned sensor = 0; sensor < unsigned(TemperatureSensor::Count); ++sensor) {
        settings.meter.temperature.sensor = TemperatureSensor(sensor);
        settings.meter.temperature.leadCentiOhms = uint8_t(sensor * 51);
        bytes = PreferencesJson::encode(settings, json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        const char *temperature = std::strstr(json, "\"temperature\":");
        TEST_ASSERT_NOT_NULL(temperature);
        const char *key = std::strstr(temperature, "\"sensor\"");
        TEST_ASSERT_EQUAL(sensor != 0, key != nullptr);
        if (key) TEST_ASSERT_NOT_NULL(std::strstr(key, keys[sensor]));
        TEST_ASSERT_EQUAL(sensor != 0, std::strstr(temperature, "\"lead_centi_ohm\"") != nullptr);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_TRUE(decoded.meter.temperature == settings.meter.temperature);
    }
    for (const char *damage : {"\"sensor\":\"pt50\"", "\"sensor\":3", "\"lead_centi_ohm\":256", "\"lead_centi_ohm\":-1",
                               "\"lead_centi_ohm\":\"10\""}) {
        const int length = std::snprintf(json, sizeof json,
            "{\"schema\":1,\"display\":{\"brightness\":41},\"multimeter\":{\"temperature\":"
            "{\"junction_deci_c\":-120,\"fahrenheit\":true,\"type\":\"j\",%s}}}", damage);
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, length, decoded));
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
        const auto &temperature = decoded.meter.temperature;
        TEST_ASSERT_TRUE(temperature.fahrenheit);
        TEST_ASSERT_EQUAL_INT(-120, temperature.junctionDeciC);
        TEST_ASSERT_EQUAL_UINT8(unsigned(dmm::ThermocoupleType::J), unsigned(temperature.type));
        TEST_ASSERT_EQUAL_UINT8(unsigned(TemperatureSensor::Thermocouple), unsigned(temperature.sensor));
        TEST_ASSERT_EQUAL_UINT8(0, temperature.leadCentiOhms);
    }
    const char older[] = R"({"schema":1,"multimeter":{"temperature":{"junction_deci_c":250,"sensor":"pt1000","lead_centi_ohm":35}}})";
    TEST_ASSERT_TRUE(PreferencesJson::parse(older, sizeof older - 1, decoded));
    TEST_ASSERT_EQUAL_UINT8(unsigned(TemperatureSensor::Pt1000), unsigned(decoded.meter.temperature.sensor));
    TEST_ASSERT_EQUAL_UINT8(35, decoded.meter.temperature.leadCentiOhms);
}

// GitHub #608: the temperature offset is kept over its whole range, absent at 0 (a file older builds read as
// before), and a damaged one is no offset while the rest of the file still loads.
void test_temperature_offset_round_trip() {
    using dmm::TemperatureSettings;
    constexpr int Limit = TemperatureSettings::OffsetLimit;
    Preferences settings, decoded;
    static char json[PreferencesJson::MaxBytes + 1];
    settings.meter.temperature.fahrenheit = true; // An object to write in: the defaults write none.
    size_t bytes = PreferencesJson::encode(settings, json, sizeof json);
    TEST_ASSERT_NOT_NULL(std::strstr(json, "\"temperature\":"));
    TEST_ASSERT_NULL(std::strstr(json, "\"offset_deci_c\""));
    settings.meter.temperature = {};
    for (const int offset : {-Limit, -1, 1, 20, Limit}) { // The offset alone writes the object too.
        settings.meter.temperature.offsetDeciC = int8_t(offset);
        TEST_ASSERT_TRUE(settings.valid());
        bytes = PreferencesJson::encode(settings, json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_NOT_NULL(std::strstr(json, "\"offset_deci_c\""));
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_TRUE(decoded.meter.temperature == settings.meter.temperature);
    }
    settings.meter.temperature.offsetDeciC = int8_t(Limit + 1);
    TEST_ASSERT_FALSE(settings.meter.temperature.valid());
    for (const char *damage : {"101", "-101", "276", "1.5", "\"20\"", "null", "true", "{}"}) {
        const int length = std::snprintf(json, sizeof json,
            "{\"schema\":1,\"display\":{\"brightness\":41},\"multimeter\":{\"temperature\":{\"junction_deci_c\":-120,"
            "\"fahrenheit\":true,\"sensor\":\"pt100\",\"lead_centi_ohm\":35,\"offset_deci_c\":%s}}}", damage);
        TEST_ASSERT_TRUE_MESSAGE(PreferencesJson::parse(json, length, decoded), damage);
        const auto &temperature = decoded.meter.temperature;
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, temperature.offsetDeciC, damage);
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
        TEST_ASSERT_TRUE(temperature.fahrenheit && temperature.sensor == dmm::TemperatureSensor::Pt100);
        TEST_ASSERT_EQUAL_INT(-120, temperature.junctionDeciC);
        TEST_ASSERT_EQUAL_UINT8(35, temperature.leadCentiOhms);
    }
}

// Measurement > Temperature > Temp offset: its steps and text, and the line over the rows, which shows the reading
// with the offset being edited while the meter still has the one before.
void test_temperature_offset_row() {
    using Row = ui::MeterProperties;
    dmm::Result reading;
    reading.sequence = 1;
    reading.primary = {25, Quantity::Temperature, DataStatus::Ok};
    std::strcpy(reading.unit, "degC");
    dmm::TemperatureSettings settings;
    settings.offsetDeciC = 20;
    Row menu(reading);
    menu.temperature(settings);
    char text[Row::TemperatureLineBytes];
    const auto value = [&] { menu.value(Row::TemperatureOffset, text, sizeof text); return text; };
    const auto line = [&] { menu.temperatureLine(text, sizeof text); return text; };
    TEST_ASSERT_EQUAL(int(ui::PropertyKind::Number), int(menu.kind(Row::TemperatureOffset)));
    TEST_ASSERT_EQUAL_STRING("+2.0 °C", value());
    TEST_ASSERT_EQUAL_STRING("Temperature: 25.0 °C", line()); // The reading has its 2.0 in it already.
    menu.adjust(Row::TemperatureOffset, 1);
    TEST_ASSERT_EQUAL_STRING("+2.1 °C", value());
    TEST_ASSERT_EQUAL_STRING("Temperature: 25.1 °C", line());
    menu.adjust(Row::TemperatureOffset, -3 * menu.coarseStep(Row::TemperatureOffset));
    TEST_ASSERT_EQUAL_STRING("-0.9 °C", value());
    TEST_ASSERT_EQUAL_STRING("Temperature: 22.1 °C", line());
    // Readings go on under the edit.
    TEST_ASSERT_FALSE(menu.reading(reading, DataStatus::Ok, 20));
    ++reading.sequence;
    TEST_ASSERT_FALSE(menu.reading(reading, DataStatus::Ok, 20)); // The same line: nothing to draw.
    ++reading.sequence;
    reading.primary.si = 26;
    TEST_ASSERT_TRUE(menu.reading(reading, DataStatus::Ok, 20));
    TEST_ASSERT_EQUAL_STRING("Temperature: 23.1 °C", line());
    TEST_ASSERT_EQUAL_STRING("-0.9 °C", value());
    reading.primary.si = 23.1; // The edit is applied: the reading comes with it, and the line stays.
    TEST_ASSERT_FALSE(menu.reading(reading, DataStatus::Ok, -9));
    TEST_ASSERT_EQUAL_STRING("Temperature: 23.1 °C", line());
    TEST_ASSERT_TRUE(menu.choose(Row::TemperatureUnit, 1));
    TEST_ASSERT_EQUAL_STRING("Temperature: 73.6 °F", line());
    TEST_ASSERT_EQUAL_STRING("-0.9 °C", value());
    // Without an absolute temperature: the function alone.
    TEST_ASSERT_TRUE(menu.reading(reading, DataStatus::Stale, -9));
    TEST_ASSERT_EQUAL_STRING("Temperature", line());
    TEST_ASSERT_TRUE(menu.reading(reading, DataStatus::Ok, -9));
    reading.primary.status = DataStatus::Overload;
    TEST_ASSERT_TRUE(menu.reading(reading, DataStatus::Overload, -9));
    TEST_ASSERT_EQUAL_STRING("Temperature", line());
    reading.primary.status = DataStatus::Ok;
    reading.peerRelative = true;
    TEST_ASSERT_FALSE(menu.reading(reading, DataStatus::Ok, -9));
    TEST_ASSERT_EQUAL_STRING("Temperature", line());
    // The ends.
    menu.adjust(Row::TemperatureOffset, 1000);
    TEST_ASSERT_EQUAL_STRING("+10.0 °C", value());
    menu.adjust(Row::TemperatureOffset, -1000);
    TEST_ASSERT_EQUAL_STRING("-10.0 °C", value());
    menu.setNumber(Row::TemperatureOffset, 256);
    TEST_ASSERT_EQUAL_INT(100, menu.number(Row::TemperatureOffset));
    menu.setNumber(Row::TemperatureOffset, 0);
    TEST_ASSERT_EQUAL_STRING("0.0 °C", value());
}

void test_voltage_warning_settings_round_trip() {
    static char json[PreferencesJson::MaxBytes + 1];
    Preferences settings, decoded;
    // The defaults (GitHub #327: on, 60 V DC, 30 V AC, the sign only: the reading keeps its colour) are
    // not written: older builds never see the key.
    constexpr uint8_t Own = ColorValue::Inherit;
    TEST_ASSERT_TRUE(settings.meter.voltageWarning == dmm::VoltageWarning{});
    TEST_ASSERT_EQUAL_UINT8(Own, settings.meter.voltageWarningColor);
    size_t bytes = PreferencesJson::encode(settings, json, sizeof json);
    TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
    TEST_ASSERT_NULL(std::strstr(json, "\"voltage_warning\""));
    const struct { bool enabled; uint8_t dc, ac, color; } cases[] = {
        {false, 120, 50, ColorCatalog::Amber},
        {true, dmm::VoltageWarning::MinVolts, dmm::VoltageWarning::MaxVolts, Own},
        {true, 60, 30, ColorCatalog::Red}, // Only the colour differs: still written.
    };
    for (const auto &c : cases) {
        settings.meter.voltageWarning = {c.enabled, c.dc, c.ac};
        settings.meter.voltageWarningColor = c.color;
        TEST_ASSERT_TRUE(settings.valid());
        bytes = PreferencesJson::encode(settings, json, sizeof json);
        TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
        TEST_ASSERT_NOT_NULL(std::strstr(json, "\"voltage_warning\""));
        TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
        TEST_ASSERT_TRUE(decoded.meter.voltageWarning == settings.meter.voltageWarning);
        TEST_ASSERT_EQUAL_UINT8(c.color, decoded.meter.voltageWarningColor);
    }
    // A file from before #327 and malformed values: each element keeps its default alone, and the rest
    // of the file loads (an out-of-range threshold, a custom RGB the setting cannot hold, a wrong type).
    const struct { const char *value; bool enabled; uint8_t dc, ac, color; } files[] = {
        {nullptr, true, 60, 30, Own},
        {"[false,100,40,\"blue\"]", false, 100, 40, ColorCatalog::Blue},
        {"[false,9,251,\"#112233\"]", false, 60, 30, Own},
        {"[1,\"70\",33,\"red\"]", true, 60, 33, ColorCatalog::Red},
        {"[true,60,30,\"default\"]", true, 60, 30, Own},
        {"[true,60,30,\"pink\"]", true, 60, 30, Own}, // An unknown name keeps the default.
        {"[false]", false, 60, 30, Own},
        {"{\"enabled\":false}", true, 60, 30, Own},
        {"true", true, 60, 30, Own},
        {"null", true, 60, 30, Own},
    };
    for (const auto &f : files) {
        const int length = f.value
            ? std::snprintf(json, sizeof json, "{\"schema\":1,\"display\":{\"brightness\":41},\"multimeter\":{\"bar_scale_unit\":false,"
                                               "\"voltage_warning\":%s}}", f.value)
            : std::snprintf(json, sizeof json, "{\"schema\":1,\"display\":{\"brightness\":41},\"multimeter\":{\"bar_scale_unit\":false}}");
        TEST_ASSERT_TRUE_MESSAGE(PreferencesJson::parse(json, size_t(length), decoded), f.value ? f.value : "absent");
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
        TEST_ASSERT_FALSE(decoded.meter.barUnit);
        TEST_ASSERT_EQUAL_MESSAGE(f.enabled, decoded.meter.voltageWarning.enabled, f.value ? f.value : "absent");
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(f.dc, decoded.meter.voltageWarning.dcVolts, f.value ? f.value : "absent");
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(f.ac, decoded.meter.voltageWarning.acVolts, f.value ? f.value : "absent");
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(f.color, decoded.meter.voltageWarningColor, f.value ? f.value : "absent");
    }
}

// The key guide's F1-F4 held: the QC check in the DMM (GitHub #751), nothing in the generator.
void test_key_guide_function_key_holds() {
    for (unsigned l = 0; l < i18n::languageCount(); ++l) {
        i18n::select(uint8_t(l));
        for (unsigned key = 0; key < ScopeKeys::FunctionCount; ++key) {
            char guide[96];
            ui::KeyGuide::value(2 * key + 1, MeasurementMode::Multimeter, {}, guide, sizeof guide);
            TEST_ASSERT_EQUAL_STRING(tr(TextId::QcTitle), guide);
            ui::KeyGuide::value(2 * key + 1, MeasurementMode::Generator, {}, guide, sizeof guide);
            TEST_ASSERT_EQUAL_STRING(tr(TextId::NoneValue), guide);
        }
    }
    i18n::select(0);
}

// Measurement > Alerts > Diode tones (GitHub #49, ZT703S): off by default and then absent from the file; on
// round-trips; a wrong type keeps it off and the rest of the file loads.
void test_diode_tones_settings_round_trip() {
    static char json[PreferencesJson::MaxBytes + 1];
    Preferences settings, decoded;
    TEST_ASSERT_FALSE(settings.meter.diodeTones);
    size_t bytes = PreferencesJson::encode(settings, json, sizeof json);
    TEST_ASSERT_GREATER_THAN_UINT(0, bytes);
    TEST_ASSERT_NULL(std::strstr(json, "\"diode_tones\""));
    settings.meter.diodeTones = true;
    TEST_ASSERT_TRUE(settings.valid());
    bytes = PreferencesJson::encode(settings, json, sizeof json);
    TEST_ASSERT_NOT_NULL(std::strstr(json, "\"diode_tones\""));
    TEST_ASSERT_TRUE(PreferencesJson::parse(json, bytes, decoded));
    TEST_ASSERT_TRUE(decoded.meter.diodeTones);
    const struct { const char *value; bool enabled; } files[] = {{"true", true}, {"false", false}, {"1", false}, {"\"on\"", false}};
    for (const auto &f : files) {
        const int length = std::snprintf(json, sizeof json, "{\"schema\":1,\"display\":{\"brightness\":41},\"multimeter\":"
                                                            "{\"bar_scale_unit\":false,\"diode_tones\":%s}}", f.value);
        TEST_ASSERT_TRUE_MESSAGE(PreferencesJson::parse(json, size_t(length), decoded), f.value);
        TEST_ASSERT_EQUAL_UINT(41, decoded.brightness);
        TEST_ASSERT_FALSE(decoded.meter.barUnit);
        TEST_ASSERT_EQUAL_MESSAGE(f.enabled, decoded.meter.diodeTones, f.value);
    }
}

int main() {
    lv_init();
    display = lv_display_create(320, 240);
    static uint16_t buffer[320 * 40];
    lv_display_set_buffers(display, buffer, nullptr, sizeof buffer, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x0b1120), 0);
    menu = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(menu);
    lv_obj_set_pos(menu, 8, 22);
    lv_obj_set_size(menu, 304, 182);
    const auto palette = fixturePalette(); // As ApplicationView::menuFrame styles the menu box.
    lv_obj_set_style_bg_color(menu, lv_color_hex(palette.surface), 0);
    lv_obj_set_style_bg_opa(menu, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(menu, lv_color_hex(palette.frame), 0);
    lv_obj_set_style_text_color(menu, lv_color_hex(palette.text), 0);
    lv_obj_set_style_border_width(menu, 1, 0);
    lv_obj_set_scrollable(menu, false);
    UNITY_BEGIN();
    RUN_TEST(test_short_settings_path_uses_ascii_ellipsis);
    RUN_TEST(test_memory_page_accounting);
    RUN_TEST(test_every_settings_page_in_every_language);
    RUN_TEST(test_dmm_function_memory_setting_round_trip);
    RUN_TEST(test_meter_current_clamp_round_trip);
    RUN_TEST(test_meter_dbm_reference);
    RUN_TEST(test_companion_retention_round_trip);
    RUN_TEST(test_adjustment_popups_setting_round_trip);
    RUN_TEST(test_scope_keep_zoom_setting_round_trip);
    RUN_TEST(test_scope_invert_scale_keys_setting_round_trip);
    RUN_TEST(test_scope_scale_steps_setting_round_trip);
    RUN_TEST(test_scope_hold_assignments);
    RUN_TEST(test_key_guide_function_key_holds);
    RUN_TEST(test_scope_auto_offset_setting_round_trip);
    RUN_TEST(test_bridge_toggle);
    RUN_TEST(test_power_generator_reference_setting_round_trip);
    RUN_TEST(test_backlight_timeout_minutes_round_trip);
    RUN_TEST(test_thermocouple_settings_keep_the_selected_curve);
    RUN_TEST(test_rtd_settings_round_trip);
    RUN_TEST(test_temperature_offset_round_trip);
    RUN_TEST(test_temperature_offset_row);
    RUN_TEST(test_voltage_warning_settings_round_trip);
    RUN_TEST(test_diode_tones_settings_round_trip);
    return UNITY_END();
}
