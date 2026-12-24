/* mediatile.c -- Native PS5 Media tab WebApp tile registration (DSCN00001). */
#include "mediatile.h"
#include "dng_icon_data.h"
#include "stream_log.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <ps5/kernel.h>

extern int sceAppInstUtilInitialize(void);
extern int sceAppInstUtilAppInstallAll(void *);

static int write_file_bytes(const char *path, const void *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = fwrite(buf, 1, len, f);
    fclose(f);
    return (n == len) ? 0 : -1;
}

static int mediatile_setup(uint16_t web_port) {
    char base_dir[128], sys_dir[128], param_path[160], icon_path[160];
    snprintf(base_dir,   sizeof(base_dir),   "/user/app/%s", DNG_MEDIATILE_TITLE_ID);
    snprintf(sys_dir,    sizeof(sys_dir),    "/user/app/%s/sce_sys", DNG_MEDIATILE_TITLE_ID);
    snprintf(param_path, sizeof(param_path), "%s/param.json", sys_dir);
    snprintf(icon_path,  sizeof(icon_path),  "%s/icon0.png", sys_dir);

    char param[512];
    int plen = snprintf(param, sizeof(param),
        "{\n"
        "  \"applicationCategoryType\": 65536,\n"
        "  \"titleId\": \"%s\",\n"
        "  \"deeplinkUri\": \"http://127.0.0.1:%u/\",\n"
        "  \"localizedParameters\": {\n"
        "    \"defaultLanguage\": \"en-US\",\n"
        "    \"en-US\": {\n"
        "      \"titleName\": \"%s\"\n"
        "    }\n"
        "  }\n"
        "}\n",
        DNG_MEDIATILE_TITLE_ID, (unsigned)web_port, DNG_MEDIATILE_TITLE_NAME);

    if (plen <= 0 || (size_t)plen >= sizeof(param)) {
        slog("[mediatile] param.json buffer error\n");
        return -1;
    }

    /* Skip slow (~5s) AppInstUtil re-registration if tile assets already match on disk. */
    {
        FILE *ef = fopen(param_path, "rb");
        if (ef) {
            char cur[512];
            size_t rn = fread(cur, 1, sizeof(cur), ef);
            fclose(ef);
            struct stat st_ic;
            if (rn == (size_t)plen && memcmp(cur, param, rn) == 0 &&
                stat(icon_path, &st_ic) == 0 && (size_t)st_ic.st_size == sizeof(DNG_ICON_PNG)) {
                slog("[mediatile] %s already registered in Media tab (port %u) — skipping\n",
                     DNG_MEDIATILE_TITLE_ID, (unsigned)web_port);
                return 0;
            }
        }
    }

    int rc = sceAppInstUtilInitialize();
    if (rc != 0) {
        slog("[mediatile] sceAppInstUtilInitialize -> 0x%08x\n", (unsigned)rc);
        return -1;
    }

    mkdir("/user/app", 0700);
    mkdir(base_dir, 0755);
    mkdir(sys_dir, 0755);

    if (write_file_bytes(param_path, param, (size_t)plen) != 0 ||
        write_file_bytes(icon_path, DNG_ICON_PNG, sizeof(DNG_ICON_PNG)) != 0) {
        slog("[mediatile] failed to write %s assets (errno=%d)\n",
             DNG_MEDIATILE_TITLE_ID, errno);
        return -1;
    }

    typedef int (*install_dir_fn_t)(const char *, const char *, void *);
    install_dir_fn_t fn_inst = NULL;
    uint32_t handle = 0;
    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0) {
        fn_inst = (install_dir_fn_t)kernel_dynlib_resolve(-1, handle, "Wudg3Xe3heE");
    }

    if (fn_inst) {
        rc = fn_inst(DNG_MEDIATILE_TITLE_ID, "/user/app/", NULL);
    } else {
        rc = sceAppInstUtilAppInstallAll(NULL);
    }

    if (rc == 0) {
        slog("[mediatile] registered %s (%s -> http://127.0.0.1:%u/) in Media tab\n",
             DNG_MEDIATILE_TITLE_ID, DNG_MEDIATILE_TITLE_NAME, (unsigned)web_port);
        dng_notify("%s: Media tab shortcut installed!", DNG_MEDIATILE_TITLE_NAME);
    } else {
        slog("[mediatile] registration failed for %s (rc=0x%08x)\n",
             DNG_MEDIATILE_TITLE_ID, (unsigned)rc);
    }
    return (rc == 0) ? 0 : -1;
}

static void *mediatile_thread(void *arg) {
    uint16_t port = (uint16_t)(uintptr_t)arg;
    (void)mediatile_setup(port);
    return NULL;
}

void dng_mediatile_init(uint16_t web_port) {
    pthread_t thr;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&thr, &attr, mediatile_thread, (void *)(uintptr_t)web_port) != 0) {
        slog("[mediatile] could not spawn tile-install thread\n");
    }
    pthread_attr_destroy(&attr);
}
