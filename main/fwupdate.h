#pragma once
#include <stdbool.h>

// Firmware updates from the project's GitHub releases. Once a day (or when asked) it reads the
// latest release of FW_REPO; if that's newer than the running version, the Settings page offers
// to install it. Installs download shackclock.bin over HTTPS into the spare app slot and reboot
// into it. A new version that doesn't stay up for a minute is rolled back by the bootloader.

typedef enum {
    FW_IDLE,         // not checked yet
    FW_CHECKING,
    FW_UP_TO_DATE,
    FW_AVAILABLE,    // fwupdate_latest() is newer
    FW_INSTALLING,   // fwupdate_progress() percent
    FW_REBOOTING,
    FW_FAILED,       // fwupdate_error() says why
} fw_state_t;

void fwupdate_start(void);

fw_state_t fwupdate_state(void);
const char *fwupdate_running(void);   // e.g. "v1.1.0" (or a git hash for a local build)
const char *fwupdate_latest(void);    // newest release tag, "" until checked
int fwupdate_progress(void);          // 0-100 while installing
const char *fwupdate_error(void);

void fwupdate_check_now(void);
void fwupdate_install(void);          // only does anything in FW_AVAILABLE
