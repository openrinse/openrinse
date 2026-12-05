// Critical section on the including file's static portMUX_TYPE lock
#pragma once

#include "freertos/FreeRTOS.h"

#define LOCKED(stmt)	do { taskENTER_CRITICAL(&lock); stmt; taskEXIT_CRITICAL(&lock); } while (0)
