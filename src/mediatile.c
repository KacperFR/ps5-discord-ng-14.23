/* mediatile.c -- Native PS5 Media tab WebApp tile registration (DSCN00001).
 * Loads libSceAppInstUtil.sprx dynamically at runtime so ps5-discord-ng keeps
 * zero extra DT_NEEDED dependencies at ELF startup. */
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

int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                             uint32_t flags, const void *opt, int *res);

static int write_file_bytes(const char *path, const void *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = fwrite(buf, 1, len, f);
    fclose(f);
    return (n == len) ? 0 : -1;
}

static uint32_t load_appinst_module(void) {
    uint32_t handle = 0;
    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0 && handle) {
        return handle;
    }

    int res = 0;
    /* Try internal sysmodule loader first (0x80000014 = libSceAppInstUtil.sprx). */
    uint32_t sysmod_h = 0;
    if (kernel_dynlib_handle(-1, "libSceSysmodule.sprx", &sysmod_h) != 0 || !sysmod_h) {
        int lh = sceKernelLoadStartModule("/system/common/lib/libSceSysmodule.sprx",
                                          0, NULL, 0, NULL, &res);
        if (lh > 0) sysmod_h = (uint32_t)lh;
    }
    if (sysmod_h) {
        typedef int (*load_internal_fn_t)(uint32_t);
        load_internal_fn_t fn_load = (load_internal_fn_t)kernel_dynlib_dlsym(
            -1, sysmod_h, "sceSysmoduleLoadModuleInternal");
        if (fn_load) {
            int lrc = fn_load(0x80000014u);
            slog("[mediatile] sceSysmoduleLoadModuleInternal(0x80000014) -> 0x%08x\n", (unsigned)lrc);
            if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0 && handle) {
                return handle;
            }
        }
    }

    /* Fallback: preload libSceIpmi.sprx + libSceAppInstUtil.sprx directly from /system/priv/lib. */
    (void)sceKernelLoadStartModule("/system/priv/lib/libSceIpmi.sprx", 0, NULL, 0, NULL, &res);
    int h = sceKernelLoadStartModule("/system/priv/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, &res);
    slog("[mediatile] LoadStartModule(libSceAppInstUtil.sprx) -> h=0x%x res=0x%x\n",
         (unsigned)h, (unsigned)res);
    if (h > 0) return (uint32_t)h;
    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0 && handle) {
        return handle;
    }
    return 0;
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

    uint32_t handle = load_appinst_module();
    if (!handle) {
        slog("[mediatile] could not load libSceAppInstUtil.sprx\n");
        return -1;
    }

    typedef int (*init_fn_t)(void);
    typedef int (*install_dir_fn_t)(const char *, const char *, void *);
    typedef int (*install_all_fn_t)(void *);

    init_fn_t fn_init = (init_fn_t)kernel_dynlib_dlsym(-1, handle, "sceAppInstUtilInitialize");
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

    install_dir_fn_t fn_inst = (install_dir_fn_t)kernel_dynlib_resolve(-1, handle, "Wudg3Xe3heE");
    if (!fn_inst) {
        fn_inst = (install_dir_fn_t)kernel_dynlib_dlsym(-1, handle, "sceAppInstUtilAppInstallTitleDir");
    }

    if (fn_inst) {
        rc = fn_inst(DNG_MEDIATILE_TITLE_ID, "/user/app/", NULL);
    } else {
        install_all_fn_t fn_all = (install_all_fn_t)kernel_dynlib_dlsym(-1, handle, "sceAppInstUtilAppInstallAll");
        if (!fn_all) {
            slog("[mediatile] could not resolve AppInstallTitleDir or AppInstallAll\n");
            return -1;
        }
        rc = fn_all(NULL);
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
