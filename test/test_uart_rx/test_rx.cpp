#include "openosc/acquisition/uart_rx.hpp"
#include <unity.h>
using namespace openosc;
void setUp() {}
void tearDown() {}
static uint8_t memory[65536];
void stream() {
    UartRx rx;
    rx.begin(memory);
    rx.sample(true);
    for (unsigned i=0; uint64_t(i)*1152u<65537ull*100000u; ++i) {
        unsigned bit = uint64_t(i)*1152u/10000;
        unsigned frame = bit/10;
        if (frame>=65537) break;
        unsigned pos = bit%10;
        rx.sample(pos==9 || (pos && ((frame >> (pos-1)) & 1)));
    }
    TEST_ASSERT_EQUAL_UINT(65537,rx.received);
    TEST_ASSERT_EQUAL_UINT(1,rx.overflow);
    for (unsigned i=0;i<65536;i++) {
        uint8_t b;
        TEST_ASSERT_EQUAL_UINT(1,rx.read(&b,1));
        TEST_ASSERT_EQUAL_UINT8(i&255,b);
    }
}
void fault() {
    UartRx rx;
    rx.begin(memory);
    rx.sample(true);
    for (int i=0;i<120;i++) rx.sample(false);
    TEST_ASSERT_EQUAL_UINT(1,rx.framing);
    rx.gap(15);
    rx.end(true);
    TEST_ASSERT_EQUAL_UINT(15,rx.lostSamples);
    TEST_ASSERT_TRUE(rx.fault);
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(stream);
    RUN_TEST(fault);
    return UNITY_END();
}
