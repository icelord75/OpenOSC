#include "openosc/generator/uart_once.hpp"
#include <unity.h>

using namespace openosc::generator;
void setUp() {}
void tearDown() {}

void framing() {
    uint16_t samples[1024]{};
    const unsigned n = uartOnce("00ffA5", 3000, samples);
    TEST_ASSERT_EQUAL_UINT(38, n);
    for (unsigned i = 0; i < n; ++i) {
        const char *bits = "11110000000001011111111101010010111111";
        TEST_ASSERT_EQUAL_UINT16(bits[i] == '1' ? 3000 : 0, samples[i]);
    }
}
void boundaries() {
    uint16_t samples[1024]{};
    char hex[131];
    for (auto &c : hex) c = '5';
    hex[130] = 0;
    TEST_ASSERT_FALSE(uartOnce(hex, 4095, samples));
    hex[128] = 0;
    TEST_ASSERT_EQUAL_UINT(648, uartOnce(hex, 4095, samples));
    TEST_ASSERT_FALSE(uartOnce("", 1, samples));
    TEST_ASSERT_FALSE(uartOnce("1", 1, samples));
    TEST_ASSERT_FALSE(uartOnce("FX", 1, samples));
    TEST_ASSERT_FALSE(uartOnce("00", 0, samples));
    TEST_ASSERT_FALSE(uartOnce("00", 4096, samples));
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(framing);
    RUN_TEST(boundaries);
    return UNITY_END();
}
