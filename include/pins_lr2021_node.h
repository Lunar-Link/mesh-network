/* Pin map for the Lunar-Link LR2021 node board, Revision 3.5 (pcb/, STM32U073 in LQFP-48). Taken from
   pcb/out/lr2021_node.net; pin numbers are U2's. Included through src/mcu/u073/mcu.h. */
#ifndef PINS_LR2021_NODE_H
#define PINS_LR2021_NODE_H

/* LR2021 (U1) on SPI1, through series resistors R9 to R22 */
#define RADIO_SPI SPI1
#define RADIO_SPI_AF GPIO_AF5_SPI1
#define RADIO_SCK_PORT GPIOA
#define RADIO_SCK_PIN GPIO_PIN_5 /* pin 15 */
#define RADIO_MISO_PORT GPIOA
#define RADIO_MISO_PIN GPIO_PIN_6 /* pin 16 */
#define RADIO_MOSI_PORT GPIOA
#define RADIO_MOSI_PIN GPIO_PIN_7 /* pin 17 */
#define RADIO_NSS_PORT GPIOA
#define RADIO_NSS_PIN GPIO_PIN_4 /* pin 14, R47 holds it high */
#define RADIO_BUSY_PORT GPIOB
#define RADIO_BUSY_PIN GPIO_PIN_0 /* pin 18 */
#define RADIO_RESET_PORT GPIOB
#define RADIO_RESET_PIN GPIO_PIN_1 /* pin 19 */

/* The radio interrupt line the driver uses: LR2021 DIO9 on PB11 (pin 22, EXTI11), the IRQ pin of the block diagram */
#define RADIO_DIO0_PORT GPIOB
#define RADIO_DIO0_PIN GPIO_PIN_11
#define RADIO_DIO0_IRQN EXTI4_15_IRQn
#define RADIO_DIO0_IRQHANDLER EXTI4_15_IRQHandler
#define LR2021_IRQ_DIO 9

/* The other LR2021 DIOs reach the MCU but are unused: DIO7 PB2 (pin 20), DIO8 PB10 (pin 21), DIO11 PA8 (pin 29) */
#define RADIO_DIO7_PORT GPIOB
#define RADIO_DIO7_PIN GPIO_PIN_2
#define RADIO_DIO8_PORT GPIOB
#define RADIO_DIO8_PIN GPIO_PIN_10
#define RADIO_DIO11_PORT GPIOA
#define RADIO_DIO11_PIN GPIO_PIN_8

/* SPI2 is shared by the W25Q128 (U5) and the microSD socket (J7) */
#define AUX_SPI SPI2
#define AUX_SPI_AF GPIO_AF5_SPI2
#define AUX_SCK_PORT GPIOB
#define AUX_SCK_PIN GPIO_PIN_13 /* pin 26 */
#define AUX_MISO_PORT GPIOB
#define AUX_MISO_PIN GPIO_PIN_14 /* pin 27 */
#define AUX_MOSI_PORT GPIOB
#define AUX_MOSI_PIN GPIO_PIN_15 /* pin 28 */
#define AUX_NSS_PORT GPIOB
#define AUX_NSS_PIN GPIO_PIN_12 /* pin 25, FLASH_CS, R48 pull-up */
#define FLASH_CS_PORT AUX_NSS_PORT
#define FLASH_CS_PIN AUX_NSS_PIN

/* microSD: chip select, card detect (R53 pull-up, no internal pull) and the TPS22917 supply switch U8 */
#define SD_CS_PORT GPIOA
#define SD_CS_PIN GPIO_PIN_15 /* pin 38, R49 pull-up */
#define SD_CD_PORT GPIOB
#define SD_CD_PIN GPIO_PIN_3 /* pin 39, EXTI3 */
#define SD_CD_IRQN EXTI2_3_IRQn
#define SD_CD_IRQHANDLER EXTI2_3_IRQHandler
#define SD_EN_PORT GPIOB
#define SD_EN_PIN GPIO_PIN_5 /* pin 41, R56 pull-down: card off by default */

/* BQ25798 charger (U9) on I2C1, address 0x6B, R68/R69 pull-ups; INT is open drain with R67 */
#define SENSOR_I2C I2C1
#define SENSOR_I2C_AF GPIO_AF4_I2C1
#define SENSOR_SCL_PORT GPIOB
#define SENSOR_SCL_PIN GPIO_PIN_6 /* pin 42 */
#define SENSOR_SDA_PORT GPIOB
#define SENSOR_SDA_PIN GPIO_PIN_7 /* pin 43 */
#define SENSOR_I2C_EXTERNAL_PULLUPS 1
#define CHG_INT_PORT GPIOB
#define CHG_INT_PIN GPIO_PIN_4 /* pin 40, EXTI4, active-low 256 us pulse */

/* Every pin on EXTI4_15 that wakes the core; the shared handler clears them all */
#define RADIO_DIO0_EXTI_PINS (RADIO_DIO0_PIN | CHG_INT_PIN)

/* Line protocol over USB-C (J2) as a CDC serial port: D- on PA11, D+ on PA12 through the USBLC6 (U4); VDDUSB is on
   +3V3 and no VBUS sense reaches the MCU (the charger reports VBUS). No HOST_UART, so board.c and console.c leave
   USART2 out; PA2/PA3 (pins 12 and 13, J4 pins 18 and 19, UART_TX/UART_RX) stay free. */
#define CONSOLE_USB 1
#define USB_PORT GPIOA
#define USB_DM_PIN GPIO_PIN_11 /* pin 32 */
#define USB_DP_PIN GPIO_PIN_12 /* pin 33 */

/* User button SW3 and the two LEDs (through R43/R44) */
#define BUTTON_PORT GPIOC
#define BUTTON_PIN GPIO_PIN_13 /* pin 2 */
#define LED1_PORT GPIOB
#define LED1_PIN GPIO_PIN_8 /* pin 45 */
#define LED2_PORT GPIOB
#define LED2_PIN GPIO_PIN_9 /* pin 46 */

#endif
