// Bring-up image (OPENRINSE_BRINGUP=ON): implements core.h without switching any load. Once per second a
// status line goes to the link and the debug UART, and the LED steps to the next colour.
#include "board/board.h"
#include "core.h"
#include "hw.h"

#define PERIOD_MS	1000u

static const char *const reset_name[] = {
	[HW_RESET_POWER_ON]	= "POR",
	[HW_RESET_PIN]		= "PIN",
	[HW_RESET_SOFTWARE]	= "SW",
	[HW_RESET_IWDG]		= "IWDG",
	[HW_RESET_WWDG]		= "WWDG",
	[HW_RESET_LOW_POWER]	= "LPWR",
	[HW_RESET_OPTION_LOAD]	= "OBL",
	[HW_RESET_UNKNOWN]	= "?",
};

static const char *const clock_name[] = {
	[BOARD_CLOCK_HSE]	 = "HSE",
	[BOARD_CLOCK_HSI_NO_HSE] = "HSI(no HSE)",
	[BOARD_CLOCK_HSI_CSS]	 = "HSI(CSS)",
	[BOARD_CLOCK_HSI_8MHZ]	 = "HSI8(no PLL)",
};

struct line {
	char buf[160];
	size_t len;
};

static uint32_t last_ms;
static uint32_t rx_count;
static uint8_t colour;
static bool eeprom_ok;

static void put_str(struct line *l, const char *s)
{
	while (*s && l->len < sizeof(l->buf))
		l->buf[l->len++] = *s++;
}

static void put_u32(struct line *l, uint32_t v)
{
	char tmp[10];
	size_t n = 0;

	do {
		tmp[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n && l->len < sizeof(l->buf))
		l->buf[l->len++] = tmp[--n];
}

static void put_field(struct line *l, const char *name, uint32_t v)
{
	put_str(l, name);
	put_u32(l, v);
}

static void emit(const struct line *l)
{
	hw_debug_write(l->buf, l->len);
	hw_link_write((const uint8_t *)l->buf, l->len);
}

void core_init(void)
{
	struct line l = { .len = 0 };
	uint8_t probe[16];

	hw_outputs_apply(0);
	eeprom_ok = hw_eeprom_read(0, probe, sizeof(probe));

	put_str(&l, "openrinse bring-up, reset ");
	put_str(&l, reset_name[hw_reset_cause()]);
	put_str(&l, ", eeprom ");
	put_str(&l, eeprom_ok ? "ok" : "fail");
	put_str(&l, "\r\n");
	emit(&l);
	last_ms = hw_millis();
}

void core_poll(void)
{
	uint8_t rx[64];
	size_t n;

	hw_outputs_apply(0);
	while ((n = hw_link_read(rx, sizeof(rx))) > 0)
		rx_count += n;

	uint32_t now = hw_millis();

	if (now - last_ms < PERIOD_MS)
		return;
	last_ms += PERIOD_MS;

	struct hw_inputs in;
	struct line l = { .len = 0 };

	hw_inputs_read(&in);
	colour = colour % 7 + 1;
	hw_led_set(colour);

	put_field(&l, "t=", now);
	put_str(&l, " rst=");
	put_str(&l, reset_name[hw_reset_cause()]);
	put_str(&l, " clk=");
	put_str(&l, clock_name[board_clock_source()]);
	put_field(&l, " door=", in.door_open);
	put_field(&l, " tank=", in.tank_full);
	put_field(&l, " aux=", in.aux);
	put_field(&l, " pf7low=", in.uv_detect_low);
	put_field(&l, " ntc_mv=", in.ntc_mv);
	put_field(&l, " rx=", rx_count);
	put_field(&l, " rxerr=", board_link_rx_errors());
	put_field(&l, " out=", hw_outputs_state());
	put_str(&l, "\r\n");
	emit(&l);
}

bool core_alive(void)
{
	return true;
}
