#include "openosc/gd32h737/hot_code.h"
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
#include "openosc/generator/bridge_irq.hpp"
#endif
#include "openosc/platform/board.hpp"
#include "openosc/platform/clocks.hpp"
#include "openosc/platform/control_latch.hpp"
#include "openosc/platform/input.hpp"
#include "openosc/platform/dma_memory.hpp"
#include "openosc/platform/watchdog.hpp"
#ifdef OPENOSC_APPLICATION
#include "openosc/board/current.hpp"
#include "openosc/platform/input_service.hpp"
#include "openosc/platform/usb_core.hpp"
#endif
uint32_t SystemCoreClock = 64000000U;
uint32_t SystemD2Clock = 64000000U;
extern "C" const uint8_t D1CorePrescTable[16] = {0,0,0,0,1,2,3,4,1,2,3,4,6,7,8,9};
extern "C" { volatile openosc::Diagnostics boot_diagnostics = {}; }

namespace openosc {
bool Board::initialize(bool keepBootDisplay) {
    boot_diagnostics.magic = 0x4f534342;
    boot_diagnostics.stage = 1;
    // First: from here on this image owns the watchdog (docs/WATCHDOG.md), and the previous run's
    // cause is read before anything else can overwrite it.
    Watchdog::start();
#ifdef OPENOSC_APPLICATION
    ResetDiagnostics::capture(true);
#else
    ResetDiagnostics::capture(false);
#endif
    // Discard interrupt configuration inherited from the previous firmware.
    for (unsigned n = 0; n < 8; ++n) { NVIC->ICER[n] = 0xffffffff; NVIC->ICPR[n] = 0xffffffff; }
    SysTick->CTRL = 0;
    __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE(); __HAL_RCC_GPIOE_CLK_ENABLE();
#ifndef OPENOSC_GD32H737
    // Quiesce factory acquisition before reusing RAM and changing clocks.
    for (unsigned controller = 0; controller < 2; ++controller) {
        const uint32_t base = 0x40020000U + controller * 0x400;
        for (unsigned stream = 0; stream < 8; ++stream)
            *reinterpret_cast<volatile uint32_t*>(base + 0x10 + stream * 0x18) &= ~1U;
    }
    TIM1->CR1 &= ~TIM_CR1_CEN; TIM3->CR1 &= ~TIM_CR1_CEN; TIM14->CR1 &= ~TIM_CR1_CEN;
#endif
    // Take over power in both images before clock, display and storage initialization.
    ControlLatch::holdPowerAtBoot();
#ifdef OPENOSC_APPLICATION
    // The output-enable state is never restored across reset.
    // The ZT706S uses PA6 for something else (the power key); its generator is a USART3 module.
    // generatorPin stays at function scope: narrowing it changes the ZT703S stack layout.
    GPIO_InitTypeDef generatorPin;
    if (board::Current::Features.generator == board::GeneratorDriver::Dac) {
#ifndef OPENOSC_GD32H737
        __HAL_RCC_TIM6_CLK_ENABLE(); __HAL_RCC_TIM13_CLK_ENABLE();
        __HAL_RCC_DAC2_CLK_ENABLE(); __HAL_RCC_BDMA2_CLK_ENABLE();
        TIM6->CR1 = 0; TIM13->CR1 = 0; TIM13->CCER = 0; DAC2->CR = 0;
        BDMA2_Channel0->CCR &= ~BDMA_CCR_EN;
#endif
        generatorPin = {}; generatorPin.Pin=GPIO_PIN_6; generatorPin.Mode=GPIO_MODE_ANALOG;
        HAL_GPIO_Init(GPIOA,&generatorPin);
    }
    // Factory/Recovery may hand over a running OTG1 core with D+ pulled up; a boot on the
    // HSI fallback (ClockPolicy) or with the USB controller disabled in Settings never starts
    // its own. Once, before any USB attach (Registers only: usbPcd is not set up yet).
    UsbCore::powerOff();
#endif
    if (!keepBootDisplay) LTDC->GCR &= ~LTDC_GCR_LTDCEN;
    HAL_Init();
    __enable_irq();
    if (!ClockControl::configure(keepBootDisplay)) { boot_diagnostics.error = 1; return false; }
#ifdef OPENOSC_APPLICATION
    DmaMemory::initialize();
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    *reinterpret_cast<volatile uint32_t*>(0xe0001fb0) = 0xc5acce55; // Cortex-M7 DWT lock access.
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
#endif
    boot_diagnostics.stage = 2;
    Keypad::initialize();
    return true;
}

#ifdef OPENOSC_APPLICATION
void Board::configurePe10(bool generatorMode) {
    // Factory main drives PE10 high without a pull. Only the ZT706S GEN image
    // (240680FC) drives it low with a pull-up. The external circuit is unknown.
    const bool low = board::Current::Pe10LowInGenerator && generatorMode;
    GPIOE->BSRR = low ? uint32_t(GPIO_PIN_10) << 16 : GPIO_PIN_10;
    GPIO_InitTypeDef gpio{};
    gpio.Pin = GPIO_PIN_10;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = low ? GPIO_PULLUP : GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOE, &gpio);
}
#endif

// Servicing while waiting: not a proof of progress (Watchdog::heartbeat/progress are).
void Board::service() {
    Watchdog::service(HAL_GetTick(), reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    ++boot_diagnostics.heartbeat;
}
uint32_t Board::milliseconds() { return HAL_GetTick(); }
void Board::delay(uint32_t ms) {
    const auto start = milliseconds();
    while (milliseconds() - start < ms) service();
}
}
extern "C" OPENOSC_GD32_HOT_CODE("service") void SysTick_Handler() {
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
    auto &probe = openosc::generator::irqProbe;
    const bool measuring = probe.enabled;
    const uint32_t start = measuring ? DWT->CYCCNT : 0;
#endif
    HAL_IncTick();
#ifdef OPENOSC_APPLICATION
    openosc::InputService::tick(HAL_GetTick());
#endif
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
    if (measuring) probe.tick(start, DWT->CYCCNT);
#endif
}
extern "C" void HAL_Delay(uint32_t ms) { openosc::Board::delay(ms); }
