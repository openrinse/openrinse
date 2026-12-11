// Minimal test harness and helpers for the host tests.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link_msg.h"
#include "sim_hw.h"

void test_fail(const char *file, int line, const char *expr);
void test_fail_eq(const char *file, int line, const char *a, const char *b, long long va, long long vb);

#define CHECK(c)							\
	do {								\
		if (!(c))						\
			test_fail(__FILE__, __LINE__, #c);		\
	} while (0)

#define CHECK_EQ(a, b)							\
	do {								\
		long long va_ = (long long)(a), vb_ = (long long)(b);	\
		if (va_ != vb_)						\
			test_fail_eq(__FILE__, __LINE__, #a, #b, va_, vb_); \
	} while (0)

#define CHECK_NEAR(a, b, tol)						\
	do {								\
		long long va_ = (long long)(a), vb_ = (long long)(b);	\
		if (va_ - vb_ > (tol) || vb_ - va_ > (tol))		\
			test_fail_eq(__FILE__, __LINE__, #a, #b, va_, vb_); \
	} while (0)

#define OUT(o)			(1u << LINK_OUT_##o)

extern uint32_t step_ms;

void power_on(void);
void power_on_tank(double tank_l, double float_l);
void reboot(enum hw_reset_cause cause);
void run_ms(uint32_t ms);
bool run_until(bool (*cond)(void), uint32_t max_ms);
bool run_until_phase(uint8_t phase, uint32_t elapsed_ms, uint32_t max_ms);

struct link_status status_now(void);
uint8_t state_now(void);
bool is_idle(void);

bool link_request_seq(uint8_t type, uint8_t seq, const uint8_t *p, uint8_t len, struct link_frame *reply);
bool link_request(uint8_t type, const uint8_t *p, uint8_t len, struct link_frame *reply);
uint8_t link_cmd(uint8_t type, const uint8_t *p, uint8_t len);
// Start helpers return after the start delay when START was accepted
uint8_t start_delayed(uint8_t res);
uint8_t start_recipe(uint8_t id, uint8_t fill, uint8_t flags);
// Returns right after START
uint8_t start_recipe_now(uint8_t id, uint8_t fill, uint8_t flags);
uint8_t upload_recipe(const struct link_phase *ph, uint8_t n, uint16_t *crc);
uint8_t upload_and_start(const struct link_phase *ph, uint8_t n, uint8_t fill);

int log_count(uint8_t code);
bool log_last(uint8_t code, uint16_t *a, uint16_t *b);

#define TEST(name)	void test_##name(void)
