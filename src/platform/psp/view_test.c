/* Timed, isolated XMB/PPSSPP check. No launcher, worker, remote account or game files.
 * Keep results in RAM until the measured sequence ends. */
#include <pspkernel.h>
#include <psppower.h>
#include <stdio.h>
#include <string.h>

#include "app_internal.h"
#include "app_psp.h"
#include "lifecycle.h"
#include "report.h"

enum { TRIALS = 6 };
#ifdef SKIFF_VIEW_222
#define TEST_DIR "ms0:/PSP/GAME/SkiffView222/"
#define PROGRAM TEST_DIR "EBOOT.PBP"
enum { TEST_CLOCK = 222, SETTLE_US = 10000 };
static int clock_ok = 1;
static int warm_cpu, warm_bus;
static int trial_cpu[TRIALS];
static unsigned clock_samples, clock_misses;
static int clock_result;
static long long setup_us;
#else
#define PROGRAM "ms0:/PSP/GAME/SkiffViewTiming/EBOOT.PBP"
#endif
enum { MOVING, CANCEL, CHANGE, GROUPS };
typedef struct sample {
    unsigned frames, slow;
    long long max_us, update_us;
} sample;

static skiff_psp_app psp;
static skiff_psp_dialog dialog;
static sample samples[GROUPS];
static long long confirm_us[TRIALS];

#ifdef SKIFF_VIEW_222
/* Only the fixed chart is captured. The samples share the gallery's RGBA format.
 * Compare the normal body text with other sizes and fractional baselines on the
 * actual GE, without changing the app or loading another font. */
static int font_chart(void) {
    static const char warning[] = "El archivo instalado ha cambiado o está dañado.";
    static const float sizes[] = {SKIFF_PSP_UI_TEXT_SIZE, 0.5f, 0.55f, 0.625f, 0.65f, 0.7f, 0.75f};
    const skiff_psp_ui *ui = &psp.ui;
    skiff_psp_ui_begin_frame(&psp.ui);
    skiff_psp_ui_rect(ui, 6, 4, 468, 264, 0xff423018U);
    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; ++i) {
        skiff_psp_ui_text(ui, SKIFF_PSP_UI_MARGIN, 20 + 21 * (int)i, sizes[i],
                          SKIFF_PSP_UI_COLOUR_TEXT, warning);
    }
    /* Keep an integer baseline control for the original missing-pixel report. */
    intraFontSetStyle(ui->font, SKIFF_PSP_UI_TEXT_SIZE, SKIFF_PSP_UI_COLOUR_TEXT, 0xff000000U, 0.0f,
                      INTRAFONT_ALIGN_LEFT);
    intraFontPrint(ui->font, SKIFF_PSP_UI_MARGIN, 167.25f, warning);
    intraFontPrint(ui->font, SKIFF_PSP_UI_MARGIN, 188.5f, warning);
    intraFontPrint(ui->font, SKIFF_PSP_UI_MARGIN, 209.0f, warning);
    skiff_psp_ui_text(ui, SKIFF_PSP_UI_MARGIN, 233, 1.0f, SKIFF_PSP_UI_COLOUR_TEXT,
                      "ha habido daño   h ñ n m   ¡España!");
    skiff_psp_ui_text(ui, SKIFF_PSP_UI_MARGIN, 257, SKIFF_PSP_UI_TEXT_SIZE,
                      SKIFF_PSP_UI_COLOUR_TEXT, warning);
    skiff_psp_ui_end_frame(&psp.ui);
    const uint32_t *pixels = skiff_psp_ui_drawn_frame(ui);
    FILE *file = fopen(TEST_DIR "font.rgba", "wb");
    if (!file) {
        return 0;
    }
    int ok = 1;
    for (int y = 0; y < SKIFF_PSP_UI_SCREEN_HEIGHT && ok; ++y) {
        ok = fwrite(pixels + y * SKIFF_PSP_UI_BUFFER_WIDTH, sizeof *pixels,
                    SKIFF_PSP_UI_SCREEN_WIDTH, file) == SKIFF_PSP_UI_SCREEN_WIDTH;
    }
    return fclose(file) == 0 && ok;
}
#endif

static void frame(unsigned action, int group) {
    long long before = psp.stats.last_frame_us;
    skiff_psp_app_scripted_step(&psp, action);
    if (group < 0) {
        return;
    }
#ifdef SKIFF_VIEW_222
    ++clock_samples;
    if (scePowerGetCpuClockFrequency() != TEST_CLOCK ||
        scePowerGetBusClockFrequency() != TEST_CLOCK / 2) {
        ++clock_misses;
    }
#endif
    sample *s = &samples[group];
    long long elapsed = psp.stats.last_frame_us - before;
    ++s->frames;
    if (elapsed >= SKIFF_PSP_APP_SLOW_FRAME_US) {
        ++s->slow;
    }
    if (elapsed > s->max_us) {
        s->max_us = elapsed;
    }
    if (psp.stats.update_us > s->update_us) {
        s->update_us = psp.stats.update_us;
    }
}

static int exercise(void) {
    skiff_app *app = psp.app;
    for (int i = 0; i < 900 && !skiff_psp_exit_requested(); ++i) {
        frame(0, -1);
        if (app->offline && !app_call_busy(app) && app->free_known) {
            break;
        }
    }
    if (!app->offline || app_call_busy(app) || app->screen != SKIFF_APP_SCREEN_LIBRARY ||
        app->manifest->count || app->settings.library_view != SKIFF_CARDS) {
        return 0;
    }
#ifdef SKIFF_VIEW_222
    /* On the PSP-1000 the clock rose between the first and second trials
     * after two seconds of warmup. Wait six seconds before lowering it once. */
    for (int i = 0; i < 360 && !skiff_psp_exit_requested(); ++i) {
        frame(0, -1);
    }
    const long long before = sceKernelGetSystemTimeWide();
    warm_cpu = scePowerGetCpuClockFrequency();
    warm_bus = scePowerGetBusClockFrequency();
    if (warm_cpu > TEST_CLOCK && warm_bus > 0) {
        clock_result = scePowerSetClockFrequency(TEST_CLOCK, TEST_CLOCK, TEST_CLOCK / 2);
        sceKernelDelayThread(SETTLE_US);
    }
    setup_us = sceKernelGetSystemTimeWide() - before;
#endif
    for (unsigned i = 1; i <= 4; ++i) {
        skiff_install_record r = {.rom_id = i, .size = 1024, .installed_ms = i};
        snprintf(r.title, sizeof r.title, "Skiff View %u", i);
        snprintf(r.file_name, sizeof r.file_name, "View%u.iso", i);
        snprintf(r.path, sizeof r.path, "games:/View%u.iso", i);
        if (skiff_install_manifest_record(app->manifest, &r) != SKIFF_OK) {
            return 0;
        }
    }
    app->browser.index_valid = 0;
    app->dirty = 1;
    frame(0, -1);
    for (int trial = 0; trial < TRIALS; ++trial) {
#ifdef SKIFF_VIEW_222
        trial_cpu[trial] = scePowerGetCpuClockFrequency();
        clock_ok &= trial_cpu[trial] == TEST_CLOCK;
#endif
        for (int change = 0; change < 2; ++change) {
            if (skiff_psp_exit_requested()) {
                return 0;
            }
            const int cards = app->settings.library_view == SKIFF_CARDS;
            for (int i = 0; i < 24; ++i) {
                unsigned move = i == 0    ? (cards ? SKIFF_UI_ACTION_RIGHT : SKIFF_UI_ACTION_DOWN)
                                : i == 12 ? (cards ? SKIFF_UI_ACTION_LEFT : SKIFF_UI_ACTION_UP)
                                          : 0;
                frame(move, MOVING);
            }
            frame(SKIFF_UI_ACTION_MENU, MOVING);
            for (int i = 0; i < 10; ++i) {
                frame(0, MOVING);
            }
            if (app->browser.panel != PANEL_BROWSER || app->browser.choice != 0) {
                return 0;
            }
            frame(change ? SKIFF_UI_ACTION_CONFIRM : SKIFF_UI_ACTION_BACK,
                  change ? CHANGE : CANCEL);
            if (change) {
                confirm_us[trial] = psp.stats.update_us;
            }
            for (int i = 0; i < 25 || app_call_busy(app); ++i) {
                if (i >= 300 || skiff_psp_exit_requested()) {
                    return 0;
                }
                frame(0, change ? CHANGE : CANCEL);
            }
            if (app->browser.panel != PANEL_NONE ||
                (int)app->settings.library_view != (trial + change) % 3) {
                return 0;
            }
        }
    }
    return !psp.tls_started && !psp.worker.started;
}

int main(void) {
    skiff_psp_install_callbacks();
    skiff_psp_report report;
    skiff_psp_report_open(&report, PROGRAM);
#ifdef SKIFF_VIEW_222
    const int original = scePowerGetCpuClockFrequency();
    const int bus = scePowerGetBusClockFrequency();
    int chart_ok = 0;
#endif
    int ok = 0;
    if (skiff_psp_app_start(&psp, PROGRAM, &dialog) == SKIFF_OK) {
        skiff_app_config config = skiff_psp_app_config(&psp);
        config.diagnostics = 1;
        config.recover_offline = 1;
        skiff_app_env env = skiff_psp_app_env(&psp);
        if (skiff_app_create(&config, &env, &psp.app) == SKIFF_OK) {
            ok = exercise();
#ifdef SKIFF_VIEW_222
            if (ok && !skiff_psp_exit_requested()) {
                chart_ok = font_chart();
            }
#endif
            ok = skiff_psp_app_finish(&psp) && ok;
        }
    }
    char line[180];
    snprintf(line, sizeof line, "CPU %d MHz, confirm update us: %lld %lld %lld %lld %lld %lld",
             scePowerGetCpuClockFrequency(), confirm_us[0], confirm_us[1], confirm_us[2],
             confirm_us[3], confirm_us[4], confirm_us[5]);
    skiff_psp_report_line_offscreen(&report, line);
#ifdef SKIFF_VIEW_222
    clock_ok &= clock_samples && !clock_misses && clock_result >= 0 &&
                scePowerGetCpuClockFrequency() == TEST_CLOCK;
    snprintf(line, sizeof line,
             "Clock request %d, setup %lld us, off target %u/%u frames, font chart %s",
             clock_result, setup_us, clock_misses, clock_samples, chart_ok ? "OK" : "FAIL");
    skiff_psp_report_line_offscreen(&report, line);
    ok = ok && chart_ok;
    snprintf(line, sizeof line, "After startup CPU/bus %d/%d MHz, trials %d %d %d %d %d %d",
             warm_cpu, warm_bus, trial_cpu[0], trial_cpu[1], trial_cpu[2], trial_cpu[3],
             trial_cpu[4], trial_cpu[5]);
    skiff_psp_report_line_offscreen(&report, line);
    if (original > 0 && bus > 0 &&
        (scePowerGetCpuClockFrequency() != original || scePowerGetBusClockFrequency() != bus)) {
        (void)scePowerSetClockFrequency(original, original, bus);
        sceKernelDelayThread(SETTLE_US);
    }
    const int restored =
        scePowerGetCpuClockFrequency() == original && scePowerGetBusClockFrequency() == bus;
    snprintf(line, sizeof line, "Original CPU/bus %d/%d MHz, 222 MHz samples %s, restored %s",
             original, bus, clock_ok ? "OK" : "FAIL", restored ? "OK" : "FAIL");
    skiff_psp_report_line_offscreen(&report, line);
    ok = ok && clock_ok && restored;
#endif
    static const char *const names[] = {"navigate", "cancel", "change"};
    for (int i = MOVING; i < GROUPS; ++i) {
        const sample *s = &samples[i];
        snprintf(line, sizeof line, "%s frames=%u slow=%u max_us=%lld update_us=%lld", names[i],
                 s->frames, s->slow, s->max_us, s->update_us);
        skiff_psp_report_line_offscreen(&report, line);
    }
    skiff_psp_report_line_offscreen(&report, ok ? "SKIFF VIEW TEST OK" : "SKIFF VIEW TEST FAIL");
    skiff_psp_report_close(&report);
    sceKernelExitGame();
    return ok ? 0 : 1;
}
