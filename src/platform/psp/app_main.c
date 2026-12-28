#include <pspctrl.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "skiff/app.h"
#include "skiff/i18n.h"
#include "skiff/version.h"

#include "app_psp.h"
#include "launch_psp.h"
#include "lifecycle.h"
#include "storage_psp.h"
#include "ui_psp.h"

#ifdef SKIFF_FIELD_TEST
#include "field_test.h"
#endif

#ifdef SKIFF_APP_SMOKE
#include "report.h"

/*
 * The emulator smoke test (skiff_app_smoke, never packaged): PPSSPPHeadless has no ARK, no
 * config.ini and nobody at the buttons, so the app must come up on the screen asking for the server
 * address and draw it. It quits by itself then, as it would on HOME → Quit.
 */
#define SMOKE_OK_MARKER "SKIFF APP SMOKE OK"
#define SMOKE_FAIL_MARKER "SKIFF APP SMOKE FAIL"
/* Frames drawn on the first screen before the run counts as up, and frames allowed to get there. */
#define SMOKE_FRAMES_SHOWN 60
#define SMOKE_FRAMES_MAX 1800
/* The browsing thread's check: how often to ask whether a call is done or cancelled, and for how
 * long at most (2 s). */
#define SMOKE_POLL_US (10LL * 1000)
#define SMOKE_POLLS_MAX 200

typedef struct smoke {
    skiff_psp_report report;
    int frames;
    int shown;
    int done;
    int ok;
} smoke;

static const char *const SCREEN_NAMES[] = {
    "starting", "server",  "connecting", "pair",  "library", "details",    "queue",
    "settings", "message", "confirm",    "saves", "backups", "save choice"};
_Static_assert(sizeof SCREEN_NAMES / sizeof SCREEN_NAMES[0] == SKIFF_APP_SCREEN_SAVE_CHOICE + 1,
               "every screen needs a name for the report");

static void smoke_frame(smoke *s, const skiff_app_view *view) {
    s->frames++;
    if (view->screen == SKIFF_APP_SCREEN_SERVER) {
        s->shown++;
    }
    char line[SKIFF_APP_TITLE_MAX + 2 * SKIFF_TEXT_MAX];
    if (s->shown >= SMOKE_FRAMES_SHOWN) {
        snprintf(line, sizeof line, "first screen: %s (%s) after %d frames",
                 SCREEN_NAMES[view->screen], view->title, s->frames);
        skiff_psp_report_line_offscreen(&s->report, line);
        s->ok = 1;
        s->done = 1;
    } else if (view->screen == SKIFF_APP_SCREEN_MESSAGE || s->frames >= SMOKE_FRAMES_MAX) {
        snprintf(line, sizeof line, "stopped on %s (%s): %s", SCREEN_NAMES[view->screen],
                 view->title, view->line_count > 0 ? view->lines[0] : "");
        skiff_psp_report_line_offscreen(&s->report, line);
        s->done = 1;
    }
}

/* A call that counts that it ran. */
static void smoke_count(void *arg) { (*(int *)arg)++; }

/* A call that runs until it is cancelled, as a transfer's stop hook would see. */
typedef struct smoke_wait {
    const skiff_psp_caller *caller;
    int saw_cancel;
} smoke_wait;

static void smoke_wait_for_cancel(void *arg) {
    smoke_wait *wait = arg;
    for (int i = 0; i < SMOKE_POLLS_MAX && !skiff_psp_caller_cancelled(wait->caller); i++) {
        sceKernelDelayThread((SceUInt)SMOKE_POLL_US);
    }
    wait->saw_cancel = skiff_psp_caller_cancelled(wait->caller);
}

static int smoke_wait_done(const skiff_app_env *env) {
    for (int i = 0; i < SMOKE_POLLS_MAX; i++) {
        if (env->call_done(env->ctx)) {
            return 1;
        }
        sceKernelDelayThread((SceUInt)SMOKE_POLL_US);
    }
    return 0;
}

/* The browsing thread through the hooks the app uses: a call runs, and a cancelled one stops. */
static int smoke_calls(smoke *s, skiff_psp_app *platform) {
    const skiff_app_env env = skiff_psp_app_env(platform);
    int ran = 0;
    skiff_err err = env.call_start(env.ctx, smoke_count, &ran);
    const int counted = err == SKIFF_OK && smoke_wait_done(&env) && ran == 1;
    smoke_wait wait = {&platform->caller, 0};
    if (err == SKIFF_OK) {
        err = env.call_start(env.ctx, smoke_wait_for_cancel, &wait);
    }
    if (err == SKIFF_OK) {
        env.call_cancel(env.ctx);
    }
    const int cancelled = err == SKIFF_OK && smoke_wait_done(&env) && wait.saw_cancel;
    char line[SKIFF_TEXT_MAX];
    snprintf(line, sizeof line, "browse thread: call %s, cancel %s: %s (%d)",
             counted ? "ran" : "FAILED", cancelled ? "stopped it" : "FAILED", skiff_err_name(err),
             (int)err);
    skiff_psp_report_line_offscreen(&s->report, line);
    return counted && cancelled;
}

/* The Saves screen (Settings → Saves) drawn as the app builds it: PPSSPPHeadless has no server, so
 * its list is empty and it says why; a few frames go through the renderer. */
#define SMOKE_SAVES_FRAMES 3

static int smoke_saves(smoke *s, skiff_psp_app *platform) {
    const skiff_err err = skiff_app_open_saves(platform->app);
    const skiff_app_view *view = NULL;
    for (int i = 0; i < SMOKE_SAVES_FRAMES && err == SKIFF_OK; i++) {
        view = skiff_psp_app_step(platform);
    }
    const int ok = err == SKIFF_OK && view != NULL && view->screen == SKIFF_APP_SCREEN_SAVES &&
                   view->has_list && view->row_count == 0;
    char line[SKIFF_APP_TITLE_MAX + 2 * SKIFF_TEXT_MAX];
    snprintf(line, sizeof line, "saves screen: %s, %zu rows, \"%s\": %s (%d) %s",
             view != NULL ? view->title : "-", view != NULL ? view->row_count : (size_t)0,
             view != NULL && view->line_count > 0 ? view->lines[0] : "", skiff_err_name(err),
             (int)err, ok ? "ok" : "FAILED");
    skiff_psp_report_line_offscreen(&s->report, line);
    return ok;
}

/* A cover as the details screen draws it: a red square from a 5650 texture, read back from the
 * frame. PPSSPP's software renderer draws what the GE would. */
#define SMOKE_COVER_SIDE 16
#define SMOKE_COVER_X 100
#define SMOKE_COVER_Y 100
#define SMOKE_RGB_MASK 0x00FFFFFFU
/* Full red in the 8888 frame buffer (ABGR). */
#define SMOKE_RED 0x000000FFU

static int smoke_cover(smoke *s, skiff_psp_app *platform) {
    skiff_cover *cover = aligned_alloc(SKIFF_COVER_ALIGNMENT, sizeof *cover);
    if (cover == NULL) {
        skiff_psp_report_line_offscreen(&s->report, "cover texture: no memory");
        return 0;
    }
    memset(cover, 0, sizeof *cover);
    cover->width = SMOKE_COVER_SIDE;
    cover->height = SMOKE_COVER_SIDE;
    for (int y = 0; y < SMOKE_COVER_SIDE; y++) {
        for (int x = 0; x < SMOKE_COVER_SIDE; x++) {
            cover->pixels[y * SKIFF_COVER_WIDTH + x] = skiff_cover_rgb565(0xFF, 0, 0);
        }
    }
    skiff_psp_ui_begin_frame(&platform->ui);
    skiff_psp_ui_publish(cover);
    skiff_psp_ui_cover(&platform->ui, SMOKE_COVER_X, SMOKE_COVER_Y, cover);
    skiff_psp_ui_end_frame(&platform->ui);
    const uint32_t *frame = skiff_psp_ui_drawn_frame(&platform->ui);
    int red = 0;
    for (int y = 0; y < SMOKE_COVER_SIDE; y++) {
        for (int x = 0; x < SMOKE_COVER_SIDE; x++) {
            const uint32_t pixel =
                frame[(SMOKE_COVER_Y + y) * SKIFF_PSP_UI_BUFFER_WIDTH + SMOKE_COVER_X + x];
            red += (pixel & SMOKE_RGB_MASK) == SMOKE_RED;
        }
    }
    const uint32_t beside =
        frame[SMOKE_COVER_Y * SKIFF_PSP_UI_BUFFER_WIDTH + SMOKE_COVER_X + SMOKE_COVER_SIDE];
    skiff_psp_ui_present(&platform->ui);
    free(cover);
    const int ok =
        red == SMOKE_COVER_SIDE * SMOKE_COVER_SIDE && (beside & SMOKE_RGB_MASK) != SMOKE_RED;
    char line[SKIFF_TEXT_MAX];
    snprintf(line, sizeof line, "cover texture: %d of %d pixels red, beside it %08lx: %s", red,
             SMOKE_COVER_SIDE * SMOKE_COVER_SIDE, (unsigned long)beside, ok ? "ok" : "FAILED");
    skiff_psp_report_line_offscreen(&s->report, line);
    return ok;
}
#endif

#ifndef SKIFF_APP_SMOKE
/* All pointers required by LoadExec now refer to main's stack or static data.
 * Reopen after teardown to catch removal, replacement or a suspend during shutdown. */
static int handoff(skiff_launch_target *target, skiff_psp_firmware fw) {
    skiff_psp_launch plan;
    skiff_storage *storage = NULL;
    if (!skiff_psp_launch_prepare(&plan, fw, target->path,
                                  target->format == SKIFF_ROMM_FORMAT_PBP)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    int err = skiff_psp_storage_create(&storage);
    if (err == SKIFF_OK) {
        err = skiff_launch_validate(storage, target);
#ifdef SKIFF_FIELD_TEST
        if (err == SKIFF_OK) {
            err = skiff_field_check(storage, target);
        }
#endif
        skiff_storage_destroy(storage);
    }
    if (err != SKIFF_OK) {
        return err;
    }
    if (sceIoSync(target->path[0] == 'e' ? "ef0:" : "ms0:", 0) < 0 ||
        skiff_psp_resume_pending(NULL) || skiff_psp_exit_requested() ||
        target->suspends != (uint32_t)skiff_psp_power_events_now().suspends) {
        return SKIFF_ERR_STORAGE_IO;
    }
    return skiff_psp_launch_execute(&plan);
}

static void launch_failed(int code, int released) {
    const int es =
        skiff_language_from_psp(skiff_psp_ui_system_language()) == SKIFF_LANGUAGE_SPANISH;
    pspDebugScreenInit();
    pspDebugScreenPrintf(es ? "Skiff\n\nNo se pudo iniciar el juego (0x%08X)\n\n"
                            : "Skiff\n\nCould not start the game (0x%08X)\n\n",
                         (unsigned)code);
    if (released) {
        pspDebugScreenPrintf(es ? "START  Volver a Instalados\n" : "START  Return to Installed\n");
    }
    pspDebugScreenPrintf(es ? "HOME   Salir\n" : "HOME   Quit\n");
    int armed = 0;
    while (!skiff_psp_exit_requested()) {
        SceCtrlData pad;
        if (released && sceCtrlPeekBufferPositive(&pad, 1) > 0) {
            if (!(pad.Buttons & PSP_CTRL_START)) {
                armed = 1;
            } else if (armed) {
                return;
            }
        }
        sceDisplayWaitVblankStart();
    }
}

/* Without the app there is no GU screen: say why on the debug screen until the player quits. */
static void show_failure(skiff_err err) {
    char line[SKIFF_TEXT_MAX];
    (void)skiff_error_line(skiff_language_from_psp(skiff_psp_ui_system_language()), err, line,
                           sizeof line);
    pspDebugScreenInit();
    pspDebugScreenPrintf("Skiff %s\n\n%s\n\nPress HOME to quit.\n", skiff_version_string(), line);
    while (!skiff_psp_exit_requested()) {
        sceDisplayWaitVblankStart();
    }
}
#endif

int main(int argc, char *argv[]) {
    /* Static: the system writes into the dialog's parameters while it runs. */
    static skiff_psp_app platform;
    static skiff_psp_dialog dialog;
    skiff_psp_install_callbacks();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
#ifdef SKIFF_APP_SMOKE
    static smoke s;
    skiff_psp_report_open(&s.report, argc > 0 ? argv[0] : NULL);
    skiff_psp_report_line_offscreen(&s.report, "Skiff app smoke test");
#endif

#ifndef SKIFF_APP_SMOKE
    const skiff_psp_firmware fw = skiff_psp_launch_probe();
#ifdef SKIFF_FIELD_TEST
    /* Hold L at boot to check the no-launch UI in the other language.
     * This can only remove capabilities. Entropy detection is independent. */
    SceCtrlData boot_pad;
    const int limited =
        sceCtrlPeekBufferPositive(&boot_pad, 1) > 0 && (boot_pad.Buttons & PSP_CTRL_LTRIGGER);
#endif
    skiff_launch_target target;
    int recover = 0;
restart:
    memset(&platform, 0, sizeof platform);
    memset(&dialog, 0, sizeof dialog);
    int launching = 0;
#endif
    skiff_err err = skiff_psp_app_start(&platform, argc > 0 ? argv[0] : NULL, &dialog);
#ifdef SKIFF_FIELD_TEST
    if (err == SKIFF_OK) {
        err = skiff_storage_roots_init(FIELD_DATA, FIELD_APP, &platform.roots);
    }
#endif
    if (err == SKIFF_OK) {
        skiff_app_config config = skiff_psp_app_config(&platform);
#ifndef SKIFF_APP_SMOKE
        config.launch_psp = fw.inferno != 0;
        config.launch_ps1 = fw.pops;
        config.offline_grace_ms = 1200;
        config.recover_offline = recover;
#ifdef SKIFF_FIELD_TEST
        if (limited) {
            config.launch_psp = config.launch_ps1 = 0;
            config.language = config.language == SKIFF_LANGUAGE_SPANISH ? SKIFF_LANGUAGE_ENGLISH
                                                                        : SKIFF_LANGUAGE_SPANISH;
        }
#endif
#endif
#ifdef SKIFF_DIAGNOSTICS
        config.diagnostics = 1;
#endif
        const skiff_app_env env = skiff_psp_app_env(&platform);
        err = skiff_app_create(&config, &env, &platform.app);
    }
    if (err != SKIFF_OK) {
#ifdef SKIFF_APP_SMOKE
        char line[SKIFF_TEXT_MAX];
        snprintf(line, sizeof line, "start: %s (%d)", skiff_err_name(err), (int)err);
        skiff_psp_report_line(&s.report, line);
        skiff_psp_report_line(&s.report, SMOKE_FAIL_MARKER);
        skiff_psp_report_close(&s.report);
#else
        show_failure(err);
#endif
        sceKernelExitGame();
        return 1;
    }

    while (!skiff_psp_exit_requested() && !skiff_app_quit_requested(platform.app) &&
           !platform.dialog_stuck) {
#ifdef SKIFF_APP_SMOKE
        smoke_frame(&s, skiff_psp_app_step(&platform));
        if (s.done) {
            break;
        }
#else
#ifdef SKIFF_FIELD_TEST
        const skiff_app_view *view = skiff_psp_app_step(&platform);
        if (view->screen == SKIFF_APP_SCREEN_MESSAGE) {
            (void)skiff_field_warning(&platform, view);
        }
#else
        (void)skiff_psp_app_step(&platform);
#endif
        if (skiff_app_launch_target(platform.app, &target)) {
            launching = 1;
#ifdef SKIFF_FIELD_TEST
            skiff_log_write(skiff_app_log(platform.app), SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                            "field: TLS %d, worker %d, recovery %d", platform.tls_started,
                            platform.worker.started, recover);
#endif
            skiff_log_write(skiff_app_log(platform.app), SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                            "launch: ARK %d.%d, exports %02X, format %d, %llu bytes", fw.major,
                            fw.minor, fw.exports, (int)target.format,
                            (unsigned long long)target.size);
            break;
        }
#endif
    }

#ifdef SKIFF_APP_SMOKE
    if (s.ok) {
        s.ok = smoke_calls(&s, &platform);
    }
    if (s.ok) {
        s.ok = smoke_saves(&s, &platform);
    }
    if (s.ok) {
        s.ok = smoke_cover(&s, &platform);
    }
#endif
    const int released = skiff_psp_app_finish(&platform);
#ifdef SKIFF_APP_SMOKE
    pspDebugScreenInit();
    skiff_psp_report_line(&s.report, released ? "teardown: everything released"
                                              : "teardown: left to the process exit");
    skiff_psp_report_line(&s.report, s.ok && released ? SMOKE_OK_MARKER : SMOKE_FAIL_MARKER);
    skiff_psp_report_close(&s.report);
#else
    if (launching && !skiff_psp_exit_requested()) {
        const int result = released ? handoff(&target, fw) : SKIFF_ERR_STORAGE_IO;
        launch_failed(result, released);
        if (released && !skiff_psp_exit_requested()) {
            recover = 1;
            goto restart;
        }
    }
#endif
    sceKernelExitGame();
    return 0;
}
