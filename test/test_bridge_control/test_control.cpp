#include "openosc/bridge_rate.hpp"
#include "openosc/usb/bridge_debug.hpp"
#include <unity.h>
#include <cstring>
#include <initializer_list>
#include "openosc/usb/bridge_coding.hpp"
using namespace openosc;
using usb::BridgeDebug;
void setUp() {}
void tearDown() {}
constexpr unsigned clockHz = 200000000;
void frame_menu() {
    BridgeRate r;
    r.open();
    r.editFrame();
    r.changeField(1);
    r.step(1); r.changeField(1);
    r.step(1); r.changeField(1);
    TEST_ASSERT_EQUAL_STRING("7E2",r.draft.name());
    r.accept(clockHz);
    TEST_ASSERT_TRUE(r.editing());
    TEST_ASSERT_EQUAL_STRING("8N1",r.frame().name());
    r.accept(clockHz);
    TEST_ASSERT_EQUAL_STRING("7E2",r.frame().name());
    r.open(); r.editFrame(); r.changeField(1); r.back(); r.accept(clockHz);
    TEST_ASSERT_EQUAL_STRING("7E2",r.frame().name());
    r.open(); r.source(); r.accept(clockHz);
    TEST_ASSERT_EQUAL_STRING("8N1",r.frame().name());
    r.commitPc(9600,{2});
    TEST_ASSERT_TRUE(r.lockManual(57600,clockHz));
    TEST_ASSERT_EQUAL_STRING("8O1",r.frame().name());
}
void manual() {
    BridgeRate r;
    r.open();
    TEST_ASSERT_EQUAL(115200,r.preview());
    for (int i=0;i<20;++i) r.step(-1);
    TEST_ASSERT_EQUAL(300,r.preview());
    r.back();
    TEST_ASSERT_FALSE(r.editing());
    TEST_ASSERT_EQUAL(115200,r.value());
    for (auto baud: BridgeRate::standard) {
        r.open();
        while (r.preview()>baud) r.step(-1);
        while (r.preview()<baud && !r.action()) r.step(1);
        r.accept(clockHz);
        TEST_ASSERT_EQUAL(baud,r.value());
    }
    r.open(); r.step(1); r.accept(clockHz);
    TEST_ASSERT_TRUE(r.custom());
    for (auto baud: BridgeRate::extra) {
        r.accept(clockHz);
        TEST_ASSERT_EQUAL(baud,r.value());
        r.open(); TEST_ASSERT_TRUE(r.custom());
        TEST_ASSERT_EQUAL(baud,r.preview());
        r.step(1);
    }
    r.back(); TEST_ASSERT_TRUE(r.action());
    r.back(); TEST_ASSERT_FALSE(r.editing());
}
void digits() {
    BridgeRate r;
    r.open(); r.step(1); r.accept(clockHz);
    r.edit();
    TEST_ASSERT_TRUE(r.numeric());
    r.step(-1);
    TEST_ASSERT_EQUAL(14401,r.preview());
    r.back();
    TEST_ASSERT_EQUAL(14400,r.preview());
    for (int i=0;i<6;++i) r.step(1);
    r.accept(clockHz);
    TEST_ASSERT_TRUE(r.numeric());
    r.step(-1); TEST_ASSERT_EQUAL(115200,r.preview());
    for (int i=0;i<8;++i) r.move(-1);
    TEST_ASSERT_EQUAL(0,r.digit());
    r.step(1); r.step(1); TEST_ASSERT_EQUAL(300,r.preview());
    for (int i=0;i<8;++i) r.move(1);
    TEST_ASSERT_EQUAL(5,r.digit());
    r.step(-1); TEST_ASSERT_EQUAL(301,r.preview());
    r.accept(0); TEST_ASSERT_TRUE(r.rejected);
    TEST_ASSERT_EQUAL(115200,r.value());
    r.accept(clockHz);
    TEST_ASSERT_EQUAL(301,r.value());
    r.open(); TEST_ASSERT_TRUE(r.action());
    r.back(); r.step(-1); r.accept(clockHz);
    TEST_ASSERT_EQUAL(115200,r.value());
    r.open(); r.step(1); r.accept(clockHz);
    for(int i=0;i<5;++i) r.step(1);
    r.accept(clockHz); TEST_ASSERT_EQUAL(301,r.preview());
    r.cancel(); TEST_ASSERT_EQUAL(115200,r.value());
}
static void send(BridgeDebug &d,const char *s) {
    while (*s) d.feed(*s++,0);
    d.endMessage(0);
}
void limited() {
    BridgeDebug d;
    send(d,"BR:HOLD?\r\n");
    TEST_ASSERT_EQUAL(int(BridgeDebug::Hold),int(d.take(0)));
    d.reply("OK\n");
    uint8_t out[4];
    TEST_ASSERT_EQUAL(3,d.read(out,4));
    TEST_ASSERT_EQUAL_MEMORY("OK\n",out,3);
    send(d,"BR:LIVE?");
    TEST_ASSERT_EQUAL(int(BridgeDebug::Busy),int(d.take(10)));
    d.reset();
    send(d,"BR:UP?");
    d.abortInput();
    TEST_ASSERT_EQUAL(0,int(d.take(100)));
    send(d,"BR:DOWN?");
    d.discardOutput();
    TEST_ASSERT_EQUAL(0,int(d.take(200)));
}
void denied() {
    const char *bad[]={"*IDN?", "BR:STOP", "BR:START?", "BR:TXT?;OUTP ON", "BR:HEX?\nBR:HOLD?",
                       "MMEM:UPL:DATA #11x","BR:UP?                      ", "SYST:KEY F1"};
    for (auto s:bad) {
        BridgeDebug d;
        send(d,s);
        TEST_ASSERT_EQUAL(int(BridgeDebug::Invalid),int(d.take(123)));
    }
    BridgeDebug d;
    d.feed(0,0); send(d,"BR:UP?");
    TEST_ASSERT_EQUAL(int(BridgeDebug::Invalid),int(d.take(1)));
}
void coding() {
    usb::BridgeCoding c;
    using R=usb::BridgeCoding::Result;
    uint8_t raw[7]={0x39,0x30,0,0,0,0,8};
    c.begin(115200,true);
    TEST_ASSERT_EQUAL(int(R::Pending),int(c.request(raw,7,0xfffffffau)));
    TEST_ASSERT_EQUAL(115200,c.reported);
    TEST_ASSERT_EQUAL(12345,c.pending);
    TEST_ASSERT_FALSE(c.expired(2));
    TEST_ASSERT_TRUE(c.expired(20));
    c.abort();
    TEST_ASSERT_EQUAL(0,c.pending);
    c.request(raw,7,40);
    c.finish(false);
    TEST_ASSERT_EQUAL(115200,c.reported);
    TEST_ASSERT_TRUE(c.rejected);
    c.request(raw,7,41);
    c.finish(true);
    TEST_ASSERT_EQUAL(12345,c.reported);
    TEST_ASSERT_EQUAL(int(R::Accept),int(c.request(raw,7,50)));
    TEST_ASSERT_FALSE(c.pending);
    TEST_ASSERT_EQUAL(int(R::Reject),int(c.request(raw,6,52)));
    for(int i=4;i<7;++i) {
        const auto old=raw[i]; raw[i]=i==5 ? 3 : i==4 ? 1 : 9;
        TEST_ASSERT_EQUAL(int(R::Reject),int(c.request(raw,7,53)));
        raw[i]=old;
    }
    for (uint8_t id=0;id<12;++id) {
        UartFrame f{id};
        f.write(raw);
        TEST_ASSERT_EQUAL(f.name()[0]-'0',raw[6]);
        TEST_ASSERT_EQUAL(f.name()[1]=='N' ? 0 : f.name()[1]=='O' ? 1 : 2,raw[5]);
        TEST_ASSERT_EQUAL(f.name()[2]=='1' ? 0 : 2,raw[4]);
        c.begin(12345,true);
        TEST_ASSERT_EQUAL(int(id ? R::Pending : R::Accept),int(c.request(raw,7,62)));
        if (id) {
            c.abort();
            TEST_ASSERT_EQUAL(0,c.pending);
            TEST_ASSERT_EQUAL(0,c.reportedFrame);
            c.request(raw,7,62);
            c.finish(false);
            TEST_ASSERT_EQUAL(0,c.reportedFrame);
            c.request(raw,7,63);
            c.finish(true);
        }
        TEST_ASSERT_EQUAL(id,c.reportedFrame);
        TEST_ASSERT_EQUAL(int(R::Accept),int(c.request(raw,7,64)));
    }
    UartFrame{}.write(raw);
    for (unsigned n: {0u,1u,299u,115201u,0xffffffffu}) {
        for(int i=0;i<4;i++)raw[i]=n>>(i*8);
        TEST_ASSERT_EQUAL(int(R::Reject),int(c.request(raw,7,60)));
        TEST_ASSERT_EQUAL(12345,c.reported);
    }
    c.begin(300,false);
    raw[0]=0;raw[1]=0xc2;raw[2]=1;raw[3]=0;
    TEST_ASSERT_EQUAL(int(R::Accept),int(c.request(raw,7,0)));
    TEST_ASSERT_EQUAL(115200,c.reported);
    TEST_ASSERT_EQUAL(0,c.pending);
    BridgeRate r;
    TEST_ASSERT_TRUE(r.pc());
    r.commitPc(12345);
    r.open(); r.step(-1); r.accept(clockHz);
    TEST_ASSERT_FALSE(r.pc());
    r.open(); r.source(); r.back();
    TEST_ASSERT_FALSE(r.pc());
    r.open(); r.source(); r.accept(clockHz);
    TEST_ASSERT_TRUE(r.pc());
    TEST_ASSERT_EQUAL(12345,r.value());
}
void stop_ack() {
    BridgeDebug d;
    uint8_t buf[4];
    send(d,"BR:STOP?");
    TEST_ASSERT_EQUAL(int(BridgeDebug::Stop),int(d.take(0)));
    d.armStop(0);
    TEST_ASSERT_FALSE(d.finishStop(1,true,true));
    TEST_ASSERT_EQUAL(1,d.read(buf,1));
    TEST_ASSERT_FALSE(d.finishStop(2,true,true));
    TEST_ASSERT_EQUAL(2,d.read(buf,4));
    TEST_ASSERT_FALSE(d.finishStop(3,false,true));
    TEST_ASSERT_TRUE(d.finishStop(4,true,true));
    TEST_ASSERT_FALSE(d.finishStop(5,true,true));
    d.armStop(100); d.discardOutput();
    TEST_ASSERT_FALSE(d.finishStop(101,true,true));
    d.armStop(200); d.reset();
    TEST_ASSERT_FALSE(d.finishStop(201,true,true));
    d.armStop(300); d.read(buf,4);
    TEST_ASSERT_FALSE(d.finishStop(301,true,false));
    TEST_ASSERT_FALSE(d.finishStop(302,true,true));
    d.armStop(400); TEST_ASSERT_FALSE(d.finishStop(2400,true,true));
    TEST_ASSERT_FALSE(d.available());
    TEST_ASSERT_FALSE(d.finishStop(2500,true,true));
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(frame_menu); RUN_TEST(manual); RUN_TEST(digits); RUN_TEST(limited); RUN_TEST(denied); RUN_TEST(coding); RUN_TEST(stop_ack);
    return UNITY_END();
}
