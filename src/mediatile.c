/* mediatile.c -- Native PS5 Media tab WebApp tile registration (DSCN00001).
 * Loads libSceAppInstUtil.sprx dynamically via sceKernelLoadStartModule and
 * resolves symbols exclusively via kmem_lock-wrapped kernel_dynlib_handle /
 * kernel_dynlib_resolve (never kernel_dynlib_dlsym, which bypasses kmem_lock). */
#include "mediatile.h"
#include "dng_icon_data.h"
#include "stream_log.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ps5/kernel.h>

extern int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                                    uint32_t flags, const void *opt, int *res);

/* Verified PS5 NIDs for libSceAppInstUtil.sprx */
#define NID_APPINST_INIT             "540lotO7oHE" /* sceAppInstUtilInitialize */
#define NID_APPINST_INSTALL_TITLEDIR "Wudg3Xe3heE" /* sceAppInstUtilAppInstallTitleDir */
#define NID_APPINST_INSTALL_ALL      "+scQA5stvjs" /* sceAppInstUtilAppInstallAll */

static int write_file_bytes(const char *path, const void *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = fwrite(buf, 1, len, f);
    fclose(f);
    return (n == len) ? 0 : -1;
}

static uint32_t load_appinst_module(pid_t me) {
    uint32_t handle = 0;
    if (kernel_dynlib_handle(me, "libSceAppInstUtil.sprx", &handle) == 0 && handle) {
        return handle;
    }

    int res = 0;
    (void)sceKernelLoadStartModule("/system/common/lib/libSceLibcInternal.sprx", 0, NULL, 0, NULL, &res);
    if (sceKernelLoadStartModule("/system/common/lib/libSceIpmi.sprx", 0, NULL, 0, NULL, &res) < 0) {
        (void)sceKernelLoadStartModule("/system/priv/lib/libSceIpmi.sprx", 0, NULL, 0, NULL, &res);
    }

    int h = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, &res);
    if (h < 0) {
        h = sceKernelLoadStartModule("/system/priv/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, &res);
    }
    slog("[mediatile] LoadStartModule(libSceAppInstUtil.sprx) -> h=0x%x res=0x%x\n",
         (unsigned)h, (unsigned)res);
    if (h > 0) return (uint32_t)h;

    if (kernel_dynlib_handle(me, "libSceAppInstUtil.sprx", &handle) == 0 && handle) {
        return handle;
    }
    return 0;
}

static int mediatile_setup(uint16_t web_port) {
    char base_dir[128], sys_dir[128], param_path[160], icon_path[160], marker_path[160];
    snprintf(base_dir,    sizeof(base_dir),    "/user/app/%s", DNG_MEDIATILE_TITLE_ID);
    snprintf(sys_dir,     sizeof(sys_dir),     "/user/app/%s/sce_sys", DNG_MEDIATILE_TITLE_ID);
    snprintf(param_path,  sizeof(param_path),  "%s/param.json", sys_dir);
    snprintf(icon_path,   sizeof(icon_path),   "%s/icon0.png", sys_dir);
    snprintf(marker_path, sizeof(marker_path), "%s/.registered", sys_dir);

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
            struct stat st_ic, st_mk;
            if (rn == (size_t)plen && memcmp(cur, param, rn) == 0 &&
                stat(icon_path, &st_ic) == 0 && (size_t)st_ic.st_size == sizeof(DNG_ICON_PNG) &&
                stat(marker_path, &st_mk) == 0) {
                slog("[mediatile] %s already registered in Media tab (port %u) — skipping\n",
                     DNG_MEDIATILE_TITLE_ID, (unsigned)web_port);
                return 0;
            }
        }
    }

    pid_t me = getpid();
    uint32_t handle = load_appinst_module(me);
    if (!handle) {
        slog("[mediatile] could not load libSceAppInstUtil.sprx\n");
        return -1;
    }

    typedef int (*init_fn_t)(void);
    typedef int (*install_dir_fn_t)(const char *, const char *, void *);
    typedef int (*install_all_fn_t)(void *);

    init_fn_t fn_init = (init_fn_t)kernel_dynlib_resolve(me, handle, NID_APPINST_INIT);
    if (!fn_init) {
        slog("[mediatile] could not resolve sceAppInstUtilInitialize\n");
        return -1;
    }

    int rc = fn_init();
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

    install_dir_fn_t fn_inst = (install_dir_fn_t)kernel_dynlib_resolve(me, handle, NID_APPINST_INSTALL_TITLEDIR);
    if (fn_inst) {
        rc = fn_inst(DNG_MEDIATILE_TITLE_ID, "/user/app/", NULL);
    } else {
        install_all_fn_t fn_all = (install_all_fn_t)kernel_dynlib_resolve(me, handle, NID_APPINST_INSTALL_ALL);
        if (!fn_all) {
            slog("[mediatile] could not resolve AppInstallTitleDir or AppInstallAll\n");
            return -1;
        }
        rc = fn_all(NULL);
    }

    if (rc == 0) {
        (void)write_file_bytes(marker_path, "1\n", 2);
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
    static int started = 0;
    if (started) return;
    started = 1;

    pthread_t thr;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&thr, &attr, mediatile_thread, (void *)(uintptr_t)web_port) != 0) {
        slog("[mediatile] could not spawn tile-install thread\n");
    }
    pthread_attr_destroy(&attr);
}
