#include "openosc/bridge_rate.hpp"
#include "openosc/acquisition/uart_rx.hpp"
#include "openosc/generator/uart_once.hpp"
#include "openosc/platform/timer_plan.hpp"
#include <unity.h>

using namespace openosc;
void setUp() {}
void tearDown() {}
constexpr unsigned rates[] = {300,600,1200,2400,4800,9600,14400,19200,28800,31250,
                              38400,57600,74880,76800,115200,301,12345,115199};
static uint8_t memory[UartRx::Capacity];

void watchdog() {
    TEST_ASSERT_FALSE(BridgeRate::valid(299));
    TEST_ASSERT_FALSE(BridgeRate::valid(115201));
    TEST_ASSERT_EQUAL(1790, BridgeRate::timeoutMs(48,300));
    TEST_ASSERT_EQUAL(36, BridgeRate::timeoutMs(48,19200));
    TEST_ASSERT_EQUAL(15, BridgeRate::timeoutMs(48,115200));
    TEST_ASSERT_EQUAL(70, BridgeRate::timeoutMs(1,300));
    for (auto baud : rates) for (unsigned n=1; n<=64; ++n) {
        const unsigned ms = BridgeRate::timeoutMs(n,baud);
        TEST_ASSERT_TRUE((ms-10)*baud >= (10*n+8)*1000);
    }
}
void tim6_roundtrip() {
    uint16_t table[512];
    uint8_t bytes[48];
    for (unsigned i=0; i<48; ++i) bytes[i] = i<4 ? (i*85) : (i*113+17);
    const auto count = generator::uartBytes(bytes,48,4095,table,512);
    TEST_ASSERT_EQUAL(488,count);
    for (auto baud : rates) {
        TimerPlan plan;
        TEST_ASSERT_TRUE(TimerPlan::calculate(200000000,{baud,1},plan,25));
        const uint32_t divisor = (plan.prescaler+1u)*(plan.reload+1u);
        TEST_ASSERT_FLOAT_WITHIN(baud*0.001,baud,200000000.0/divisor);
        UartRx rx;
        rx.begin(memory,baud);
        // Sample the quantized timer waveform at 1 MS/s with a nonzero phase.
        for (uint32_t t=71; t<count*divisor; t+=200) rx.sample(table[t/divisor]!=0);
        TEST_ASSERT_EQUAL(0,rx.framing);
        TEST_ASSERT_EQUAL(48,rx.received);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(bytes,memory,48);
        rx.begin(memory);
        TEST_ASSERT_EQUAL(115200,rx.baud);
    }
}
void dma_tail() {
    const uint64_t first=0xfffffff8ull;
    unsigned n=0;
    auto high=[&](unsigned i){ return i==unsigned(first+n++); };
    TEST_ASSERT_TRUE(BridgeRate::quietTail(first,first,high));
    TEST_ASSERT_FALSE(BridgeRate::quietTail(first,first-1,high));
    TEST_ASSERT_FALSE(BridgeRate::quietTail(first,first+33,high));
    TEST_ASSERT_EQUAL(0,n);
    TEST_ASSERT_TRUE(BridgeRate::quietTail(first,first+32,high));
    TEST_ASSERT_EQUAL(32,n);
    for (unsigned low=0;low<32;++low)
        TEST_ASSERT_FALSE(BridgeRate::quietTail(first,first+32,
            [&](unsigned i){ return i!=unsigned(first+low); }));
}
void catch_up() {
    unsigned calls=0;
    uint64_t lag=2048;
    TEST_ASSERT_TRUE(BridgeRate::catchUp([&]{ ++calls; return true; },[&]{ return lag/=4; }));
    TEST_ASSERT_EQUAL(4,calls);
    calls=0;
    TEST_ASSERT_FALSE(BridgeRate::catchUp([&]{ ++calls; return true; },[]{ return 100u; }));
    TEST_ASSERT_EQUAL(8,calls);
    calls=0;
    TEST_ASSERT_FALSE(BridgeRate::catchUp([&]{ return ++calls<2; },[]{ return 45u; }));
    TEST_ASSERT_EQUAL(2,calls);
}
void formats() {
    uint16_t wave[512];
    uint8_t bytes[48];
    for (unsigned i=0;i<48;++i) bytes[i]=uint8_t(i*73+128);
    for (uint8_t id=0;id<12;++id) {
        UartFrame f{id};
        unsigned n=f.block(), bits=f.bits();
        TEST_ASSERT_EQUAL(bits<=10 ? 48 : bits==11 ? 45 : 42,n);
        unsigned size=generator::uartBytes(bytes,n,4095,wave,512,f);
        TEST_ASSERT_EQUAL(8+n*bits,size);
        TEST_ASSERT_EQUAL(0,generator::uartBytes(bytes,n,4095,wave,size-1,f));
        for (unsigned j=0; j<n; ++j) {
            const unsigned start=4+j*bits;
            TEST_ASSERT_EQUAL(0,wave[start]);
            unsigned ones=0;
            for (unsigned b=0;b<f.data();++b) {
                const unsigned v=(bytes[j]>>b)&1;
                ones+=v;
                TEST_ASSERT_EQUAL(4095*v,wave[start+1+b]);
            }
            if (f.parity())
                TEST_ASSERT_EQUAL(4095*((ones+(f.name()[1]=='O'))%2),wave[start+1+f.data()]);
            for (unsigned b=0;b<f.stops();++b) TEST_ASSERT_EQUAL(4095,wave[start+bits-1-b]);
        }
        for (auto rate:rates) {
            UartRx rx;
            rx.begin(memory,rate,f);
            for (uint64_t i=0;i<size*1000000u;i+=rate) rx.sample(wave[i/1000000]!=0);
            TEST_ASSERT_EQUAL(n,rx.received);
            for (unsigned j=0;j<n;++j) TEST_ASSERT_EQUAL(bytes[j] & (f.data()==7 ? 127 : 255),memory[j]);
        }
        for (unsigned pos=1+f.data();pos<bits;++pos) {
            UartRx rx;
            rx.begin(memory,100000,f);
            for (unsigned j=0;j<size*10;++j) rx.sample(bool(wave[j/10]) != (j/10==4+(n-1)*bits+pos));
            TEST_ASSERT_EQUAL(1,rx.framing+rx.parityErrors);
            TEST_ASSERT_EQUAL(n-1,rx.received);
        }
    }
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(formats); RUN_TEST(dma_tail);
    RUN_TEST(catch_up);
    RUN_TEST(watchdog);
    RUN_TEST(tim6_roundtrip);
    return UNITY_END();
}
