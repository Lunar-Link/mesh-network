/* Interrupt handlers shared by every board, named through the pin map; the L476 adds its flash ECC NMI in
   src/mcu/l476/flash.c, and the U073 its card-detect and wake-timer handlers in src/mcu/u073/. */
#include "board.h"

void SysTick_Handler(void)
{
    HAL_IncTick();
}

#ifndef RADIO_DIO0_EXTI_PINS
#define RADIO_DIO0_EXTI_PINS RADIO_DIO0_PIN
#endif

/* The radio line may share its vector with other pins; each is handled on its own so its callback sees which fired. */
void RADIO_DIO0_IRQHANDLER(void)
{
    for (uint16_t pin = 1; pin != 0; pin = (uint16_t)(pin << 1)) {
        if (RADIO_DIO0_EXTI_PINS & pin) {
            HAL_GPIO_EXTI_IRQHandler(pin);
        }
    }
}

#ifdef HOST_UART
void HOST_UART_IRQHANDLER(void)
{
    HAL_UART_IRQHandler(&board_host_uart);
}
#endif

#ifdef RADIO_UART
void RADIO_UART_IRQHANDLER(void)
{
    HAL_UART_IRQHandler(&board_radio_uart);
}
#endif

void HardFault_Handler(void)
{
    board_fail_code(BOARD_FAIL_FAULT);
}
