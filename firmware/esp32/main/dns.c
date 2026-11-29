#include <stdbool.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "board.h"
#include "dns.h"

static const char *TAG = "dns";

#define DNS_PORT		53
#define DNS_BUF			512	// RFC 1035 UDP message limit
#define DNS_HDR			12
#define DNS_ANSWER		16
#define DNS_TTL_S		10
#define DNS_TYPE_A		1
#define DNS_CLASS_IN		1
#define DNS_FLAG_QR		0x80
#define DNS_FLAG_OPCODE		0x78
#define DNS_FLAG_RD		0x01
#define DNS_FLAG_RA		0x80
#define RX_TIMEOUT_MS		500
#define STOP_POLL_MS		10
#define STOP_WAIT_MS		(4 * RX_TIMEOUT_MS)

static volatile bool run;
static TaskHandle_t volatile task;
static uint32_t answer_ip;

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = v >> 8;
	p[1] = v;
}

static uint16_t get16(const uint8_t *p)
{
	return p[0] << 8 | p[1];
}

// Offset after the first question, 0 if malformed
static int question_end(const uint8_t *m, int len)
{
	int i = DNS_HDR;

	while (i < len && m[i]) {
		if (m[i] & 0xc0)
			return 0;
		i += m[i] + 1;
	}
	i += 1 + 4;
	return i <= len ? i : 0;
}

// Reply in place: first question only, an A record for A/IN, otherwise no answer; 0 to drop
static int reply(uint8_t *m, int len)
{
	bool a;
	int q;

	if (len < DNS_HDR || m[2] & (DNS_FLAG_QR | DNS_FLAG_OPCODE) || !get16(m + 4))
		return 0;
	q = question_end(m, len);
	if (!q || q + DNS_ANSWER > DNS_BUF)
		return 0;
	a = get16(m + q - 4) == DNS_TYPE_A && get16(m + q - 2) == DNS_CLASS_IN;
	m[2] = DNS_FLAG_QR | (m[2] & DNS_FLAG_RD);
	m[3] = DNS_FLAG_RA;
	put16(m + 4, 1);
	put16(m + 6, a);
	put16(m + 8, 0);
	put16(m + 10, 0);
	if (!a)
		return q;
	put16(m + q, 0xc000 | DNS_HDR);
	put16(m + q + 2, DNS_TYPE_A);
	put16(m + q + 4, DNS_CLASS_IN);
	put16(m + q + 6, 0);
	put16(m + q + 8, DNS_TTL_S);
	put16(m + q + 10, 4);
	memcpy(m + q + 12, &answer_ip, 4);
	return q + DNS_ANSWER;
}

static int open_socket(void)
{
	struct sockaddr_in a = {
		.sin_family = AF_INET,
		.sin_port = htons(DNS_PORT),
		.sin_addr.s_addr = answer_ip,
	};
	struct timeval tv = { .tv_usec = RX_TIMEOUT_MS * 1000 };
	int s = socket(AF_INET, SOCK_DGRAM, 0);

	if (s < 0)
		return -1;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (bind(s, (struct sockaddr *)&a, sizeof(a))) {
		close(s);
		return -1;
	}
	return s;
}

static void dns_task(void *arg)
{
	int s = open_socket();
	uint8_t m[DNS_BUF];

	if (s < 0)
		ESP_LOGE(TAG, "socket: %d", errno);
	while (run && s >= 0) {
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		int n = recvfrom(s, m, sizeof(m), 0, (struct sockaddr *)&from, &fl);

		if (n > 0 && (n = reply(m, n)) > 0)
			sendto(s, m, n, 0, (struct sockaddr *)&from, fl);
	}
	if (s >= 0)
		close(s);
	task = NULL;
	vTaskDelete(NULL);
}

// The handle is written before the new task can run, so a task ending at once clears it
void dns_start(uint32_t ip)
{
	if (task)
		return;
	answer_ip = ip;
	run = true;
	if (xTaskCreatePinnedToCore(dns_task, "dns", 2560, NULL, PRIO_NET, (TaskHandle_t *)&task, CORE_NET) != pdPASS) {
		task = NULL;
		run = false;
		ESP_LOGE(TAG, "task not started");
	}
}

void dns_stop(void)
{
	run = false;
	for (int i = 0; task && i < STOP_WAIT_MS / STOP_POLL_MS; i++)
		vTaskDelay(pdMS_TO_TICKS(STOP_POLL_MS));
}
