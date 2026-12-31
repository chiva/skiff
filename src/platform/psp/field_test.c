/* Only the Field Test builds link this file. Synthetic integration downloads must
 * never reach LoadExec, even if a test image has a plausible disc header. */
#include "field_test.h"

#include <pspgu.h>
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "skiff/saves_restore.h"

#include "app_internal.h"
#include "lifecycle.h"
#include "storage_psp.h"

typedef struct field_fixture {
    const char *path;
    size_t size;
    unsigned int crc;
} field_fixture;

static const field_fixture allowed[] = {
#include "field_targets.h"
};

int skiff_field_check(skiff_storage *storage, const skiff_launch_target *target) {
    for (size_t i = 0; i < sizeof allowed / sizeof *allowed; ++i) {
        const field_fixture *f = &allowed[i];
        if (target->size != f->size || strcmp(target->path, f->path)) {
            continue;
        }
        skiff_file *file = NULL;
        if (skiff_storage_open(storage, f->path, SKIFF_FILE_READ, 0, &file) != SKIFF_OK) {
            break;
        }
        unsigned char buffer[4096];
        size_t left = f->size;
        uLong crc = crc32(0, NULL, 0);
        while (left && !skiff_psp_exit_requested() && !skiff_psp_resume_pending(NULL)) {
            size_t got = 0;
            size_t chunk = left < sizeof buffer ? left : sizeof buffer;
            if (skiff_file_read(file, buffer, chunk, &got) != SKIFF_OK || !got) {
                break;
            }
            crc = crc32(crc, buffer, (uInt)got);
            left -= got;
        }
        if (skiff_file_close(file) != SKIFF_OK || left || crc != f->crc) {
            break;
        }
        if (strcmp(f->path, FIELD_DATA "/ISO/Field Recovery.iso") == 0) {
            return FIELD_RECOVERY_CODE;
        }
        return SKIFF_OK;
    }
    return SKIFF_ERR_ROMM_CONVERTED_DAMAGED;
}

/* Only the fixed, offline warning band. No user text, status, QR or game art. */
static int write_warning(FILE *out, const skiff_psp_ui *ui) {
    const uint32_t *frame = skiff_psp_ui_drawn_frame(ui);
    for (int y = 118; y < 142; ++y) {
        if (fwrite(frame + y * SKIFF_PSP_UI_BUFFER_WIDTH, sizeof *frame, SKIFF_PSP_UI_SCREEN_WIDTH,
                   out) != SKIFF_PSP_UI_SCREEN_WIDTH) {
            return 0;
        }
    }
    return 1;
}

int skiff_field_warning(skiff_psp_app *platform, const skiff_app_view *view) {
    static int captured;
    if (captured || !view->redraw || view->screen != SKIFF_APP_SCREEN_MESSAGE ||
        !platform->app->offline || platform->app->rom.summary.id != 990001 ||
        view->line_count != 1 || view->menu_count || view->dialog != SKIFF_APP_DIALOG_NONE ||
        strcmp(view->lines[0], "El archivo instalado ha cambiado o está dañado.")) {
        return 0;
    }
    captured = 1;
    skiff_psp_ui *ui = &platform->ui;
    skiff_psp_ui first = *ui;
    first.draw_buffer ^= 1; /* app_step already presented it. */

    /* Keep the first presentation and a normal redraw in separate VRAM buffers.
     * Do both before any file I/O can evict CPU cache lines. */
    skiff_psp_ui_begin_frame(ui);
    skiff_psp_draw_view(platform, view);
    skiff_psp_ui_end_frame(ui);
    FILE *out = fopen(FIELD_APP "/warning.rgba", "wb");
    int ok = out && write_warning(out, &first) && write_warning(out, ui);

    skiff_psp_ui_begin_frame(ui);
    sceGuTexFlush();
    skiff_psp_draw_view(platform, view);
    skiff_psp_ui_end_frame(ui);
    ok = ok && write_warning(out, ui);
    /* Leave the real first frame visible. Both comparison draws stay offscreen. */
    if (out && fclose(out) != 0) {
        ok = 0;
    }
    skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                    "field: warning capture %s", ok ? "OK" : "failed");
    return ok;
}

#ifdef SKIFF_FIELD_SMOKE
static int restore_fixture(void) {
    skiff_storage *storage = NULL;
    skiff_storage_roots roots;
    if (skiff_storage_roots_init(FIELD_DATA, FIELD_APP, &roots) != SKIFF_OK ||
        skiff_psp_storage_create(&storage) != SKIFF_OK) {
        return 0;
    }
    skiff_saves_restore_report report;
    skiff_err err = skiff_saves_restore(storage, &roots, "app:/restore.zip", "SKIF00002", &report);
    printf("Field restore: %d\n", (int)err);
    skiff_storage_destroy(storage);
    return err == SKIFF_OK && report.folders_replaced == 1;
}

/* No ARK adapter in this binary. Exercise the isolated roots, reconciliation,
 * diagnostics, simulated return and a second offline startup on an emulated stick. */
static skiff_psp_app psp;
static skiff_psp_dialog dialog;

static int run(unsigned selection, skiff_language language) {
    memset(&psp, 0, sizeof psp);
    memset(&dialog, 0, sizeof dialog);
    if (skiff_psp_app_start(&psp, FIELD_APP "/EBOOT.PBP", &dialog) != SKIFF_OK ||
        skiff_storage_roots_init(FIELD_DATA, FIELD_APP, &psp.roots) != SKIFF_OK) {
        return 0;
    }
    skiff_app_config config = skiff_psp_app_config(&psp);
    config.diagnostics = 1;
    config.language = language;
    config.launch_psp = 1;
    config.recover_offline = 1;
    skiff_app_env env = skiff_psp_app_env(&psp);
    if (skiff_app_create(&config, &env, &psp.app) != SKIFF_OK) {
        return 0;
    }
    int ok = 0;
    unsigned moves = selection;
    int submitted = 0;
    skiff_launch_target target;
    for (int i = 0; i < 900; ++i) {
        const skiff_app *app = psp.app;
        unsigned action = 0;
        if (app->screen == SKIFF_APP_SCREEN_LIBRARY) {
            if (!app->offline || app->manifest->count != 4) {
                break;
            }
            if (moves) {
                --moves;
                action = SKIFF_UI_ACTION_RIGHT;
            } else {
                action = SKIFF_UI_ACTION_CONFIRM;
            }
        } else if (app->screen == SKIFF_APP_SCREEN_DETAILS && !submitted) {
            const app_primary want = selection == 3 ? PRIMARY_INFORMATION : PRIMARY_PLAY;
            if (app_primary_action(psp.app) != want) {
                break;
            }
            submitted = 1;
            action = SKIFF_UI_ACTION_CONFIRM;
        } else if (app->screen == SKIFF_APP_SCREEN_MESSAGE) {
            const char *expected = selection == 3                       ? "roms:/nes/"
                                   : language == SKIFF_LANGUAGE_SPANISH ? "dañado"
                                                                        : "damaged";
            const int chart = selection == 2 && language == SKIFF_LANGUAGE_SPANISH;
            if (skiff_field_warning(&psp, skiff_app_view_now(app)) != chart) {
                break;
            }
            for (int tick = 0; tick < 30; ++tick) {
                skiff_psp_app_scripted_step(&psp, 0);
            }
            const skiff_app_view *view = skiff_app_view_now(psp.app);
            for (size_t row = 0; row < view->line_count; ++row) {
                if (strstr(view->lines[row], expected)) {
                    ok = submitted && selection >= 2 && view->screen == SKIFF_APP_SCREEN_MESSAGE;
                }
            }
            printf("Notice: %s (%zu lines)\n", expected, view->line_count);
            break;
        }
        skiff_psp_app_scripted_step(&psp, action);
        if (skiff_app_launch_target(psp.app, &target)) {
            ok = submitted && selection < 2;
            break;
        }
    }
    ok = ok && !psp.tls_started && !psp.worker.started;
    if (!skiff_psp_app_finish(&psp) || !ok) {
        return 0;
    }
    if (selection < 2) {
        skiff_storage *storage = NULL;
        if (skiff_psp_storage_create(&storage) != SKIFF_OK) {
            return 0;
        }
        ok = skiff_launch_validate(storage, &target) == SKIFF_OK &&
             skiff_field_check(storage, &target) == (selection ? SKIFF_OK : FIELD_RECOVERY_CODE);
        target.path[sizeof FIELD_DATA] = 'X';
        ok = ok && skiff_field_check(storage, &target) == SKIFF_ERR_ROMM_CONVERTED_DAMAGED;
        skiff_storage_destroy(storage);
    }
    return ok;
}

int main(void) {
    skiff_psp_install_callbacks();
    int ok = restore_fixture();
    for (unsigned i = 0; ok && i < 4; ++i) {
        ok = run(i, SKIFF_LANGUAGE_ENGLISH);
        printf("Field selection %u: %s\n", i, ok ? "OK" : "FAIL");
    }
    if (ok) {
        ok = run(2, SKIFF_LANGUAGE_SPANISH) && run(3, SKIFF_LANGUAGE_SPANISH);
    }
    printf("SKIFF FIELD SMOKE %s\n", ok ? "OK" : "FAIL");
    sceKernelExitGame();
    return ok ? 0 : 1;
}
#endif
