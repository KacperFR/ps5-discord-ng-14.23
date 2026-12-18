#ifndef DNG_UPDATE_CHECK_H
#define DNG_UPDATE_CHECK_H

#include <stddef.h>

typedef struct {
    int  checked;
    int  update_available;
    char latest_version[32];
    char latest_tag[32];
    char release_url[160];
} update_info_t;

/* Start a one-shot background update check against geodox-payloads/repo.json
 * (runs once at payload startup and exits). */
void update_check_start(void);

/* Wait up to `timeout_ms` for the startup update check to finish, then copy
 * the result into `out`. Returns 1 if the check finished, 0 if timed out. */
int update_check_wait(int timeout_ms, update_info_t *out);

/* Thread-safe snapshot of the latest update check result. */
void update_check_get(update_info_t *out);

#endif
