#if OPENOSC_BOARD == 703
#include "openosc/application/controller.hpp"
#include "openosc/platform/input.hpp"
#include "openosc/ui/components/elements.hpp"
#include "openosc/usb/instrument_usb.hpp"
#include "openosc/usb/instrument_class.hpp"
#include <cstdio>
#include "openosc/ui/bridge_lines.hpp"
#include "openosc/ui/fonts.hpp"
#include "openosc/i18n/text.hpp"

namespace openosc {
using ui::Elements;
#ifndef OPENOSC_BRIDGE_DIAG
namespace {
constexpr uint32_t background = 0x080f1e, white = 0xe6edf8, muted = 0x92a3bb, edge = 0x21354a;
constexpr uint32_t green = 0x22c766, amber = 0xffbc42, blue = 0x25d4ff, red = 0xff5757;
// Offsets count rows back from the newest row of each frozen direction.
struct HistoryWindow {
    static constexpr unsigned Rows = ui::BridgeLines::Rows;
    unsigned count, first;
    unsigned limit() const { return count > Rows ? count - Rows : 0; }
    HistoryWindow(unsigned lines, unsigned scroll) : count(lines), first(0) {
        if (scroll < limit()) first = limit() - scroll;
    }
    static unsigned hexRows(unsigned bytes) { return (bytes + 7) / 8; }
    static unsigned available(bool text, const uint8_t *data, unsigned n) {
        return HistoryWindow(text ? ui::BridgeLines(data,n).count : hexRows(n),0).limit();
    }
};

struct Painter {
    lv_layer_t *layer;
    bool visible(int x, int y, int w, int h) const {
        const auto &clip = layer->_clip_area;
        return w > 0 && x <= clip.x2 && x+w > clip.x1 && y <= clip.y2 && y+h > clip.y1;
    }
    void box(int x, int y, int w, int h, uint32_t color) {
        if (!visible(x,y,w,h)) return;
        lv_draw_rect_dsc_t rect;
        lv_draw_rect_dsc_init(&rect);
        rect.bg_color = lv_color_hex(color);
        lv_area_t area{x,y,x+w-1,y+h-1};
        lv_draw_rect(layer, &rect, &area);
    }
    void text(int x, int y, const char *value, uint32_t color = white,
              const lv_font_t &font = openosc_ui_12, int width = 0) {
        if (!*value || !visible(x,y,width ? width : 320-x,font.line_height)) return;
        lv_draw_label_dsc_t label;
        lv_draw_label_dsc_init(&label);
        label.font = &font;
        label.text = value;
        label.text_local = true;
        label.color = lv_color_hex(color);
        if (width) label.align = LV_TEXT_ALIGN_RIGHT;
        lv_area_t area{x,y,x+(width ? width : 320-x)-1,y+font.line_height-1};
        lv_draw_label(layer, &label, &area);
    }
    static char printable(uint8_t ch) { return ch >= 32 && ch < 127 ? char(ch) : '.'; }
    void position(int y, HistoryWindow window, uint32_t color) {
        if (!window.count) return;
        char range[16];
        const unsigned shown = window.count - window.limit();
        std::snprintf(range,sizeof range,"%u-%u/%u",window.first+1,window.first+shown,window.count);
        text(125,y+2,range,white,openosc_mono_12);
        if (!window.limit()) return;
        constexpr unsigned track = 51;
        unsigned thumb = track * shown / window.count;
        if (thumb < 4) thumb = 4;
        const unsigned offset = (track-thumb)*window.first/window.limit();
        box(312,y+23,2,track,edge);
        box(311,y+23+offset,3,thumb,color);
    }
    void hex(int y, const uint8_t *data, unsigned n, uint32_t color, unsigned scroll, bool held) {
        constexpr char digits[] = "0123456789ABCDEF";
        box(227,y+24,1,50,edge);
        // Preserve the LIVE tail exactly. Only the oldest row can be short
        // when there are more than 24 bytes in the snapshot.
        const HistoryWindow window(HistoryWindow::hexRows(n),scroll);
        if (held) position(y,window,color);
        const unsigned head = window.limit() ? window.count*8-n : 0;
        for (unsigned row=0; row<window.Rows && window.first+row<window.count; ++row) {
            const unsigned index = window.first+row;
            const unsigned k = index ? index*8-head : 0;
            const unsigned end = (index+1)*8-head;
            const int top = y+21+18*int(row);
            char ascii[9]{};
            for (unsigned j=0; k+j<end && k+j<n; ++j) {
                const auto ch = data[k+j];
                char pair[]{digits[ch>>4], digits[ch&15], 0};
                text(10+26*j+(j>=4 ? 5 : 0),top,pair,ch<32 || ch>=127 ? muted : white,openosc_mono_14);
                ascii[j] = printable(ch);
            }
            text(239,top,ascii,color,openosc_mono_14);
        }
    }
    void terminal(int y, const uint8_t *data, unsigned n, uint32_t color, unsigned scroll, bool tx, bool held) {
        const ui::BridgeLines lines(data,n);
        const HistoryWindow window(lines.count,scroll);
        if (held) position(y,window,color);
        const unsigned start = window.first;
        for (unsigned i=0; i<lines.Rows && start+i<lines.count; ++i) {
            const auto row = lines.line[start+i];
            char buf[ui::BridgeLines::Columns+1]{};
            for (unsigned j=0; j<row.length; ++j) buf[j]=printable(data[row.start+j]);
            const int top = y+21+18*int(i);
            text(10,top,tx ? ">" : "<",color,openosc_mono_14);
            text(28,top,buf,white,openosc_mono_14);
            if (row.terminated) {
                lv_point_t size{};
                lv_text_get_size(&size,buf,&openosc_mono_14,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
                const int x = 33 + size.x;
                box(x,top+11,8,1,muted);
                box(x+7,top+6,1,5,muted);
                box(x+1,top+10,1,3,muted);
                box(x+2,top+9,1,5,muted);
            }
        }
    }
};
} // namespace

#ifdef OPENOSC_BRIDGE_UI_DIAG
extern "C" void openosc_bridge_timing(unsigned phase) {
    auto &m = ui::bridgeTiming;
    if (!m.active) return;
    const auto now = ui::bridgeCycles();
    if (phase == 0) m.syncBegin(now);
    else if (phase == 1) m.syncEnd(now);
    else m.drawEnd(now);
}

static void drawReport(Painter &p) {
    const auto &m = ui::bridgeTiming;
    const auto &key = m.peak[ui::BridgeTiming::Key];
    const auto &next = m.peak[ui::BridgeTiming::Next];
    const auto &other = m.peak[ui::BridgeTiming::Other];
    char line[64];
    auto row = [&](int y, uint32_t color, const char *format, auto... args) {
        std::snprintf(line,sizeof line,format,args...);
        p.text(6,y,line,color,openosc_mono_12);
    };
    p.text(6,2,"Bridge UI3   STOP   200 MHz   maxima (us)",blue,openosc_mono_12);
    row(21,muted,"%-9s%10s%10s%10s","Phase","Key","Next","Other");
    row(38,white,"Frames   %10u%10u%10u",key.frames,next.frames,other.frames);
    auto metric = [&](int y, const char *name, unsigned ui::BridgeTiming::Peaks::*field) {
        row(y,white,"%-9s%10u%10u%10u",name,(key.*field)/200,(next.*field)/200,(other.*field)/200);
    };
    metric(55,"Render",&ui::BridgeTiming::Peaks::render);
    metric(72,"Sync",&ui::BridgeTiming::Peaks::sync);
    metric(89,"Draw",&ui::BridgeTiming::Peaks::draw);
    metric(106,"RX gap",&ui::BridgeTiming::Peaks::rx);
    metric(123,"USB gap",&ui::BridgeTiming::Peaks::usb);
    row(141,amber,"Keys %u  Key max %u  DMA %u",m.keys,m.keyMax/200,m.dma);
    row(158,m.noReady ? red : white,"RX Q max %u   NoReady %u",m.rxMax,m.noReady);
    row(175,white,"RX %u   TX %u",m.received,m.completed);
    row(192,(m.framing || m.overflow || m.lost || m.fault) ? red : green,
        "FE %u  OV %u  GAP %u  Fault %u",m.framing,m.overflow,m.lost,m.fault);
    row(209,(m.dropped || m.uncertain) ? red : green,"Drop %u   Uncertain %u",m.dropped,m.uncertain);
    p.text(6,225,"RIGHT Back     F1 Start",muted,openosc_mono_12);
}
#endif

void ApplicationController::BridgeScreen::invalidate(int left, int top, int right, int bottom) {
    const lv_area_t area{left,top,right,bottom};
    lv_obj_invalidate_area(root,&area);
    dirty = true;
}

void ApplicationController::BridgeScreen::draw(lv_event_t *event) {
    auto &v = *static_cast<BridgeScreen *>(lv_event_get_user_data(event));
    Painter p{lv_event_get_layer(event)};
#ifdef OPENOSC_BRIDGE_UI_DIAG
    if (v.report) { drawReport(p); return; }
#endif
    p.box(2,1,36,19,!v.active ? edge : v.held ? amber : green);
    p.text(5,2,!v.active ? "OFF" : v.held ? "HOLD" : "LIVE",v.active ? background : white);
    p.text(43,2,"USB-UART");
    p.text(117,2,"115200 8N1",white,openosc_mono_12);
    p.text(206,2,v.text ? "TXT" : "HEX",blue,openosc_mono_12);
    p.text(246,2,"GEN",muted);
    p.box(274,8,5,5,v.link ? green : v.active ? red : muted);
    p.box(298,5,18,11,muted);
    p.box(316,8,2,5,muted);
    p.box(299,6,16,9,background);
    p.box(300,7,v.charge*14/100,7,v.low ? red : green);
    for (unsigned i=0; i<2; ++i) {
        const int y=24+82*i;
        if (y > p.layer->_clip_area.y2 || y+80 <= p.layer->_clip_area.y1) continue;
        const auto color=i ? blue : amber;
        p.box(3,y,314,20,i ? 0x0b2739 : 0x29241e);
        p.box(3,y,30,20,color);
        p.text(10,y+1,i ? "TX" : "RX",background,openosc_mono_14);
        p.text(42,y+2,i ? "USB" : "CH1",color,openosc_mono_12);
        p.box(71,y+10,13,1,color);
        for (int j=1; j<=4; ++j) {
            p.box(84-j,y+10-j,1,1,color);
            p.box(84-j,y+10+j,1,1,color);
        }
        p.text(92,y+2,i ? "GEN" : "USB",color,openosc_mono_12);
        if (!v.link) {
            p.text(10,y+25,i ? "START drives idle HIGH" : "Probe x10    DC    1 V/div",white,openosc_mono_14);
            p.text(10,y+47,i ? "Check GEN voltage before wiring" : "Threshold 1.65 V",i ? amber : muted);
            continue;
        }
        char number[20];
        std::snprintf(number,sizeof number,"%u B",v.total[i]);
        p.text(160,y+2,number,color,openosc_mono_12,149);
        if (!p.visible(3,y+20,314,60) && !(v.held && p.visible(125,y,80,20))) continue;
        if (v.text) p.terminal(y,v.bytes[i],v.used[i],color,v.scroll,i,v.held);
        else p.hex(y,v.bytes[i],v.used[i],color,v.scroll,v.held);
    }
    p.box(3,187,314,1,edge);
    if (v.message) p.text(7,189,v.message,v.warn ? amber : muted);
    else {
        p.text(7,189,"CH1  x10   1.65 V",muted);
        p.text(143,189,v.held ? "Up/Down scroll" : "USB connected",muted);
    }
    if (v.link) {
        char err[16];
        if (v.errors>99999) std::strcpy(err,"ERR 99999+");
        else std::snprintf(err,sizeof err,"ERR %u",v.errors);
        p.text(234,189,err,v.errors ? red : green,openosc_mono_12,77);
    }
    const char *names[]{"Bridge","View","Display","History"};
    const char *keys[]{v.active ? "Stop" : "Start",v.text ? "TXT" : "HEX",v.held ? "Live" : "Hold","Clear"};
    for (int i=0; i<4; ++i) {
        const int x=2+80*i;
        if (!p.visible(x,208,76,32)) continue;
        p.box(x,208,76,32,i==1 ? blue : edge);
        p.box(x+1,209,74,30,0x102031);
        p.text(x+5,208,names[i],muted);
        p.text(x+5,223,keys[i],i==1 ? blue : i>1 && !v.link ? muted : white);
    }
}
#endif


void ApplicationController::openBridge(uint32_t now) {
    if (!usb_) return;
    dropEdit(now);
    if (!prefs_.usbBridge) return;
    panel_ = Panel::None;
    state_.settingsOpen = false;
    beginScopeMenu();
    view_.measurement(state_);
    auto &v = bridgeUi_;
    v.root = lv_obj_create(lv_layer_top());
    lv_obj_move_to_index(v.root, 0); // Keep the power overlay above the bridge.
    lv_obj_remove_style_all(v.root);
    lv_obj_set_style_base_dir(v.root, LV_BASE_DIR_LTR, 0);
    lv_obj_set_size(v.root, 320, 240);
    lv_obj_set_scrollable(v.root, false);
    lv_obj_set_style_bg_opa(v.root, LV_OPA_COVER, 0);
#ifndef OPENOSC_BRIDGE_DIAG
    lv_obj_set_style_bg_color(v.root, lv_color_hex(background), 0);
    lv_obj_add_event_cb(v.root, BridgeScreen::draw, LV_EVENT_DRAW_MAIN, &v);
#else
    lv_obj_set_style_bg_color(v.root, lv_color_hex(0x101820), 0);
    auto label = [&](int y, uint32_t color, const char *value = "") {
        auto *l = Elements::label(v.root, value, 8, y);
        Elements::textColor(l, color);
        lv_obj_set_style_text_font(l, &openosc_mono_12, 0);
        lv_obj_set_width(l, 304);
        return l;
    };
    label(5, 0xffffff, "USB-UART Bridge              115200 8N1");
    v.status = label(25, 0xb8dfbd);
    v.rows[0] = label(48, 0xffd756);
    v.rows[1] = label(119, 0x56deff);
    v.errors = label(191, 0xffae84);
    v.keys = label(217, 0xffffff);
#endif
    v.refreshed = now - 250;
    updateBridge(now);
}

bool ApplicationController::closeBridge(uint32_t now) {
    if (!selectUsbBridge(false, now)) {
        bridgeUi_.refused = true;
        bridgeUi_.refreshed = now - 250;
        return false;
    }
    lv_obj_delete(bridgeUi_.root);
    bridgeUi_ = {};
    dataRefresh_ = true;
    return true;
}

void ApplicationController::bridgeKeys(const KeyEvents &events, uint32_t now) {
    auto &v = bridgeUi_;
    const auto tap = events.shortPress;
    if ((tap | events.longPress) & Keypad::Mode) {
        if (!closeBridge(now)) return;
        if ((tap & Keypad::Mode) && selectMode(MeasurementMode::Oscilloscope, now) == ModeChange::Refused)
            view_.notify(Tooltip::Critical, tr(TextId::MsgCannotSwitchMeasurementHardware), now);
        return;
    }
#ifdef OPENOSC_BRIDGE_DIAG
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
    if (!usb_->bridging() && !v.hideReport && !v.refused && (tap & Keypad::F3) &&
        data_.bridgeStats().ready) {
        v.irqPage = !v.irqPage;
        v.refreshed = now - 250;
        updateBridge(now);
        return;
    }
    if (tap & (Keypad::F1 | Keypad::Right | Keypad::Left)) v.irqPage = false;
#endif
    if (!usb_->bridging() && (tap & (Keypad::Right | Keypad::Left))) {
        if (tap & Keypad::Right) { v.frozen = !v.frozen; v.hideReport = true; }
        else v.hideReport = !v.hideReport;
        v.refreshed = now - 250;
        updateBridge(now);
        return;
    }
    if (usb_->bridging() && v.frozen && !(tap & Keypad::F1)) return;
#endif
#ifndef OPENOSC_BRIDGE_DIAG
    const bool wasText = v.text, wasHeld = v.held;
    const unsigned previousScroll = v.scroll;
    v.dirty = false;
#ifdef OPENOSC_BRIDGE_UI_DIAG
    if (!usb_->bridging() && ui::bridgeTiming.ready && (tap & Keypad::Right)) {
        v.report = !v.report;
        lv_obj_invalidate(v.root);
        return;
    }
    if (v.report) {
        if (!(tap & Keypad::F1)) return;
        v.report = false;
        lv_obj_invalidate(v.root);
    }
    const auto started = ui::bridgeCycles();
#endif
#endif
    if (tap & Keypad::F1) {
        v.refused = !selectUsbBridge(!usb_->bridging(), now);
        v.held = false;
#ifdef OPENOSC_BRIDGE_DIAG
        v.hideReport = v.refused;
        if (!v.refused && usb_->bridging()) data_.bridgeStats().frozen = v.frozen;
#endif
    } else if (tap & Keypad::F2) v.text = !v.text;
    else if (tap & Keypad::F3) v.held = !v.held && usb_->bridging();
    else if (tap & Keypad::F4) {
        if (auto *port = data_.bridgeStream()) port->clearHistory();
        v.held = false;
    }
#ifndef OPENOSC_BRIDGE_DIAG
    else if (v.held && ((tap | events.repeat) & (Keypad::Up | Keypad::Down))) {
        if ((tap | events.repeat) & Keypad::Up) {
            if (v.scroll < 128) ++v.scroll;
        } else if (v.scroll) --v.scroll;
    }
#endif
    else return;
#ifndef OPENOSC_BRIDGE_DIAG
    if (!v.held || wasText != v.text) v.scroll = 0;
#endif
    v.refreshed = now - 250;
    updateBridge(now); // Clamp scroll and take a single snapshot before deciding which rows changed.
#ifndef OPENOSC_BRIDGE_DIAG
    if (wasText != v.text) {
        v.invalidate(202,0,242,20);
        v.invalidate(82,208,157,239);
    }
    if (wasHeld != v.held) {
        v.invalidate(0,0,40,20);
        v.invalidate(162,208,237,239);
    }
    if (!v.message && wasHeld != v.held) v.invalidate(140,188,233,206);
    if (v.link && (wasHeld != v.held || wasText != v.text || previousScroll != v.scroll)) {
        for (unsigned i=0; i<2; ++i) {
            if (wasHeld == v.held && wasText == v.text) {
                const unsigned limit = HistoryWindow::available(v.text,v.bytes[i],v.used[i]);
                if (previousScroll >= limit && v.scroll >= limit) continue;
            }
            const int y = 24 + 82*i;
            if (wasHeld || v.held) v.invalidate(125,y,204,y+19);
            if (wasText != v.text || previousScroll != v.scroll)
                v.invalidate(3,y+20,316,y+79);
            else
                v.invalidate(311,y+23,313,y+73);
        }
    }
#ifdef OPENOSC_BRIDGE_UI_DIAG
    if (!(tap & Keypad::F1)) ui::bridgeTiming.key(ui::bridgeCycles()-started,v.dirty);
#endif
#endif
}

void ApplicationController::updateBridge(uint32_t now) {
    auto &v = bridgeUi_;
    if (now - v.refreshed < 250) return;
    v.refreshed = now;
    const bool selected = usb_->bridging();
    auto *port = selected ? data_.bridgeStream() : nullptr;
#ifdef OPENOSC_BRIDGE_DIAG
    auto &s = data_.bridgeStats();
    if (selected && port && v.frozen && !v.refused) {
        if (s.updates) return;
        ++s.updates;
        Elements::setText(v.status, "C0 STATIC / GEN active");
        Elements::setText(v.rows[0], "CH1 RX    Capture enabled");
        Elements::setText(v.rows[1], "GEN TX    USB status not refreshed");
        Elements::setText(v.errors, "Statistics after STOP");
        Elements::setText(v.keys, "F1 STOP");
        return;
    }
    if (port) ++s.updates;
    if (s.ready && !v.hideReport && !v.refused && !port) {
        char report[192];
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
        if (v.irqPage && !selected) {
            const auto &q = s.irq;
            std::snprintf(report, sizeof report, "%s  BDMA IRQ   cycles @ 200 MHz",
                          s.frozen ? "C0" : "UI");
            Elements::setText(v.status, report);
            std::snprintf(report, sizeof report,
                          "IRQ count %u   Avg %u\nClean %u   Max %u\nNested %u   Max %u\nUnknown %u   All max %u",
                          unsigned(q.count), q.average(), unsigned(q.clean), unsigned(q.cleanMax), unsigned(q.nested), unsigned(q.nestedMax),
                          unsigned(q.unknown), s.irqMax);
            Elements::setText(v.rows[0], report);
            std::snprintf(report, sizeof report,
                          "IRQ >5us %u\nClean %u   Nested %u\nSysTick max %u\nTick at nested peak %u",
                          unsigned(q.slow), unsigned(q.slowClean), unsigned(q.slowNested), unsigned(q.tickMax), unsigned(q.tickAtPeak));
            Elements::setText(v.rows[1], report);
            Elements::setText(v.errors, "5 us = 1000 cycles");
            Elements::setText(v.keys, "F1 START  F3 STATS  LEFT info");
            return;
        }
#endif
        std::snprintf(report, sizeof report, "%s  DMA peak %u us  %s",
                      s.frozen ? "C0" : "UI", s.peak, selected ? "LINK LOST" : "STOP");
        Elements::setText(v.status, report);
#ifdef OPENOSC_BRIDGE_CHAIN
        std::snprintf(report, sizeof report,
                      "RX %u Q %u max %u\nFE %u OV %u fault %u GAP %u\nFlush %u Upd %u IdleTX %u\nChain %u NoReady %u",
                      s.received, s.queued, s.rxMax, s.framing, s.overflow, s.fault, s.lost,
                      s.flushed, s.updates, s.idleStarts, s.chained, s.starved);
        Elements::setText(v.rows[0], report);
        std::snprintf(report, sizeof report,
                      "TX %u Q %u max %u\nFlight %u Drop %u Uncertain %u\nN %u >7ms %u TXerr %u\nIRQ %u cyc Render %u us",
                      s.completed, s.pending, s.txMax, s.flight, s.dropped, s.uncertain,
                      s.samples, s.longRestarts, s.txError, s.irqMax, s.maxCycles / 200);
        Elements::setText(v.rows[1], report);
        std::snprintf(report, sizeof report, "TX max %u.%03u us  Draw %u",
                      s.restartMax / 200, (s.restartMax % 200) * 5, s.renders);
#else
        std::snprintf(report, sizeof report,
                      "RX %u   Q %u  max %u\nFE %u  OV %u  fault %u\nGAP %u   flushed %u\nUpdates %u  IdleTX %u",
                      s.received, s.queued, s.rxMax, s.framing, s.overflow, s.fault, s.lost, s.flushed, s.updates, s.idleStarts);
        Elements::setText(v.rows[0], report);
        std::snprintf(report, sizeof report,
                      "TX %u   Q %u  max %u\nFlight %u   dropped %u\nUncertain %u  Render %u\nN %u  >7ms %u  miss %u",
                      s.completed, s.pending, s.txMax, s.flight, s.dropped, s.uncertain, s.renders,
                      s.samples, s.longRestarts, s.missed);
        Elements::setText(v.rows[1], report);
        std::snprintf(report, sizeof report, "TX max %u us  Render %u us",
                      s.restartMax / 200, s.maxCycles / 200);
#endif
        Elements::setText(v.errors, report);
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
        Elements::setText(v.keys, selected ? "F1 STOP" : "F1 START F3 IRQ LEFT info RIGHT UI");
#else
        Elements::setText(v.keys, selected ? "F1 STOP" : "F1 START    LEFT info    RIGHT UI");
#endif
        return;
    }
#endif
    const char *status = selected ?
        (v.refused ? "Release failed - retry STOP" :
         !port ? "Link stopped - press STOP" :
         !usb_->connected() || !usb_->hostPresent() ? "GEN active / waiting for USB" :
         !usb::bridgeFormat ? "Set terminal to 115200 8N1" :
         v.held ? "HOLD / USB and GEN active" : "USB connected / GEN active") :
        !usb_->clockAllows() ? "USB requires 200 MHz" :
        !usb_->allowed() ? "Enable USB controller" :
        usb_->cdcOpen() ? "Close serial port before START" :
        !data_.bridgeAvailable() ? "Busy - check GEN, HOLD, logging" :
        v.refused ? "Start failed - check USB / GEN" : "Stopped / MODE exits";
#ifndef OPENOSC_BRIDGE_DIAG
    static_assert(ui::BridgeLines::Capacity == usb::UartBridge::History &&
                  sizeof v.bytes[0] == usb::UartBridge::History);
    const bool live = port && !v.refused && usb_->connected() && usb_->hostPresent() && usb::bridgeFormat;
    const auto *message = live ? nullptr : status;
    const auto &battery = battery_.state();
    const unsigned charge = battery.measured ? battery.percent : 0;
    const auto &rx = data_.rx;
    const unsigned errors = port ? rx.framing + rx.overflow + rx.lostSamples + rx.fault +
                                   port->dropped() + port->uncertain() : 0;
    const bool changed = v.active != selected || v.link != bool(port);
    if (!changed) {
        if (v.message != message || v.warn != (selected || v.refused) || v.errors != errors)
            v.invalidate(3,188,316,206);
        if (v.charge != charge || v.low != battery.low) v.invalidate(298,4,318,16);
    }
    v.active = selected;
    v.link = port != nullptr;
    v.message = message;
    v.warn = selected || v.refused;
    v.charge = charge;
    v.low = battery.low;
    v.errors = errors;
    if (port && !v.held) {
        for (unsigned i=0; i<2; ++i) {
            uint8_t snapshot[usb::UartBridge::History];
            const unsigned size = port->history(i,snapshot);
            const unsigned total = i ? port->completed() : rx.received;
            const int y = 24 + 82*i;
            if (v.total[i] != total) {
                v.total[i] = total;
                if (!changed) v.invalidate(160,y,308,y+19);
            }
            if (v.used[i]==size && !std::memcmp(v.bytes[i],snapshot,size)) continue;
            std::memcpy(v.bytes[i],snapshot,size);
            v.used[i] = size;
            if (!changed) v.invalidate(3,y+20,316,y+79);
        }
    } else if (port && v.held && v.scroll) {
        unsigned limit = 0;
        for (unsigned i=0; i<2; ++i) {
            const auto available = HistoryWindow::available(v.text,v.bytes[i],v.used[i]);
            if (available > limit) limit = available;
        }
        if (v.scroll > limit) v.scroll = limit;
    }
    if (changed) lv_obj_invalidate(v.root);
#else
    Elements::setText(v.status, status);
    char line[160];
    std::snprintf(line, sizeof line, "F1 %s    F2 %s    F3 %s    F4 CLR",
                  selected ? "STOP" : "START", v.text ? "HEX" : "TXT", v.held ? "LIVE" : "HOLD");
    Elements::setText(v.keys, line);
    if (!port) {
        Elements::setText(v.rows[0], "CH1   RX  >  USB\nProbe x10   DC   1 V/div\nThreshold 1.65 V");
        Elements::setText(v.rows[1], "GEN   TX  <  USB\nSTART drives idle HIGH\nDAC full scale / uncalibrated");
#ifdef OPENOSC_BRIDGE_DIAG
        if (!selected) Elements::setText(v.keys, v.frozen ? "F1 START   C0 STATIC   RIGHT change" :
                                                        "F1 START   UI LIVE     RIGHT change");
#endif
        Elements::setText(v.errors, selected ? "Release bridge with STOP" : "Check output voltage before wiring");
        return;
    }
    const auto &rx = data_.rx;
    std::snprintf(line, sizeof line, "FE %u   OV %u   GAP %u   TX? %u", rx.framing, rx.overflow,
                  rx.lostSamples, port->dropped() + port->uncertain());
    Elements::setText(v.errors, line);
    if (v.held) return;
    for (unsigned tx = 0; tx < 2; ++tx) {
        uint8_t bytes[usb::UartBridge::History];
        const unsigned size = port->history(tx, bytes);
        const unsigned n = size > 24 ? 24 : size;
        if (size > n) std::memmove(bytes, bytes + size - n, n);
        std::snprintf(line, sizeof line, "%s    %u B    Q %u", tx ? "GEN TX" : "CH1 RX",
                      tx ? port->completed() : rx.received, tx ? port->pending() : rx.queued);
        char *p = line + std::strlen(line);
        constexpr char hex[] = "0123456789ABCDEF";
        for (unsigned i = 0; i < n; i += 8) {
            *p++ = '\n';
            if (!v.text) for (unsigned j = i; j < i + 8; ++j) {
                if (j >= n) { std::memset(p, ' ', 3); p += 3; continue; }
                *p++ = hex[bytes[j] >> 4];
                *p++ = hex[bytes[j] & 15];
                *p++ = ' ';
            }
            if (!v.text) { *p++ = ' '; *p++ = '|'; *p++ = ' '; }
            for (unsigned j = i; j < n && j < i + 8; ++j)
                *p++ = bytes[j] >= 32 && bytes[j] < 127 ? bytes[j] : '.';
        }
        *p = 0;
        Elements::setText(v.rows[tx], line);
    }
#endif
}
} // namespace openosc
#endif
