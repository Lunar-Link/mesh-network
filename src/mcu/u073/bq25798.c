/* BQ25798 on I2C1 at 0x6B (registers from TI's datasheet SLUSDV2C, cross-checked against open drivers): watchdog off,
   automatic input detection off, charge current, IBAT discharge sensing, and an input current limit and MPPT chosen
   by the active input, one-shot ADC of VBAT, VBUS, VSOL, VSYS, IBAT and TS. The active input is the ACFET pair the
   charger turned on (REG13 EN_ACDRV1 = USB-C, EN_ACDRV2 = SOLAR/DC on J8). USB-C gets CHARGER_IINDPM_USB_MA (a
   computer's port by default) and no MPPT: MPPT stops the converter to sample the input's open-circuit voltage and
   runs SYS from the battery meanwhile, so with no cell it would drop the node. The solar input gets
   CHARGER_IINDPM_SOLAR_MA and MPPT. D+/D- are open on the board, so the chip's own input detection would leave IINDPM
   at a 500 mA default; the firmware writes the input settings at start-up, on every plug-in, whenever the input
   detection status or the active input changes, and after a charger reset. TS and JEITA stay at the chip's defaults.
   With BRINGUP_NO_CHARGER_WRITES the charger keeps its power-on settings and is only read. The board notes are
   pcb/SPEC.md, Revision 3.4 firmware notes. */
#include "bq25798.h"

#include <stdio.h>

#include "board.h"
#include "console.h"

/* Settings, each overridable with a -D flag */
#ifndef CHARGER_ICHG_MA
#define CHARGER_ICHG_MA 1000 /* 0.33C for the R1 cell, an 18650 of about 3000 mAh */
#endif
#ifndef CHARGER_IINDPM_USB_MA
#define CHARGER_IINDPM_USB_MA 500 /* USB 2.0 port limit; raise it with -D for a wall charger (hardware cap 1.5 A) */
#endif
#ifndef CHARGER_IINDPM_SOLAR_MA
#define CHARGER_IINDPM_SOLAR_MA 1500 /* ILIM_HIZ (R62/R63) caps it at 1.5 A in hardware; the lower of the two applies */
#endif
#ifndef CHARGER_MPPT
#define CHARGER_MPPT 1 /* MPPT while the solar input is the active one, VOC_PCT 81.25 % */
#endif
#ifndef CHARGER_EN_IBAT
#define CHARGER_EN_IBAT 1 /* IBAT also reads the discharge current with no input (TI: "using higher Iq") */
#endif
#ifndef CHARGER_POLL_MS
#define CHARGER_POLL_MS 60000u /* one ADC pass this often; the ADC costs 540 uA while it runs */
#endif

_Static_assert(CHARGER_ICHG_MA >= 50 && CHARGER_ICHG_MA <= 5000 && CHARGER_ICHG_MA % 10 == 0, "ICHG is 50 to 5000 mA");
_Static_assert(CHARGER_IINDPM_USB_MA >= 100 && CHARGER_IINDPM_USB_MA <= 3300 && CHARGER_IINDPM_USB_MA % 10 == 0 &&
                   CHARGER_IINDPM_SOLAR_MA >= 100 && CHARGER_IINDPM_SOLAR_MA <= 3300 &&
                   CHARGER_IINDPM_SOLAR_MA % 10 == 0,
               "IINDPM is 100 to 3300 mA");

#define ADDR (0x6Bu << 1)
#define I2C_TIMEOUT_MS 10u
#define ADC_TIMEOUT_MS 1000u
#define ADC_CHECK_MS 50u

#define REG_ICHG 0x03u
#define REG_IINDPM 0x06u
#define REG_CTRL0 0x0Fu
#define REG_CTRL1 0x10u
#define REG_CTRL2 0x11u
#define REG_CTRL4 0x13u
#define REG_CTRL5 0x14u
#define REG_MPPT 0x15u
#define REG_STATUS0 0x1Bu
#define REG_STATUS1 0x1Cu
#define REG_FLAG0 0x22u
#define REG_ADC_CTRL 0x2Eu
#define REG_IBAT_ADC 0x33u
#define REG_VBUS_ADC 0x35u
#define REG_VAC2_ADC 0x39u
#define REG_VBAT_ADC 0x3Bu
#define REG_VSYS_ADC 0x3Du
#define REG_TS_ADC 0x3Fu
#define REG_PART 0x48u

#define CTRL1_WATCHDOG_MASK 0x07u
#define CTRL2_AUTO_INDET_EN 0x40u
#define MPPT_VOC_PCT_MASK 0xE0u
#define MPPT_VOC_PCT_81 (4u << 5)
#define MPPT_EN 0x01u
#define CTRL4_EN_ACDRV2 0x80u
#define CTRL4_EN_ACDRV1 0x40u
#define CTRL5_EN_IBAT 0x20u
#define ADC_EN 0x80u
#define ADC_ONE_SHOT 0x40u
#define STATUS0_VBUS_PRESENT 0x01u
#define STATUS0_AC1_PRESENT 0x02u
#define STATUS1_VBUS_STAT_MASK 0x1Eu
#define STATUS0_AC2_PRESENT 0x04u
#define PART_BQ25798 3u

static volatile bool irq_pending;
static bool present;
static bool adc_running;
static uint32_t adc_started;
static uint32_t adc_checked;
static uint32_t next_adc;
static charger_reading last;
static uint8_t reported_status0;
static uint8_t reported_status1;
static uint32_t i2c_errors;
static uint32_t iindpm_writes __attribute__((unused)); /* unused in the bring-up build */

enum { INPUT_NONE, INPUT_USB, INPUT_SOLAR };
static uint8_t active_input;
static const char *const input_names[] = {"none", "usb", "solar"};

static bool read8(uint8_t reg, uint8_t *v)
{
    bool ok = HAL_I2C_Mem_Read(&board_sensor_i2c, ADDR, reg, I2C_MEMADD_SIZE_8BIT, v, 1, I2C_TIMEOUT_MS) == HAL_OK;
    i2c_errors += ok ? 0u : 1u;
    return ok;
}

static bool write8(uint8_t reg, uint8_t v)
{
    bool ok = HAL_I2C_Mem_Write(&board_sensor_i2c, ADDR, reg, I2C_MEMADD_SIZE_8BIT, &v, 1, I2C_TIMEOUT_MS) == HAL_OK;
    i2c_errors += ok ? 0u : 1u;
    return ok;
}

/* 16-bit registers are MSB first */
static bool read16(uint8_t reg, uint16_t *v)
{
    uint8_t b[2];
    bool ok = HAL_I2C_Mem_Read(&board_sensor_i2c, ADDR, reg, I2C_MEMADD_SIZE_8BIT, b, 2, I2C_TIMEOUT_MS) == HAL_OK;
    i2c_errors += ok ? 0u : 1u;
    *v = (uint16_t)(b[0] << 8 | b[1]);
    return ok;
}

__attribute__((unused)) static bool write16(uint8_t reg, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    bool ok = HAL_I2C_Mem_Write(&board_sensor_i2c, ADDR, reg, I2C_MEMADD_SIZE_8BIT, b, 2, I2C_TIMEOUT_MS) == HAL_OK;
    i2c_errors += ok ? 0u : 1u;
    return ok;
}

__attribute__((unused)) static bool update8(uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t v;
    return read8(reg, &v) && write8(reg, (uint8_t)((v & ~mask) | (value & mask)));
}

/* The input the charger has switched in, from its ACFET gate drive bits; the present bits stand in if neither is set
   (status0 from the last read). */
static uint8_t read_active_input(void)
{
    uint8_t c4 = 0;
    if (read8(REG_CTRL4, &c4)) {
        if (c4 & CTRL4_EN_ACDRV1) {
            return INPUT_USB;
        }
        if (c4 & CTRL4_EN_ACDRV2) {
            return INPUT_SOLAR;
        }
    }
    if (last.status0 & STATUS0_AC1_PRESENT) {
        return INPUT_USB;
    }
    return (last.status0 & STATUS0_AC2_PRESENT) ? INPUT_SOLAR : INPUT_NONE;
}

/* Input current limit and MPPT for the active input. MPPT clears itself when the input goes away and is refused while
   the battery is below VSYSMIN, so it is written again on every change. */
static bool apply_input(void)
{
    active_input = read_active_input();
#if BRINGUP_NO_CHARGER_WRITES
    return true;
#else
    bool solar = active_input == INPUT_SOLAR;
    iindpm_writes++;
    bool ok = write16(REG_IINDPM, (uint16_t)((solar ? CHARGER_IINDPM_SOLAR_MA : CHARGER_IINDPM_USB_MA) / 10));
    uint8_t mppt = (CHARGER_MPPT && solar) ? MPPT_EN : 0u;
    return update8(REG_MPPT, MPPT_VOC_PCT_MASK | MPPT_EN, MPPT_VOC_PCT_81 | mppt) && ok;
#endif
}

/* The watchdog is disabled so the charger never falls back to defaults, and automatic D+/D- input detection is off so
   it cannot lower IINDPM after a plug-in; the settings are written again if a charger reset is seen (watchdog field
   back at its power-on 40 s). */
static bool apply_settings(void)
{
#if BRINGUP_NO_CHARGER_WRITES
    return apply_input();
#else
    return update8(REG_CTRL1, CTRL1_WATCHDOG_MASK, 0) && update8(REG_CTRL2, CTRL2_AUTO_INDET_EN, 0) &&
           write16(REG_ICHG, (uint16_t)(CHARGER_ICHG_MA / 10)) &&
           update8(REG_CTRL5, CTRL5_EN_IBAT, CHARGER_EN_IBAT ? CTRL5_EN_IBAT : 0u) && apply_input();
#endif
}

bool charger_init(void)
{
    uint8_t part = 0;
    GPIO_InitTypeDef g = {0};

    g.Pin = CHG_INT_PIN;
    g.Mode = GPIO_MODE_IT_FALLING;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(CHG_INT_PORT, &g);

    present = read8(REG_PART, &part) && ((part >> 3) & 0x07u) == PART_BQ25798 && apply_settings();
    last.valid = false;
    reported_status0 = 0xFF;
    reported_status1 = 0xFF;
    next_adc = HAL_GetTick();
    irq_pending = true;
    return present;
}

void charger_irq(void)
{
    irq_pending = true;
}

const charger_reading *charger_last(void)
{
    return &last;
}

bool charger_usb_present(void)
{
    return present && (last.status0 & STATUS0_AC1_PRESENT) != 0;
}

uint16_t board_charger_battery_mv(void)
{
    return last.valid ? last.vbat_mv : 0u;
}

static void report(void)
{
    char text[200];
    snprintf(text, sizeof text,
             "{\"ev\":\"charger\",\"vbat_mv\":%u,\"vbus_mv\":%u,\"vsol_mv\":%u,\"vsys_mv\":%u,\"ibat_ma\":%d,\"ts_pct\":%u.%u,"
             "\"chg_stat\":%u,\"vbus_stat\":%u,\"status0\":%u,\"input\":\"%s\"}",
             last.vbat_mv, last.vbus_mv, last.vsol_mv, last.vsys_mv, last.ibat_ma, last.ts_pct10 / 10u,
             last.ts_pct10 % 10u, (unsigned)(last.status1 >> 5), (unsigned)((last.status1 >> 1) & 0x0Fu),
             last.status0, input_names[active_input]);
    console_line(text);
    reported_status0 = last.status0;
    reported_status1 = last.status1;
}

static bool read_adc(void)
{
    uint16_t ibat = 0;
    uint16_t ts = 0;
    bool ok = read16(REG_VBAT_ADC, &last.vbat_mv) && read16(REG_VBUS_ADC, &last.vbus_mv) &&
              read16(REG_VAC2_ADC, &last.vsol_mv) && read16(REG_VSYS_ADC, &last.vsys_mv) &&
              read16(REG_IBAT_ADC, &ibat) && read16(REG_TS_ADC, &ts);
    last.ibat_ma = (int16_t)ibat;
    last.ts_pct10 = (uint16_t)((uint32_t)ts * 1000u / 1024u);
    last.valid = ok;
    last.seq += ok ? 1u : 0u;
    return ok;
}

/* Reads the flag registers (which clears them and releases INT) and the status. A new input gets every setting
   again, and a change of input detection status or of the active input gets the input settings again. */
static void service_irq(void)
{
    uint8_t flags[6];
    uint8_t ctrl1 = 0;
    irq_pending = false;
    (void)HAL_I2C_Mem_Read(&board_sensor_i2c, ADDR, REG_FLAG0, I2C_MEMADD_SIZE_8BIT, flags, sizeof flags, I2C_TIMEOUT_MS);
    uint8_t was0 = last.status0;
    uint8_t was1 = last.status1;
    if (!read8(REG_STATUS0, &last.status0) || !read8(REG_STATUS1, &last.status1)) {
        return;
    }
    uint8_t inputs = STATUS0_VBUS_PRESENT | STATUS0_AC1_PRESENT | STATUS0_AC2_PRESENT;
    bool reset = read8(REG_CTRL1, &ctrl1) && (ctrl1 & CTRL1_WATCHDOG_MASK) != 0;
    if (reset || ((last.status0 & inputs) & ~(was0 & inputs)) != 0) {
        (void)apply_settings();
    } else if ((last.status1 & STATUS1_VBUS_STAT_MASK) != (was1 & STATUS1_VBUS_STAT_MASK) ||
               read_active_input() != active_input) {
        (void)apply_input();
    }
}

bool charger_poll(void)
{
    if (!present) {
        return false;
    }
    bool did = false;
    uint32_t now = HAL_GetTick();
    if (irq_pending || HAL_GPIO_ReadPin(CHG_INT_PORT, CHG_INT_PIN) == GPIO_PIN_RESET) {
        service_irq();
        did = true;
    }
    if (!adc_running && (int32_t)(now - next_adc) >= 0) {
        adc_running = write8(REG_ADC_CTRL, ADC_EN | ADC_ONE_SHOT);
        adc_started = now;
        adc_checked = now;
        next_adc = now + CHARGER_POLL_MS;
        did = true;
    } else if (adc_running && now - adc_checked >= ADC_CHECK_MS) {
        uint8_t ctrl = ADC_EN;
        adc_checked = now;
        if (read8(REG_ADC_CTRL, &ctrl) && (ctrl & ADC_EN) == 0) {
            adc_running = false;
            if (read_adc()) {
                report();
            }
            did = true;
        } else if (now - adc_started > ADC_TIMEOUT_MS) {
            adc_running = false;
            (void)write8(REG_ADC_CTRL, 0);
        }
    }
    if (last.valid && (last.status0 != reported_status0 || last.status1 != reported_status1)) {
        report();
        did = true;
    }
    return did;
}
