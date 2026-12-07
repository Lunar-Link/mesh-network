/* USB CDC console for the node board with TinyUSB: clock setup (HSI48 with CRS on USB SOF), descriptors, the USB
   interrupt, and the serial.h stream functions over the CDC interface instead of a UART. Output written while no
   host has the port open is dropped, so a node without a host never fills its ring. */
#include "usb_console.h"

#include <string.h>

#include "board.h"
#include "serial.h"
#include "tusb.h"

/* pid.codes test VID/PID, for development only; see QUESTIONS.md */
#ifndef USB_VID
#define USB_VID 0x1209u
#endif
#ifndef USB_PID
#define USB_PID 0x0001u
#endif

#define ITF_CDC 0u
#define ITF_COUNT 2u
#define EP_NOTIFY 0x81u
#define EP_OUT 0x02u
#define EP_IN 0x82u
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

enum { STR_LANG, STR_MAKER, STR_PRODUCT, STR_SERIAL, STR_CDC };

static serial *stream;
static bool was_connected;
static bool opened;

static const tusb_desc_device_t device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STR_MAKER,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

static const uint8_t config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_LEN, 0x00, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, STR_CDC, EP_NOTIFY, 8, EP_OUT, EP_IN, CFG_TUD_CDC_EP_BUFSIZE),
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&device_desc;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return config_desc;
}

/* The serial number is the chip's 96-bit unique id in hex, so each node shows up as its own port. */
const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    static uint16_t out[1 + 24];
    static const char *const fixed[] = {"", "Lunar-Link", "LR2021 node", "", "Line protocol"};
    char text[25];
    (void)langid;
    if (index == STR_LANG) {
        out[1] = 0x0409;
        out[0] = (uint16_t)((TUSB_DESC_STRING << 8) | 4u);
        return out;
    }
    if (index == STR_SERIAL) {
        static const char hex[] = "0123456789ABCDEF";
        uint32_t uid[3] = {HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2()};
        for (size_t i = 0; i < 24u; i++) {
            text[i] = hex[(uid[i / 8u] >> (28u - 4u * (i % 8u))) & 0xFu];
        }
        text[24] = '\0';
    } else if (index < sizeof fixed / sizeof fixed[0]) {
        strncpy(text, fixed[index], sizeof text - 1u);
        text[sizeof text - 1u] = '\0';
    } else {
        return NULL;
    }
    size_t n = strlen(text);
    for (size_t i = 0; i < n; i++) {
        out[1u + i] = (uint8_t)text[i];
    }
    out[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2u * n + 2u));
    return out;
}

void USB_DRD_FS_IRQHandler(void)
{
    tud_int_handler(0);
}

void usb_console_clock(void)
{
    RCC_OscInitTypeDef osc = {0};
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSI48;
    osc.HSI48State = RCC_HSI48_ON;
    osc.PLL.PLLState = RCC_PLL_NONE;
    (void)HAL_RCC_OscConfig(&osc);
}

void usb_console_init(void)
{
    RCC_CRSInitTypeDef crs = {0};
    RCC_PeriphCLKInitTypeDef p = {0};
    GPIO_InitTypeDef g = {0};
    const tusb_rhport_init_t role = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO};

    usb_console_clock();
    __HAL_RCC_CRS_CLK_ENABLE();
    crs.Prescaler = RCC_CRS_SYNC_DIV1;
    crs.Source = RCC_CRS_SYNC_SOURCE_USB;
    crs.Polarity = RCC_CRS_SYNC_POLARITY_RISING;
    crs.ReloadValue = __HAL_RCC_CRS_RELOADVALUE_CALCULATE(48000000u, 1000u);
    crs.ErrorLimitValue = 34;
    crs.HSI48CalibrationValue = 32;
    HAL_RCCEx_CRSConfig(&crs);
    p.PeriphClockSelection = RCC_PERIPHCLK_USB;
    p.UsbClockSelection = RCC_USBCLKSOURCE_HSI48;
    (void)HAL_RCCEx_PeriphCLKConfig(&p);

    g.Pin = USB_DM_PIN | USB_DP_PIN;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF10_USB;
    HAL_GPIO_Init(USB_PORT, &g);

    HAL_PWREx_EnableVddUSB();
    __HAL_RCC_USB_CLK_ENABLE();
    HAL_NVIC_SetPriority(USB_DRD_FS_IRQn, 2, 0);
    (void)tusb_init(0, &role);
}

bool usb_console_take_opened(void)
{
    bool was = opened;
    opened = false;
    return was;
}

bool usb_console_active(void)
{
    return tud_mounted() && !tud_suspended();
}

bool usb_console_task(void)
{
    bool moved = false;
    tud_task();
    if (stream == NULL) {
        return false;
    }
    serial *s = stream;
    while (tud_cdc_available() && s->rx_head - s->rx_tail <= s->rx_mask) {
        int32_t c = tud_cdc_read_char();
        if (c < 0) {
            break;
        }
        s->rx_buf[s->rx_head & s->rx_mask] = (uint8_t)c;
        s->rx_head++;
        moved = true;
    }
    bool connected = tud_cdc_connected();
    opened = opened || (connected && !was_connected);
    was_connected = connected;
    if (!connected) {
        s->tx_tail = s->tx_head;
        return moved;
    }
    while (s->tx_head != s->tx_tail) {
        uint32_t at = s->tx_tail & s->tx_mask;
        uint32_t chunk = s->tx_mask + 1u - at;
        uint32_t pending = s->tx_head - s->tx_tail;
        uint32_t room = tud_cdc_write_available();
        chunk = chunk < pending ? chunk : pending;
        chunk = chunk < room ? chunk : room;
        if (chunk == 0) {
            break;
        }
        s->tx_tail += tud_cdc_write(&s->tx_buf[at], chunk);
        moved = true;
    }
    if (moved) {
        (void)tud_cdc_write_flush();
    }
    return moved;
}

/* serial.h over the CDC interface; everything runs from the main loop, so the rings need no interrupt locking. */
void serial_init(serial *s, UART_HandleTypeDef *uart, uint8_t *rx, size_t rx_size, uint8_t *tx, size_t tx_size)
{
    memset(s, 0, sizeof *s);
    s->uart = uart;
    s->rx_buf = rx;
    s->tx_buf = tx;
    s->rx_mask = (uint32_t)rx_size - 1u;
    s->tx_mask = (uint32_t)tx_size - 1u;
    stream = s;
}

int serial_getc(serial *s)
{
    if (s->rx_head == s->rx_tail) {
        return -1;
    }
    uint8_t c = s->rx_buf[s->rx_tail & s->rx_mask];
    s->rx_tail++;
    return c;
}

size_t serial_tx_free(const serial *s)
{
    return (size_t)(s->tx_mask + 1u - (s->tx_head - s->tx_tail));
}

bool serial_write(serial *s, const void *data, size_t len)
{
    if (len > serial_tx_free(s)) {
        s->tx_dropped++;
        return false;
    }
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) {
        s->tx_buf[(s->tx_head + i) & s->tx_mask] = p[i];
    }
    s->tx_head += (uint32_t)len;
    return true;
}

bool serial_tx_idle(const serial *s)
{
    return s->tx_head == s->tx_tail;
}
