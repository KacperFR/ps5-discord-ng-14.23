#include "update_check.h"
#include "stream_log.h"
#include "stream_ws.h"
#include "version.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define UPDATE_HOST "raw.githubusercontent.com"
#define UPDATE_PATH "/geodox/geodox-payloads/main/repo.json"
#define UPDATE_FALLBACK_URL "https://github.com/geodox/ps5-discord-ng/releases/latest"

static pthread_mutex_t g_upd_mtx = PTHREAD_MUTEX_INITIALIZER;
static update_info_t   g_upd_info;
static int             g_upd_started = 0;
static int             g_upd_done    = 0;

/* Parse DNG_VERSION format "YY.MM.DD[.N | a-z][-beta]" into comparable tuple.
 * Returns 0 on success, -1 if unparseable. */
static int parse_ver(const char *s, int *yy, int *mm, int *dd, int *letter, int *is_beta) {
    if (!s || !s[0]) return -1;
    int y = 0, m = 0, d = 0, n = 0;
    if (sscanf(s, "%d.%d.%d%n", &y, &m, &d, &n) < 3 || n <= 0) return -1;
    const char *p = s + n;
    int l = 0;
    if (*p == '.' && isdigit((unsigned char)p[1])) {
        int rev = 0, rn = 0;
        if (sscanf(p + 1, "%d%n", &rev, &rn) == 1 && rn > 0) {
            l = rev;
            p += 1 + rn;
        }
    } else if (*p >= 'a' && *p <= 'z') {
        l = (int)(*p - 'a') + 1;
        p++;
    } else if (*p >= 'A' && *p <= 'Z') {
        l = (int)(*p - 'A') + 1;
        p++;
    }
    int beta = (strstr(p, "beta") != NULL || strstr(p, "alpha") != NULL || strstr(p, "rc") != NULL) ? 1 : 0;
    *yy = y; *mm = m; *dd = d; *letter = l; *is_beta = beta;
    return 0;
}

/* Returns >0 if remote is strictly newer than local, 0 if equal, <0 if older/invalid. */
static int ver_is_newer(const char *remote, const char *local) {
    int ry, rm, rd, rl, rb;
    int ly, lm, ld, ll, lb;
    if (parse_ver(remote, &ry, &rm, &rd, &rl, &rb) != 0) return -1;
    if (parse_ver(local,  &ly, &lm, &ld, &ll, &lb) != 0) return -1;
    if (ry != ly) return (ry > ly) ? 1 : -1;
    if (rm != lm) return (rm > lm) ? 1 : -1;
    if (rd != ld) return (rd > ld) ? 1 : -1;
    if (rl != ll) return (rl > ll) ? 1 : -1;
    /* Non-beta is newer than beta of the same date/letter. */
    if (rb != lb) return (rb < lb) ? 1 : -1;
    return 0;
}

/* Extract JSON string value for "key": "value" inside [start, end). */
static int extract_json_field(const char *start, const char *end, const char *key,
                              char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(start, pat);
    if (!p || (end && p >= end)) return -1;
    p += strlen(pat);
    while (p < end && (*p == ' ' || *p == '\t' || *p == ':' || *p == '\r' || *p == '\n')) p++;
    if (p >= end || *p != '"') return -1;
    p++;
    size_t i = 0;
    while (p < end && *p && *p != '"') {
        if (*p == '\\' && p + 1 < end) p++;
        if (i + 1 < cap) out[i++] = *p;
        p++;
    }
    out[i] = '\0';
    return (i > 0) ? 0 : -1;
}

static void run_one_check(void) {
    char *body = NULL;
    char hdr[96];
    snprintf(hdr, sizeof(hdr), "User-Agent: ps5-discord-ng/%s\r\n", DNG_VERSION);

    int status = stream_https_request(UPDATE_HOST, "GET", UPDATE_PATH, hdr, NULL, &body, 65536);
    if (status != 200 || !body) {
        slog("[update] check failed (http=%d)\n", status);
        free(body);
        return;
    }

    const char *entry = strstr(body, "\"ps5-discord-ng\"");
    if (!entry) {
        slog("[update] ps5-discord-ng entry not found in repo.json\n");
        free(body);
        return;
    }
    const char *entry_end = strchr(entry, '}');
    if (!entry_end) entry_end = body + strlen(body);

    char latest_ver[32] = {0};
    char dl_url[256]    = {0};
    char latest_tag[32] = {0};
    char rel_url[160]   = {0};

    if (extract_json_field(entry, entry_end, "version", latest_ver, sizeof(latest_ver)) != 0) {
        slog("[update] failed to parse version from repo.json\n");
        free(body);
        return;
    }
    if (extract_json_field(entry, entry_end, "url", dl_url, sizeof(dl_url)) == 0) {
        const char *tag_p = strstr(dl_url, "/releases/download/");
        if (tag_p) {
            tag_p += 19; /* strlen("/releases/download/") */
            const char *slash = strchr(tag_p, '/');
            size_t tlen = slash ? (size_t)(slash - tag_p) : strlen(tag_p);
            if (tlen > 0 && tlen < sizeof(latest_tag)) {
                memcpy(latest_tag, tag_p, tlen);
                latest_tag[tlen] = '\0';
            }
        }
    }
    if (latest_tag[0]) {
        snprintf(rel_url, sizeof(rel_url),
                 "https://github.com/geodox/ps5-discord-ng/releases/tag/%s", latest_tag);
    } else {
        snprintf(rel_url, sizeof(rel_url), "%s", UPDATE_FALLBACK_URL);
    }

    int newer = (ver_is_newer(latest_ver, DNG_VERSION) > 0) ? 1 : 0;

    pthread_mutex_lock(&g_upd_mtx);
    g_upd_info.checked          = 1;
    g_upd_info.update_available = newer;
    snprintf(g_upd_info.latest_version, sizeof(g_upd_info.latest_version), "%s", latest_ver);
    snprintf(g_upd_info.latest_tag, sizeof(g_upd_info.latest_tag), "%s", latest_tag);
    snprintf(g_upd_info.release_url, sizeof(g_upd_info.release_url), "%s", rel_url);
    pthread_mutex_unlock(&g_upd_mtx);

    if (newer) {
        slog("[update] update available: %s%s%s (local=%s)\n",
             latest_tag[0] ? latest_tag : latest_ver,
             latest_tag[0] ? " / " : "",
             latest_tag[0] ? latest_ver : "",
             DNG_VERSION);
    } else {
        slog("[update] up to date (local=%s, latest=%s)\n", DNG_VERSION, latest_ver);
    }

    free(body);
}

static void *update_check_thread(void *arg) {
    (void)arg;
    run_one_check();
    pthread_mutex_lock(&g_upd_mtx);
    g_upd_done = 1;
    pthread_mutex_unlock(&g_upd_mtx);
    return NULL;
}

void update_check_start(void) {
    pthread_mutex_lock(&g_upd_mtx);
    if (g_upd_started) {
        pthread_mutex_unlock(&g_upd_mtx);
        return;
    }
    g_upd_started = 1;
    pthread_mutex_unlock(&g_upd_mtx);

    pthread_t th;
    if (pthread_create(&th, NULL, update_check_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        pthread_mutex_lock(&g_upd_mtx);
        g_upd_done = 1;
        pthread_mutex_unlock(&g_upd_mtx);
    }
}

int update_check_wait(int timeout_ms, update_info_t *out) {
    int waited = 0;
    int done = 0;
    for (;;) {
        pthread_mutex_lock(&g_upd_mtx);
        done = g_upd_done;
        if (done && out) *out = g_upd_info;
        pthread_mutex_unlock(&g_upd_mtx);
        if (done || waited >= timeout_ms) break;
        usleep(50000);
        waited += 50;
    }
    if (!done && out) update_check_get(out);
    return done;
}

void update_check_get(update_info_t *out) {
    if (!out) return;
    pthread_mutex_lock(&g_upd_mtx);
    *out = g_upd_info;
    pthread_mutex_unlock(&g_upd_mtx);
}
