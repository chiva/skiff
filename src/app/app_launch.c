#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "skiff/disc_image.h"

#include "app_internal.h"

enum { ARK_PATH_BYTES = 256, DRAIN_TIMEOUT_MS = 15000 };

static skiff_romm_format image_format(const char *path) {
    const char *part = strchr(path, '/');
    if (!part || !part[1]) {
        return SKIFF_ROMM_FORMAT_STORED;
    }
    const char *leaf = strchr(++part, '/');
    if (!strncmp(path, "ps1games:/", sizeof "ps1games:/" - 1) && leaf && leaf != part &&
        !strcasecmp(leaf, "/EBOOT.PBP")) {
        return SKIFF_ROMM_FORMAT_PBP;
    }
    const char *ext = strrchr(part, '.');
    if (strncmp(path, "games:/", sizeof "games:/" - 1) != 0 || leaf || !ext || ext == part) {
        return SKIFF_ROMM_FORMAT_STORED;
    }
    if (!strcasecmp(ext, ".iso")) {
        return SKIFF_ROMM_FORMAT_ISO;
    }
    if (!strcasecmp(ext, ".cso")) {
        return SKIFF_ROMM_FORMAT_CSO;
    }
    return !strcasecmp(ext, ".zso") ? SKIFF_ROMM_FORMAT_ZSO : SKIFF_ROMM_FORMAT_STORED;
}

/* A remote id can name several records after a rename. Only the Installed browser
 * knows which of those paths the player actually selected. */
static app_primary resolve(skiff_app *app, const skiff_romm_rom_summary *rom, const char *selected,
                           skiff_launch_target *target) {
    const skiff_install_record *match = NULL;
    app_lock_manifest(app);
    for (size_t i = 0; i < app->manifest->count; ++i) {
        const skiff_install_record *r = &app->manifest->records[i];
        if (r->rom_id != rom->id || (selected && strcmp(selected, r->path) != 0)) {
            continue;
        }
        if (match) {
            app_unlock_manifest(app);
            return PRIMARY_UNSUPPORTED;
        }
        match = r;
    }
    skiff_install_record local;
    if (match) {
        local = *match;
    }
    app_unlock_manifest(app);
    if (!match) {
        return PRIMARY_NONE;
    }
    const int system = app_local_system(local.path);
    const char *slug = app_platform_slug(system);
    if (!slug || (local.system[0] && strcmp(local.system, slug) != 0) ||
        (rom->platform_id && app->platforms[system].id != rom->platform_id)) {
        return PRIMARY_UNSUPPORTED;
    }
    if (system >= 2) {
        return PRIMARY_INFORMATION;
    }
    target->format = image_format(local.path);
    target->size = local.size;
    const skiff_storage_roots *roots = &app->config.roots;
    char roundtrip[SKIFF_STORAGE_PATH_MAX];
    if (target->format == SKIFF_ROMM_FORMAT_STORED || !target->size ||
        skiff_storage_resolve(roots, local.path, target->path, sizeof target->path) != SKIFF_OK ||
        strlen(target->path) >= ARK_PATH_BYTES ||
        skiff_storage_logical_path(roots, target->path, roundtrip, sizeof roundtrip) != SKIFF_OK ||
        strcmp(roundtrip, local.path) != 0 ||
        (!strncasecmp(target->path, roots->app, strlen(roots->app)) &&
         target->path[strlen(roots->app)] == '/')) {
        return PRIMARY_UNSUPPORTED;
    }
    const int available =
        target->format == SKIFF_ROMM_FORMAT_PBP ? app->config.launch_ps1 : app->config.launch_psp;
    return available ? PRIMARY_PLAY : PRIMARY_FIRMWARE;
}

static app_primary resolve_game(skiff_app *app, skiff_launch_target *target) {
    return resolve(app, &app->rom.summary, app->browser.installed ? app->browser.location : NULL,
                   target);
}

int app_playable(skiff_app *app, const skiff_romm_rom_summary *rom, const char *path) {
    skiff_launch_target target;
    return (app->offline || !app_queue_job_for(app, rom->id)) &&
           resolve(app, rom, path, &target) == PRIMARY_PLAY;
}

app_primary app_primary_action(skiff_app *app) {
    if (!app->manifest ||
        (!app->has_rom && !app->browser.local_detail && !app->browser.installed)) {
        return PRIMARY_NONE;
    }
    const skiff_job *job = app_queue_job_for(app, app->rom.summary.id);
    if (job && !app->offline && job->state != SKIFF_JOB_FAILED) {
        return PRIMARY_PROGRESS;
    }
    skiff_launch_target target;
    app_primary action = resolve_game(app, &target);
    if (action == PRIMARY_NONE && app->has_rom && app_details_refusal(app) == SKIFF_TEXT_COUNT) {
        action = PRIMARY_DOWNLOAD;
    }
    if (app->launch.missing && action == PRIMARY_PLAY) {
        return PRIMARY_MISSING;
    }
    return job && action == PRIMARY_DOWNLOAD ? PRIMARY_PROGRESS : action;
}

const char *app_primary_label(const skiff_app *app, app_primary action) {
    switch (action) {
    case PRIMARY_PLAY:
        return app_words(app, "Play", "Jugar");
    case PRIMARY_DOWNLOAD:
        return app_text(app, SKIFF_TEXT_DOWNLOAD);
    case PRIMARY_PROGRESS:
        return app_words(app, "Progress", "Progreso");
    case PRIMARY_MISSING:
        if (app->has_rom && app_details_refusal(app) == SKIFF_TEXT_COUNT) {
            return app_words(app, "Download again", "Descargar de nuevo");
        }
        return app_words(app, "Missing file", "Falta el archivo");
    case PRIMARY_FIRMWARE:
    case PRIMARY_UNSUPPORTED:
        return app_words(app, "Why unavailable?", "¿Por qué?");
    case PRIMARY_INFORMATION:
        return app_words(app, "Installation", "Instalación");
    case PRIMARY_NONE:
        break;
    }
    return "";
}

skiff_err skiff_launch_validate(skiff_storage *storage, const skiff_launch_target *target) {
    if (!storage || !target || !target->size || !target->path[0]) {
        return SKIFF_ERR_INVALID_ARG;
    }
    skiff_storage_info info;
    skiff_err err = skiff_storage_stat(storage, target->path, &info);
    if (err != SKIFF_OK) {
        return err;
    }
    if (info.is_dir || info.size != target->size) {
        return SKIFF_ERR_ROMM_CONVERTED_DAMAGED;
    }
    return skiff_disc_image_check(storage, target->path, info.size, target->format);
}

static void notice(skiff_app *app, const char *message) {
    app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, message, MESSAGE_BACK, SKIFF_APP_SCREEN_DETAILS);
}

void app_primary_select(skiff_app *app) {
    switch (app_primary_action(app)) {
    case PRIMARY_PLAY:
        app_launch_begin(app, 0);
        break;
    case PRIMARY_MISSING:
        if (!app->has_rom || app_details_refusal(app) != SKIFF_TEXT_COUNT) {
            notice(app, app_words(app, "File missing. Connect to download again.",
                                  "Falta el archivo. Conecta para descargarlo de nuevo."));
            break;
        }
        app_download(app);
        break;
    case PRIMARY_DOWNLOAD:
        app_download(app);
        break;
    case PRIMARY_FIRMWARE:
        notice(app, app_words(app, "Playing this game requires compatible ARK-4 or ARK-5 firmware.",
                              "Para jugar necesitas una versión compatible de ARK-4 o ARK-5."));
        break;
    case PRIMARY_UNSUPPORTED:
        notice(app,
               app_words(app, "Cannot identify a supported installation. Check Installed games.",
                         "No se identifica una instalación compatible. Revisa Instalados."));
        break;
    case PRIMARY_INFORMATION: {
        char text[SKIFF_TEXT_MAX];
        app_lock_manifest(app);
        const skiff_install_record *r =
            app->browser.installed
                ? skiff_install_manifest_find_path(app->manifest, app->browser.location)
                : skiff_install_manifest_find_rom(app->manifest, app->rom.summary.id);
        snprintf(text, sizeof text, "%s %.*s",
                 app_words(app, "Open in an emulator:", "Abre con un emulador:"),
                 (int)sizeof text - 32, r ? r->path : "");
        app_unlock_manifest(app);
        notice(app, text);
        break;
    }
    case PRIMARY_PROGRESS:
    case PRIMARY_NONE:
        break;
    }
}

static int active(const skiff_app *app) {
    for (size_t i = 0; i < app->queue.count; ++i) {
        if (app->queue.jobs[i].state == SKIFF_JOB_ACTIVE) {
            return 1;
        }
    }
    return 0;
}

void app_launch_begin(skiff_app *app, int pause) {
    if (!app->jobs || app_primary_action(app) != PRIMARY_PLAY) {
        return;
    }
    if (app->preferences_pending || app->call.kind == CALL_PREFERENCES) {
        notice(app, app_words(app, "Wait for settings to finish saving.",
                              "Espera a que se guarden los ajustes."));
        return;
    }
    if (app_saves_busy(app) || app_saves_blocked(app) == SAVES_UNRECOVERED) {
        notice(app, app_words(app, "Finish save sync or recovery before playing.",
                              "Termina la sincronización o recuperación antes de jugar."));
        return;
    }
    const app_call_kind kind = app->call.kind;
    /* Claims run every few seconds without the player asking: Play drops one rather than wait. */
    const int sends_droppable = app_sends_droppable(app);
    if ((app->sends.round && !sends_droppable) || app->edit != EDIT_NONE ||
        app->batch.step != BATCH_NONE ||
        (!sends_droppable && kind != CALL_NONE && kind != CALL_COVER && kind != CALL_ROM &&
         kind != CALL_FREE_SPACE && kind != CALL_PAGE && kind != CALL_PREVIEW)) {
        notice(app, app_words(app, "Wait for the current operation to finish.",
                              "Espera a que termine la operación actual."));
        return;
    }
    app_queue_refresh(app);
    if (!pause && app->worker_running) {
        int waiting = 0;
        for (size_t i = 0; i < app->queue.count; ++i) {
            const skiff_job *job = &app->queue.jobs[i];
            if (job->state == SKIFF_JOB_ACTIVE &&
                (job->format != SKIFF_ROMM_FORMAT_STORED || job->unpack_extensions[0])) {
                notice(app, app_words(app, "Wait for conversion or installation to finish.",
                                      "Espera a que termine la conversión o instalación."));
                return;
            }
            waiting |= job->state == SKIFF_JOB_ACTIVE || job->state == SKIFF_JOB_QUEUED;
        }
        if (waiting) {
            app_pause_panel(app);
            return;
        }
    }
    if (!skiff_jobs_hold(app->jobs, pause)) {
        notice(app, app_words(app, "Wait for the download or installation to finish.",
                              "Espera a que termine la descarga o instalación."));
        return;
    }
    if (resolve_game(app, &app->launch.target) != PRIMARY_PLAY) {
        skiff_jobs_release(app->jobs);
        return;
    }
    app->launch.target.suspends = app->suspends_seen;
    app->launch.cancel = 0;
    app->launch.pending = 1;
    app->launch.started = app_now(app);
    if (!app->has_rom && app->browser.installed) {
        /* If a metadata fetch was interrupted, Back still returns to usable local details. */
        app->browser.local_detail = 1;
    }
    app->request = REQUEST_NONE;
    app_call_abandon(app);
    app_note(app, app_words(app, "Preparing game...", "Preparando juego..."));
}

static void abort_launch(skiff_app *app) {
    skiff_jobs_release(app->jobs);
    app->launch.pending = 0;
    app->note.text[0] = 0;
    app->dirty = 1;
}

skiff_err app_launch_run(skiff_app *app) {
    skiff_err err = skiff_jobs_barrier(app->jobs);
    if (err != SKIFF_OK) {
        return err;
    }
    /* A finished download could not be saved in installed.json: tried again now that the worker is
     * held, as the Memory Stick may be back. */
    if (app->install_error != SKIFF_OK) {
        app->install_error = app_save_installed(app);
        if (app->install_error != SKIFF_OK) {
            return SKIFF_ERR_STORAGE_IO;
        }
    }
    return skiff_launch_validate(app->config.storage, &app->launch.target);
}

void app_launch_done(skiff_app *app) {
    const skiff_err err = app->call.err;
    if (app->config.diagnostics) {
        skiff_log_write(app->log, SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                        "validation: ROM %llu, %s (%d), cancelled %d",
                        (unsigned long long)app->rom.summary.id, skiff_err_name(err), (int)err,
                        app->launch.cancel);
    }
    if (app->launch.cancel) {
        abort_launch(app);
        return;
    }
    if (err == SKIFF_OK && app->launch.target.suspends == app->suspends_seen) {
        app->launch.ready = 1;
        return;
    }
    abort_launch(app);
    if (err == SKIFF_ERR_STORAGE_NOT_FOUND) {
        app->launch.missing = 1;
        notice(app, app_words(app, "The installed game file is missing.",
                              "Falta el archivo del juego instalado."));
    } else if (err == SKIFF_ERR_ROMM_CONVERTED_DAMAGED) {
        notice(app, app_words(app, "The installed file changed or is damaged.",
                              "El archivo instalado ha cambiado o está dañado."));
    } else {
        notice(app, app_words(app, "Could not safely start the game. Check storage and retry.",
                              "No se pudo iniciar el juego. Revisa el almacenamiento."));
    }
}

void app_launch_update(skiff_app *app, unsigned actions) {
    if ((actions & SKIFF_UI_ACTION_BACK) || app->launch.target.suspends != app->suspends_seen ||
        app_now(app) - app->launch.started >= DRAIN_TIMEOUT_MS) {
        if (app->call.kind == CALL_LAUNCH) {
            app->launch.cancel = 1;
            return;
        }
        abort_launch(app);
        app_note(app, app_words(app, "Launch cancelled", "Inicio cancelado"));
    } else if (!app_call_busy(app) && !active(app)) {
        app_call_start(app, CALL_LAUNCH);
    }
}

int skiff_app_launch_target(const skiff_app *app, skiff_launch_target *out) {
    if (!app || !out || !app->launch.ready) {
        return 0;
    }
    *out = app->launch.target;
    return 1;
}
