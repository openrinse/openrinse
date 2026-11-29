// STM32 update through the ROM bootloader (AN3155, USART)
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#include "link_image.h"
#include "link_msg.h"

enum stm32_upd_state {
	UPD_IDLE,
	UPD_RUNNING,
	UPD_DONE,
	UPD_FAILED,
};

enum stm32_upd_step {
	UPD_STEP_NONE,
	UPD_STEP_SUSPEND,
	UPD_STEP_ENTER,
	UPD_STEP_GET,
	UPD_STEP_ERASE,
	UPD_STEP_WRITE,
	UPD_STEP_VERIFY,
	UPD_STEP_RUN,
};

enum stm32_upd_err {
	UPD_OK,
	UPD_ERR_NO_IMAGE,
	UPD_ERR_BUSY,
	UPD_ERR_CYCLE,		// STM32 not idle
	UPD_ERR_LINK,		// link lost less than 30 s ago: state unknown
	UPD_ERR_TIMEOUT,
	UPD_ERR_NACK,
	UPD_ERR_UNSUPPORTED,	// bootloader lacks a command
	UPD_ERR_VERIFY,
	UPD_ERR_IMAGE,		// uploaded image: record or CRC invalid
};

enum stm32_upd_source {
	UPD_SRC_AUTO,
	UPD_SRC_MANUAL,
	UPD_SRC_UPLOAD,
};

struct stm32_upd_progress {
	uint8_t state;
	uint8_t step;
	uint8_t percent;
	uint8_t err;
	uint8_t err_step;
};

void stm32_update_init(void);

// Embedded image with valid record and CRC
bool stm32_image_present(void);
// NULL without a valid embedded image
const struct link_image_record *stm32_image_record(void);
bool stm32_image_matches(const struct link_info *info);

// Starts an update in the updater task; returns UPD_OK or the refusal reason
int stm32_update_request(bool manual);
#ifdef CONFIG_OPENRINSE_DEVTOOLS
// Update with an image other than the embedded one; data must stay valid while stm32_update_busy()
int stm32_update_request_image(const uint8_t *data, uint32_t len);
#endif
// ESP image marked valid after an update: embedded STM32 image written on mismatch, also without
// OPENRINSE_STM32_AUTO_UPDATE
void stm32_update_after_ota(void);
void stm32_update_progress(struct stm32_upd_progress *p);
bool stm32_update_busy(void);

// Called by the link task
void stm32_update_on_info(const struct link_info *info);
void stm32_update_on_link_dead(void);

const char *stm32_update_err_str(int err);
const char *stm32_update_step_str(int step);
