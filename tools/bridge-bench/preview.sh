#!/bin/bash
# Run after pio test -e native_ui -f test_ui_settings_pages
set -eu
cd "$(dirname "$0")/../.."
obj=${1:-.pio/build/native_ui}
tmp=$(mktemp -d)
{
cat <<'CPP'
#include "openosc/ui/components/elements.hpp"
#include "openosc/ui/fonts.hpp"
#include "openosc/usb/uart_bridge.hpp"
#include "openosc/input/gestures.hpp"
#include "openosc/platform/input.hpp"
#include "openosc/instrument/mode.hpp"
#include "openosc/i18n/text.hpp"
#include "openosc/settings/tooltips.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include "openosc/ui/bridge_lines.hpp"
using namespace openosc;
namespace openosc {
namespace usb { bool bridgeFormat = true; }
struct ApplicationController {
    struct {
        bool selected = false;
        bool bridging(){return selected;}
        bool connected(){return true;}
        bool hostPresent(){return true;}
        bool clockAllows(){return true;}
        bool allowed(){return true;}
        bool cdcOpen(){return false;}
    } device, *usb_ = &device;
    struct {
        UartRx rx;
        usb::UartBridge port;
        auto *bridgeStream(){return port.valid() ? &port : nullptr;}
        bool bridgeAvailable(){return true;}

    } data_;
    struct { struct B {bool low=false,measured=true;unsigned percent=85;} b; B state(){return b;} } battery_;
    enum class Panel {None} panel_;
    enum class ModeChange {Refused, Ok};
    struct {bool settingsOpen=false;} state_;
    struct {bool usbBridge=true;} prefs_;
    struct {
        void measurement(...){}
        void notify(...){}
    } view_;
    bool dataRefresh_=false, fail=false, scope=false;
    void dropEdit(unsigned){}
    void beginScopeMenu(){}
    ModeChange selectMode(MeasurementMode, unsigned){scope=true; return ModeChange::Ok;}
    bool selectUsbBridge(bool on, unsigned){
        if (fail) return false;
        device.selected=on;
        static uint8_t bank[131072];
        if (!on) {data_.port.revoke();return true;}
        data_.rx.begin(bank);
        return data_.port.bind(data_.rx,bank,sizeof bank);
    }
CPP
sed -n '/    struct BridgeScreen {/,/    bool closeBridge/p' include/openosc/application/controller.hpp
echo '}; }'
sed -n '/^namespace openosc {/,/^} \/\/ namespace openosc/p' src/application/bridge_screen.cpp
src=test/test_ui_settings_pages/test_settings_pages.cpp
sed -n '/^lv_display_t \*display;/,/^    std::fclose(file);/p' "$src"
echo '}'
sed -n '/^int main() {/,/lv_display_set_flush_cb/p' "$src"
cat <<'CPP'
    ApplicationController a;
    auto snap = [&](const char *name) {
        if (std::getenv("FULL")) lv_obj_invalidate(a.bridgeUi_.root);
        pixelsRendered=0;
        lv_refr_now(display);
        unsigned changed=pixelsRendered;
        bmp(std::string(name)+".bmp");
        printf("%s %u pixels\n",name,changed);
        if (std::getenv("FULL")) return !std::strcmp(name,"limit") ? 0u : 1u;
        return changed;
    };
    a.openBridge(0);
    assert(!a.device.selected);
    snap("idle");
    a.bridgeKeys({Keypad::F1},1);
    assert(a.device.selected); snap("start");
    auto &d=a.data_;
    struct Driver {
        bool bridgeReady(){return true;}
        bool busy(){return false;}
        bool prepareBridge(uint8_t*,unsigned){return true;}
        bool restartTimes(uint32_t&,uint32_t&) const {return false;}
    } driver;
    for(unsigned i=0;i<24;++i){
        d.rx.fifo[i]="TEMP=24.60 C\r\nV=3.31 V\r\n"[i];
        d.port.put("READ:TEMP?\r\nREAD:VOLT?\r\n"[i]);
    }
    d.rx.received=d.rx.queued=24;
    uint8_t out[64];
    d.port.send(out,64,[](unsigned){return true;});
    for(int i=0;i<2;++i)d.port.pump(driver,[](auto&){return true;});
    a.updateBridge(300);
    snap("live");
    ++d.rx.received;
    a.updateBridge(550);
    assert(snap("counter")==2980 || std::getenv("FULL"));
    a.battery_.b.percent=27;
    a.updateBridge(800);
    assert(snap("battery")==273 || std::getenv("FULL"));
    --d.rx.received;
    a.battery_.b.percent=85;
    a.updateBridge(1050);
    snap("restored");
    a.bridgeKeys({Keypad::F2},301);
    snap("txt");
    a.bridgeKeys({Keypad::F3},302);
    assert(a.bridgeUi_.held);
    assert(snap("freeze")<9000);
    a.bridgeKeys({Keypad::F2},303); snap("heldhex");
    a.bridgeKeys({Keypad::F2},304); snap("heldtxt");
    d.rx.head=0;
    d.rx.queued=128;
    for(int i=0;i<128;++i)d.rx.fifo[i]=i%16==15?'\n':'A'+i/16;
    for(int i=0;i<2;++i)assert(d.port.send(out,64,[](unsigned){return true;}));
    d.rx.received+=128;
    a.updateBridge(602);
    assert(a.bridgeUi_.used[0]==24);
    a.bridgeKeys({Keypad::F3},603);
    assert(a.bridgeUi_.used[0]==128);
    snap("tail");
    a.bridgeKeys({Keypad::F3},604);
    snap("freeze2");
    a.bridgeKeys({Keypad::Up},605); assert(snap("up")<=20440);
    a.bridgeKeys({Keypad::Down},606); snap("down");
    a.bridgeKeys({Keypad::Down},607); assert(snap("limit")==0);
    for(int i=0;i<8;++i)a.bridgeKeys({Keypad::Up},608+i);
    assert(a.bridgeUi_.scroll==5);
    snap("hold");
    a.bridgeKeys({Keypad::F2},617);
    auto &v=a.bridgeUi_;
    assert(v.held && !v.text && v.scroll==0);
    snap("hexTail");
    for (unsigned i=0;i<13;++i) a.bridgeKeys({Keypad::Up},618);
    assert(v.scroll==13);
    snap("hexFirst");
    a.bridgeKeys({Keypad::Up},619); assert(!snap("limit"));
    a.bridgeKeys({Keypad::F2},619);
    assert(v.text && v.scroll==0); snap("txtReset");
    a.bridgeKeys({Keypad::F4},620);
    assert(!a.bridgeUi_.held && !a.bridgeUi_.used[0] && d.port.completed()==24);
    snap("empty");
    // Four wrapped lines in each direction, including non-printable bytes.
    d.rx.head=0; d.rx.queued=128;
    for(int i=0;i<128;++i) {
        d.rx.fifo[i]='A'+i/32;
        assert(d.port.put('a'+i/32));
    }
    for(int i=0;i<2;++i)assert(d.port.send(out,64,[](unsigned){return true;}));
    for(int i=0;i<4;++i)d.port.pump(driver,[](auto&){return true;});
    d.rx.received+=128;
    a.updateBridge(870); snap("both");
    a.bridgeKeys({Keypad::F3},871); snap("holdboth");
    a.bridgeKeys({Keypad::Up},872);
    assert(snap("scrollboth")==40880 || std::getenv("FULL"));
    a.bridgeKeys({Keypad::F2},873);
    snap("hexBoth");
    for (unsigned n : {0u,1u,7u,8u,9u,23u,24u,25u,31u,32u,127u,128u}) {
        v.used[0]=n; v.used[1]=n>24 ? 24 : n;
        for(unsigned j=0;j<n;++j) v.bytes[0][j]=j;
        v.scroll=0;
        lv_obj_invalidate(v.root);
        auto name=std::string("size")+std::to_string(n);
        snap(name.c_str());
        const unsigned limit=n<=24 ? 0 : (n-24+7)/8;
        for(unsigned j=0;j<limit;++j) {
            a.bridgeKeys({Keypad::Up},874);
            assert(v.scroll==j+1);
            auto frame=(name+"up"+std::to_string(j+1));
            auto area=snap(frame.c_str());
            assert(area && area<=20440);
        }
        a.bridgeKeys({Keypad::Up},875);
        assert(v.scroll==limit && !snap("limit"));
    }
    for(unsigned i=0;i<9;++i) a.bridgeKeys({Keypad::Down},876);
    assert(v.scroll==4); snap("hexMiddle");
    a.bridgeKeys({Keypad::F2},877);
    assert(v.text && !v.scroll);
    for(unsigned i=0;i<2;++i){
        v.used[i]=128;
        for(unsigned j=0;j<128;++j)v.bytes[i][j]='\n';
    }
    snap("maxRows");
    for(unsigned j=0;j<125;++j)a.bridgeKeys({Keypad::Up},878);
    assert(v.scroll==125);
    snap("firstRows");
    a.bridgeKeys({Keypad::F3},879);
    assert(!v.held && !v.scroll); snap("resume");
    a.bridgeKeys({Keypad::F3},880);
    v.used[0]=128; v.used[1]=96;
    v.total[0]=361; v.total[1]=96;
    for(int i=0;i<8;++i) {
        char buf[24];
        assert(std::snprintf(buf,sizeof buf,"%02d T%d=+%d.%02d C\r\n",i+1,i+1,22+(i+1)*35/100,(i+1)*35%100)==16);
        std::memcpy(v.bytes[0]+16*i,buf,16);
        if(i<2)continue;
        assert(std::snprintf(buf,sizeof buf,"%02d READ:TEMP%d?\r\n",i+1,i+1)==16);
        std::memcpy(v.bytes[1]+16*(i-2),buf,16);
    }
    lv_obj_invalidate(v.root); snap("dialog");
    for(int j=0;j<2;++j)a.bridgeKeys({0,0,Keypad::Up},881);
    assert(v.scroll==2); snap("txtHistory");
    a.bridgeKeys({Keypad::F2},882); snap("hexDialog");
    for(int j=0;j<5;++j)a.bridgeKeys({0,0,Keypad::Up},883);
    a.bridgeKeys({0,0,Keypad::Down},884);
    assert(v.scroll==4); snap("hexHistory");
    a.bridgeKeys({Keypad::F3},885);
    assert(!v.held && !v.scroll); snap("hexResume");
    a.bridgeKeys({Keypad::F4},886); snap("empty2");
    d.rx.framing=2;
    a.updateBridge(1200);
    snap("clear");
    a.bridgeKeys({Keypad::F1},910);
    assert(!a.device.selected);
    snap("stop");
    a.bridgeKeys({Keypad::Right},911);
    snap("back");
    a.bridgeKeys({Keypad::F1},913);
    a.fail=true;
    a.bridgeKeys({Keypad::Mode},303);
    assert(a.bridgeUi_.root && !a.scope);
    a.fail=false;
    a.bridgeKeys({Keypad::Mode},304);
    assert(!a.bridgeUi_.root && a.scope && !a.device.selected);
    a.openBridge(305);
    a.bridgeKeys({0,Keypad::Mode},306);
    assert(!a.bridgeUi_.root);
}
CPP
} > "$tmp/ui.cpp"
echo "$tmp"
sed -i -e 's/uint16_t pixels\[/unsigned pixelsRendered=0; uint16_t pixels[/' -e 's/buffer\[320 \* 40\]/buffer[320 * 240], second[320 * 240]/' -e 's/buffer, nullptr, sizeof buffer, LV_DISPLAY_RENDER_MODE_PARTIAL/buffer, second, sizeof buffer, LV_DISPLAY_RENDER_MODE_DIRECT/' -e 's/pixels\[y \* 320 + x\] = \*source++;/pixels[y * 320 + x] = source[y*320+x], ++pixelsRendered;/' "$tmp/ui.cpp"
sed -i '/lv_display_flush_ready(d);/i\    if(lv_display_flush_is_last(d)) std::memcpy(pixels,source,sizeof pixels);' "$tmp/ui.cpp"
gcc -std=gnu11 -DOPENOSC_BOARD=703 -DLV_CONF_INCLUDE_SIMPLE -Itest/support -Iinclude -Ivendor/lvgl -c vendor/lvgl/src/core/lv_refr.c -o "$tmp/refresh.o"
g++ -std=gnu++17 -DOPENOSC_BOARD=703 -DOPENOSC_BRIDGE_CHAIN -DOPENOSC_TEXT_DIAGNOSTICS -DLV_CONF_INCLUDE_SIMPLE -Itest/support -Iinclude -Ivendor/lvgl -Ivendor/arduinojson/src "$tmp/ui.cpp" "$tmp/refresh.o" $(find "$obj/src" -name '*.o') "$obj"/lib*/liblvgl.a -o "$tmp/ui"
cd "$tmp"
mkdir reference
(cd reference && FULL=1 ../ui >full.log)
env -u FULL ./ui
for file in *.bmp; do cmp "$file" "reference/$file"; done
cmp stop.bmp back.bmp
echo "All frames matched"
echo "$tmp"
