#include "link_server.h"

#include <string.h>

#include "core_priv.h"
#include "cycle.h"
#include "evlog.h"
#include "hw.h"
#include "recipe.h"

#define RX_CHUNK		64
#define TX_RETRY_MS		10u

static struct {
	struct link_rx rx;
	bool up;
	bool lost_flag;
	uint32_t last_rx;
	uint16_t rx_errors;

	bool have_prev;
	uint8_t prev_type;
	uint8_t prev_seq;

	uint8_t tx[LINK_WIRE_MAX];
	uint8_t tx_len;
	bool tx_pending;
	uint32_t tx_since;
} ls;

static uint8_t do_status(const struct link_frame *f, uint8_t *p)
{
	struct link_status st;

	if (f->len)
		return link_enc_result(p, LINK_RES_BAD_LENGTH);
	core_status(&st);
	if (ls.lost_flag) {
		st.flags |= LINK_FL_LINK_LOST;
		ls.lost_flag = false;
	}
	return link_enc_status(&st, p);
}

static uint8_t do_info(const struct link_frame *f, uint8_t *p)
{
	struct link_info info;

	if (f->len)
		return link_enc_result(p, LINK_RES_BAD_LENGTH);
	core_info(&info);
	info.rx_errors = ls.rx_errors;
	return link_enc_info(&info, p);
}

static uint8_t do_log_read(const struct link_frame *f, uint8_t *p)
{
	struct link_log_read rq;
	struct evlog_entry e[LINK_LOG_MAX];
	struct link_log lg;

	if (!link_dec_log_read(f->payload, f->len, &rq))
		return link_enc_result(p, LINK_RES_BAD_LENGTH);
	lg.head = evlog_head();
	lg.first = evlog_read(rq.from, e, LINK_LOG_MAX, &lg.count);
	for (uint8_t i = 0; i < lg.count; i++) {
		lg.e[i].t_ms = e[i].t_ms;
		lg.e[i].a = e[i].a;
		lg.e[i].b = e[i].b;
		lg.e[i].code = e[i].code;
		lg.e[i].phase = e[i].phase;
		lg.e[i].boot = e[i].boot;
	}
	return link_enc_log(&lg, p);
}

// EEPROM access blocks for up to 20 ms per call: permitted only without a cycle.
static uint8_t do_cart_read(const struct link_frame *f, uint8_t *p)
{
	struct link_cart_read rq;
	struct link_cart cart;

	if (!link_dec_cart_read(f->payload, f->len, &rq))
		return link_enc_result(p, LINK_RES_BAD_LENGTH);
	if (rq.len == 0 || rq.len > LINK_CART_READ_MAX || rq.addr + rq.len > LINK_CART_SIZE)
		return link_enc_result(p, LINK_RES_BAD_PARAM);
	if (cycle_state() != LINK_ST_IDLE)
		return link_enc_result(p, LINK_RES_BAD_STATE);
	cart.addr = rq.addr;
	cart.len = rq.len;
	if (!hw_eeprom_read(rq.addr, cart.data, rq.len))
		return link_enc_result(p, LINK_RES_HW_ERROR);
	return link_enc_cart(&cart, p);
}

static uint8_t cart_write(const struct link_frame *f)
{
	struct link_cart cart;

	if (!link_dec_cart_write(f->payload, f->len, &cart))
		return LINK_RES_BAD_LENGTH;
	if (cart.len == 0 || cart.addr % LINK_CART_PAGE + cart.len > LINK_CART_PAGE)
		return LINK_RES_BAD_PARAM;
	if (cycle_state() != LINK_ST_IDLE)
		return LINK_RES_BAD_STATE;
	return hw_eeprom_write(cart.addr, cart.data, cart.len) ? LINK_RES_OK : LINK_RES_HW_ERROR;
}

static uint8_t start(const struct link_frame *f)
{
	struct link_start s;

	if (!link_dec_start(f->payload, f->len, &s))
		return LINK_RES_BAD_LENGTH;
	return cycle_start(&s);
}

static uint8_t recipe(const struct link_frame *f)
{
	struct link_recipe r;

	if (!link_dec_recipe(f->payload, f->len, &r))
		return LINK_RES_BAD_LENGTH;
	if (cycle_state() != LINK_ST_IDLE)
		return LINK_RES_BAD_STATE;
	return recipe_upload(&r);
}

static uint8_t door_release(const struct link_frame *f)
{
	struct link_door_release d;

	if (!link_dec_door_release(f->payload, f->len, &d))
		return LINK_RES_BAD_LENGTH;
	return cycle_door_release(d.ms);
}

static uint8_t led(const struct link_frame *f)
{
	struct link_led l;

	if (!link_dec_led(f->payload, f->len, &l))
		return LINK_RES_BAD_LENGTH;
	return core_led(&l);
}

static uint8_t service(const struct link_frame *f)
{
	struct link_service sv;

	if (!link_dec_service(f->payload, f->len, &sv))
		return LINK_RES_BAD_LENGTH;
	return cycle_service(sv.output, sv.ms);
}

static uint8_t no_payload(const struct link_frame *f, uint8_t (*fn)(void))
{
	return f->len ? LINK_RES_BAD_LENGTH : fn();
}

static uint8_t dispatch(const struct link_frame *f, uint8_t *p)
{
	switch (f->type) {
	case LINK_STATUS_REQ:
		return do_status(f, p);
	case LINK_INFO_REQ:
		return do_info(f, p);
	case LINK_LOG_READ:
		return do_log_read(f, p);
	case LINK_CART_READ:
		return do_cart_read(f, p);
	case LINK_START:
		return link_enc_result(p, start(f));
	case LINK_PAUSE:
		return link_enc_result(p, no_payload(f, cycle_pause));
	case LINK_RESUME:
		return link_enc_result(p, no_payload(f, cycle_resume));
	case LINK_CANCEL:
		return link_enc_result(p, no_payload(f, cycle_cancel));
	case LINK_DOOR_RELEASE:
		return link_enc_result(p, door_release(f));
	case LINK_LED:
		return link_enc_result(p, led(f));
	case LINK_CART_WRITE:
		return link_enc_result(p, cart_write(f));
	case LINK_SERVICE_OUTPUT:
		return link_enc_result(p, service(f));
	case LINK_RECIPE:
		return link_enc_result(p, recipe(f));
	case LINK_DEBUG:
		return link_enc_result(p, f->len == 1 ? core_debug(f->payload[0]) : LINK_RES_BAD_LENGTH);
	default:
		return link_enc_result(p, LINK_RES_UNKNOWN_TYPE);
	}
}

static void send(void)
{
	if (hw_link_write(ls.tx, ls.tx_len)) {
		ls.tx_pending = false;
		return;
	}
	if (!ls.tx_pending) {
		ls.tx_pending = true;
		ls.tx_since = sense.now;
	} else if (sense.now - ls.tx_since > TX_RETRY_MS) {
		ls.tx_pending = false;
	}
}

// A command with the type and sequence number of the previous frame is a retransmission: the cached reply
// is sent again and the command is not executed.
static void handle(const struct link_frame *f)
{
	struct link_frame r;
	bool repeat = ls.have_prev && f->type == ls.prev_type && f->seq == ls.prev_seq;

	ls.last_rx = sense.now;
	if (!ls.up) {
		ls.up = true;
		evlog_add(LINK_EV_LINK_UP, 0, 0);
	}
	ls.have_prev = true;
	ls.prev_type = f->type;
	ls.prev_seq = f->seq;

	if (!(repeat && link_type_is_command(f->type))) {
		r.type = (uint8_t)(f->type | LINK_REPLY);
		r.seq = f->seq;
		r.len = dispatch(f, r.payload);
		ls.tx_len = (uint8_t)link_frame_encode(&r, ls.tx);
	}
	send();
}

void lsrv_init(void)
{
	memset(&ls, 0, sizeof(ls));
	link_rx_reset(&ls.rx);
}

void lsrv_poll(void)
{
	uint8_t buf[RX_CHUNK];
	size_t n = hw_link_read(buf, sizeof(buf));
	struct link_frame f;
	enum link_err err;

	if (ls.tx_pending)
		send();
	for (size_t i = 0; i < n; i++) {
		if (!link_rx_push(&ls.rx, buf[i], &f, &err))
			continue;
		if (err == LINK_OK)
			handle(&f);
		else
			ls.rx_errors++;
	}
	if (ls.up && sense.now - ls.last_rx > LINK_TIMEOUT_MS) {
		ls.up = false;
		ls.lost_flag = true;
		evlog_add(LINK_EV_LINK_LOST, 0, 0);
	}
}
