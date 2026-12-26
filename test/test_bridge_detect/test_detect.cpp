#include "openosc/bridge_detect.hpp"
#include <unity.h>
#include <initializer_list>
using namespace openosc;
static BridgeDetect::Buffer buf;
static BridgeDetect d;
static void line(unsigned rate,unsigned frames=80,unsigned value=256,unsigned phase=0,unsigned settleMs=0) {
    const unsigned first=settleMs*1000;
    d.start(buf,0,settleMs);
    if (first) { d.sample(0,true); d.sample(1000,false); d.sample(1001,true); }
    d.sample(first,true);
    unsigned t=2;
    for(unsigned i=0;i<frames;++i) {
        unsigned v=value<256 ? value : (73*i+13)%256;
        for(unsigned b=0;b<10;++b,++t)
            d.sample(first+(1000000ull*t+phase)/rate,b==9 || (b && ((v>>(b-1))&1)));
    }
    d.finish(d.elapsedSamples(first+1000000ull*t/rate));
}
void frame_detect() {
    for (uint8_t id=0;id<12;++id) for (auto baud:{300u,9600u,115200u}) {
        UartFrame f{id};
        d.start(buf,0,0,f);
        d.sample(0,true);
        unsigned tick=3;
        for (unsigned i=0;i<60;++i) {
            const unsigned v=(73*i+13)&f.mask();
            unsigned ones=0;
            auto emit=[&](bool high){ d.sample(1000000ull*tick++/baud,high); };
            emit(false);
            for (unsigned j=0;j<f.data();++j) {
                const auto bit=(v>>j)&1;
                ones+=bit;
                emit(bit);
            }
            if (f.parity()) emit((ones+(f.parity()==1))%2);
            for (unsigned j=0;j<f.stops();++j) emit(true);
        }
        d.finish(1000000ull*tick/baud);
        TEST_ASSERT_EQUAL_MESSAGE(baud,d.suggested,f.name());
    }
}
void standard() {
    for(unsigned r:{300,600,1200,2400,4800,9600,14400,19200,28800,31250,38400,57600,74880,76800,115200})
        for(unsigned j=0;j<8;++j) {
            line(r,80,256,r*j/8);
            TEST_ASSERT_EQUAL(r,d.suggested);
            TEST_ASSERT_TRUE(d.ready());
        }
}
void custom() {
    line(12345);
    TEST_ASSERT_INT_WITHIN(5,12345,d.suggested);
    BridgeRate rate;
    rate.commitPc(57600);
    TEST_ASSERT_FALSE(rate.lockManual(299,200000000));
    TEST_ASSERT_TRUE(rate.pc());
    TEST_ASSERT_TRUE(rate.lockManual(d.suggested,200000000));
    TEST_ASSERT_FALSE(rate.pc());
    rate.commitPc(9600);
    TEST_ASSERT_EQUAL(d.suggested,rate.value());
    rate.open(); rate.back(); rate.source(); rate.accept(200000000);
    TEST_ASSERT_EQUAL(57600,rate.value());
}
void reject() {
    line(300,2); TEST_ASSERT_FALSE(d.ready());
    line(2400,40,0x55); TEST_ASSERT_FALSE(d.ready());
    line(250000); TEST_ASSERT_FALSE(d.ready());
    line(200); TEST_ASSERT_FALSE(d.ready());
    d.start(buf,0xffffff00);
    d.sample(0,true);
    TEST_ASSERT_FALSE(d.expired(2743));
    TEST_ASSERT_TRUE(d.expired(2744));
    d.finish(3000000);
    TEST_ASSERT_TRUE(d.state==BridgeDetect::State::Silent);
    d.start(buf,0);
    for(unsigned i=0;i<300;++i) d.sample(i,i&1);
    d.finish(300);
    TEST_ASSERT_FALSE(d.ready());
}
void boundaries() {
    line(300,4);
    TEST_ASSERT_EQUAL(300,d.suggested);
    TEST_ASSERT_TRUE(d.good>=3);
    line(9600,1);
    TEST_ASSERT_FALSE(d.ready());
    line(115200,80,256,10240);
    TEST_ASSERT_TRUE(d.full());
    TEST_ASSERT_EQUAL(115200,d.suggested);
    d.fail(BridgeDetect::State::Gap);
    TEST_ASSERT_FALSE(d.ready());
    TEST_ASSERT_EQUAL(0,d.suggested);
    d.start(buf,0);
    d.sample(0,false);
    d.sample(BridgeDetect::Window,true);
    d.finish(BridgeDetect::Window);
    TEST_ASSERT_TRUE(d.state==BridgeDetect::State::Silent);
}
void transient() {
    for(unsigned r:{300,9600,12345,74880,76800,115200}) {
        line(r,20);
        const auto clean=d;
        TEST_ASSERT_TRUE(clean.ready());
        line(r,20,256,0,50);
        TEST_ASSERT_TRUE(d.ready());
        TEST_ASSERT_EQUAL(clean.suggested,d.suggested);
        TEST_ASSERT_EQUAL(clean.measured,d.measured);
        TEST_ASSERT_EQUAL(clean.good,d.good);
        TEST_ASSERT_EQUAL(clean.bad,d.bad);
        TEST_ASSERT_EQUAL(clean.count,d.count);
    }
}
void settle() {
    d.start(buf,0xffffff00,50);
    for(unsigned i=0;i<50000;++i) d.sample(i,i&1);
    TEST_ASSERT_EQUAL(0,d.count);
    d.sample(50000,false); // First settled level must not inherit HIGH.
    TEST_ASSERT_EQUAL(0,d.count);
    TEST_ASSERT_FALSE(d.expired(2793));
    TEST_ASSERT_TRUE(d.expired(2794));
    TEST_ASSERT_EQUAL(3050000,d.captureLimit());
    d.finish(d.elapsedSamples(3050000));
    TEST_ASSERT_TRUE(d.state==BridgeDetect::State::Silent);
    d.start(buf,0,50);
    d.sample(49999,false);
    d.sample(50000,true);
    d.sample(3049999,false);
    d.sample(3050000,true);
    TEST_ASSERT_EQUAL(1,d.count);
    TEST_ASSERT_EQUAL(2999999,buf.edges[0].index);
    TEST_ASSERT_EQUAL(0,d.elapsedSamples(100));
    TEST_ASSERT_EQUAL(3000000,d.elapsedSamples(3050800));
    d.start(buf,0);
    TEST_ASSERT_EQUAL(3000000,d.captureLimit());
}
int main() {

    UNITY_BEGIN();
    RUN_TEST(frame_detect); RUN_TEST(standard);
    RUN_TEST(custom);
    RUN_TEST(reject);
    RUN_TEST(boundaries);
    RUN_TEST(settle);
    RUN_TEST(transient);
    return UNITY_END();
}
