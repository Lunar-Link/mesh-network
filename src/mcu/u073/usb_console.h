/* USB-C console on the node board: TinyUSB CDC serial on the STM32U073's USB device (PA11 D-, PA12 D+), carrying the
   same line protocol as the UART on the other boards. It implements serial.h in place of src/serial.c. */
#ifndef USB_CONSOLE_H
#define USB_CONSOLE_H

#include <stdbool.h>

/* Starts the HSI48 (trimmed by the CRS from the USB start-of-frame), the USB clock and TinyUSB. */
void usb_console_init(void);
/* Runs TinyUSB and moves bytes between the console rings and the CDC interface; true if any moved. */
bool usb_console_task(void);
/* Enumerated by a host and not suspended; the node does not enter Stop 2 while this holds. */
bool usb_console_active(void);
/* True once each time a host opens the port (DTR set), so the board can repeat its start-up report. */
bool usb_console_take_opened(void);
/* Restarts the HSI48 after Stop 2, which turns it off. */
void usb_console_clock(void);

#endif
