/* mediatile.h -- Native PS5 Media tab WebApp tile installer (DSCN00001). */
#ifndef DNG_MEDIATILE_H
#define DNG_MEDIATILE_H

#include <stdint.h>

#define DNG_MEDIATILE_TITLE_ID   "DSCN00001"
#define DNG_MEDIATILE_TITLE_NAME "Kacpers Discord NG"

/* Spawns a detached thread that registers the Discord NG WebApp shortcut in the
 * PS5 Media tab pointing at http://127.0.0.1:<web_port>/ (no-op if already installed). */
void dng_mediatile_init(uint16_t web_port);

#endif /* DNG_MEDIATILE_H */
