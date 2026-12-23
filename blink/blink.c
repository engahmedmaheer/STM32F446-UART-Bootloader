/*
 * blink.c - test application for the STM32F446RE bootloader
 *
 * Author: Ahmed Maher
 *
 * Blinks LD2 on the NUCLEO-F446RE. It is timed by the SysTick interrupt,
 * so it also shows that interrupts work after the bootloader's jump.
 * No HAL or CubeMX needed.
 */

#include <stdint.h>

/* Change this, build and flash again to see an update working */
#define BLINK_MS        200U

#define CLOCK_HZ        16000000U   /* internal oscillator, used after reset */

#define REG(address)    (*(volatile uint32_t *)(address))
#define RCC_AHB1ENR     REG(0x40023830U)
#define GPIOA_MODER     REG(0x40020000U)
#define GPIOA_ODR       REG(0x40020014U)
#define SYST_CSR        REG(0xE000E010U)
#define SYST_RVR        REG(0xE000E014U)
#define SYST_CVR        REG(0xE000E018U)
#define SCB_VTOR        REG(0xE000ED08U)

#define LED_PIN         5U          /* LD2 is on PA5 */

/* Set by the linker script */
extern uint32_t _stack_top, _data_load, _data_start, _data_end, _bss_start, _bss_end;

static volatile uint32_t milliseconds;

int main(void)
{
    RCC_AHB1ENR |= 1U;              /* turn on GPIOA */
    (void)RCC_AHB1ENR;              /* wait until the clock is active */
    GPIOA_MODER = (GPIOA_MODER & ~(3U << (LED_PIN * 2U))) | (1U << (LED_PIN * 2U));

    SYST_RVR = CLOCK_HZ / 1000U - 1U;   /* one interrupt every millisecond */
    SYST_CVR = 0U;
    SYST_CSR = 7U;                      /* CPU clock, interrupt, enable */

    uint32_t last = 0U;
    while (1)
    {
        if (milliseconds - last >= BLINK_MS)
        {
            last += BLINK_MS;
            GPIOA_ODR ^= 1U << LED_PIN;
        }
    }
}

void SysTick_Handler(void)
{
    milliseconds++;
}

void Default_Handler(void)
{
    while (1) { }
}

/* First code to run: prepare the variables, then call main */
void Reset_Handler(void)
{
    volatile uint32_t *from = &_data_load;

    for (volatile uint32_t *to = &_data_start; to < &_data_end; )
    {
        *to++ = *from++;
    }
    for (volatile uint32_t *to = &_bss_start; to < &_bss_end; )
    {
        *to++ = 0U;
    }

    extern const uintptr_t vectors[];
    SCB_VTOR = (uint32_t)vectors;
    main();
}

/* The bootloader reads the first two entries: stack address and entry point */
__attribute__((section(".vectors"), used))
const uintptr_t vectors[16] = {
    [0]  = (uintptr_t)&_stack_top,
    [1]  = (uintptr_t)Reset_Handler,
    [2]  = (uintptr_t)Default_Handler,  /* NMI */
    [3]  = (uintptr_t)Default_Handler,  /* HardFault */
    [4]  = (uintptr_t)Default_Handler,  /* MemManage */
    [5]  = (uintptr_t)Default_Handler,  /* BusFault */
    [6]  = (uintptr_t)Default_Handler,  /* UsageFault */
    [11] = (uintptr_t)Default_Handler,  /* SVCall */
    [12] = (uintptr_t)Default_Handler,  /* DebugMonitor */
    [14] = (uintptr_t)Default_Handler,  /* PendSV */
    [15] = (uintptr_t)SysTick_Handler,
};
