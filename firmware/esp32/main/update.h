// ESP application update: release check (manifest), download, upload, image check, install.
//
// With SET_UPDATE_CONFIRM on, an upload or a download from an HTTP source is installed after a button press on the
// device (confirm.h). Installed directly: downloads from an HTTPS source and downloads started on the device.
//
// Refused while a cycle runs, during an STM32 update and while the running image is pending verification.
// Checks and downloads run in the update task, created per job. All functions are thread-safe.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum update_state {
	UPDATE_IDLE,
	UPDATE_CHECKING,
	UPDATE_DOWNLOADING,		// download or upload being written
	UPDATE_CONFIRM,			// image written, waiting for the device confirmation
	UPDATE_INSTALLING,		// boot partition set, restart follows
	UPDATE_ERROR,			// last job failed; accepts new jobs like UPDATE_IDLE
};

// Stored in the log (EV_OTA_*): append only
enum update_src {
	UPDATE_SRC_UPLOAD,
	UPDATE_SRC_DOWNLOAD,
	UPDATE_SRC_SWITCH,		// device settings: image in the other OTA slot
};

// Stored in the event log: append only
enum update_fail {
	UPDATE_FAIL_WRITE,		// receive or flash write
	UPDATE_FAIL_END,		// esp_ota_end: image verification
	UPDATE_FAIL_IMAGE,		// header, chip or project name
	UPDATE_FAIL_SHA,		// SHA-256 differs from the manifest
	UPDATE_FAIL_HTTP,
	UPDATE_FAIL_SIZE,
};

enum update_err {
	UPDATE_OK,
	UPDATE_ERR_BUSY,		// another job runs or an image waits for confirmation
	UPDATE_ERR_CYCLE,
	UPDATE_ERR_STM32,		// STM32 update running
	UPDATE_ERR_PENDING,		// running image not yet marked valid
	UPDATE_ERR_CONFIRM,		// another device confirmation is pending
	UPDATE_ERR_NO_SOURCE,		// update_url and update_repo empty
	UPDATE_ERR_NO_RELEASE,		// no newer release known: check first
	UPDATE_ERR_NO_WIFI,
	UPDATE_ERR_MEMORY,
	UPDATE_ERR_NO_IMAGE,		// other OTA slot empty or marked invalid
};

#define UPDATE_VERSION_MAX	16
#define UPDATE_BUILD_MAX	12
#define UPDATE_IMAGE_MAX	40
#define UPDATE_NOTES_MAX	256

struct update_release {
	char version[UPDATE_VERSION_MAX];
	char build[UPDATE_BUILD_MAX];	// "0x..." or empty
	char image[UPDATE_IMAGE_MAX];	// file name next to the manifest
	uint32_t size;
	bool has_sha;
	uint8_t sha256[32];
	char notes[UPDATE_NOTES_MAX];
};

struct update_status {
	uint8_t state;			// enum update_state
	uint8_t progress;		// percent written
	bool available;			// release is newer than the running image
	const char *error;		// last error or rejection, NULL if none
	int64_t last_check;		// Unix time of the last successful check; 0: none or no wall time
	struct update_release release;	// last checked release
};

// Part of update_status
struct update_summary {
	uint8_t state;
	uint8_t progress;
	bool available;
	const char *error;
	char version[UPDATE_VERSION_MAX];	// last checked release
	char build[UPDATE_BUILD_MAX];
};

// Periodic check: first after 5 min, then every 24 h with update_check on
void update_start(void);
// REST routes; called by web_start()
void update_register(void);

int update_check(void);
// Downloads and installs the checked release. local: started on the device
int update_install(bool local);
// Image being written or installed
bool update_busy(void);
void update_get(struct update_status *s);
void update_summary(struct update_summary *s);
// Release page of the checked release; false for update_url sources
bool update_release_url(char *buf, size_t len);
// update_repo or update_url changed: the checked release is dropped, a check follows
void update_source_changed(void);

// Running image
const char *update_version(void);
// Image in the other OTA slot: the previous one after an update, or one written but not installed
bool update_other_version(char *buf, size_t len);
// Sets the other OTA slot as boot partition; the caller restarts. The rollback timer of the new boot applies.
int update_switch_other(void);

bool update_repo_valid(const char *s);
bool update_url_valid(const char *s);
const char *update_err_str(int err);
const char *update_state_str(int state);
