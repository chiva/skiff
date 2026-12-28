/* Emulator-only driver. Exercise real startup, selection, background validation and
 * shutdown four times. No execution adapter or network credentials in this test. */
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>

#include "app_psp.h"
#include "lifecycle.h"

static skiff_psp_app platform;
static skiff_psp_dialog dialog;

static int exercise(unsigned index, skiff_romm_format expected) {
    memset(&platform, 0, sizeof platform);
    memset(&dialog, 0, sizeof dialog);
    if (skiff_psp_app_start(&platform, "ms0:/PSP/GAME/SkiffLauncherTest/EBOOT.PBP", &dialog) !=
        SKIFF_OK) {
        return 0;
    }
    skiff_app_config config = skiff_psp_app_config(&platform);
    config.launch_psp = config.launch_ps1 = 1;
    config.recover_offline = index != 0;
    skiff_app_env env = skiff_psp_app_env(&platform);
    if (skiff_app_create(&config, &env, &platform.app) != SKIFF_OK) {
        return 0;
    }
    int ok = 0;
    unsigned moves = index;
    int submitted = 0;
    for (int i = 0; i < 900; ++i) {
        const skiff_app_view *view = skiff_psp_app_step(&platform);
        if (view->screen == SKIFF_APP_SCREEN_LIBRARY) {
            if (moves) {
                skiff_app_update(platform.app, SKIFF_UI_ACTION_RIGHT);
                --moves;
            } else {
                skiff_app_update(platform.app, SKIFF_UI_ACTION_CONFIRM);
            }
        } else if (view->screen == SKIFF_APP_SCREEN_DETAILS && !submitted) {
            skiff_app_update(platform.app, SKIFF_UI_ACTION_CONFIRM);
            submitted = 1;
        } else if (view->screen == SKIFF_APP_SCREEN_MESSAGE) {
            printf("Unexpected message: %s\n", view->lines[0]);
            break;
        }
        skiff_launch_target target;
        if (skiff_app_launch_target(platform.app, &target)) {
            printf("Validated %s format %d\n", target.path, (int)target.format);
            ok = submitted && target.format == expected && !platform.tls_started;
            break;
        }
    }
    return skiff_psp_app_finish(&platform) && ok;
}

int main(void) {
    skiff_psp_install_callbacks();
    static const skiff_romm_format formats[] = {SKIFF_ROMM_FORMAT_ISO, SKIFF_ROMM_FORMAT_CSO,
                                                SKIFF_ROMM_FORMAT_ZSO, SKIFF_ROMM_FORMAT_PBP};
    int ok = 1;
    for (unsigned i = 0; ok && i < sizeof formats / sizeof *formats; ++i) {
        ok = exercise(i, formats[i]);
    }
    printf("SKIFF LAUNCHER SMOKE %s\n", ok ? "OK" : "FAIL");
    sceKernelExitGame();
    return ok ? 0 : 1;
}
