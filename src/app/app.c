#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "skiff/version.h"

#include "app_internal.h"

/* ---- Small helpers ---- */

int64_t app_now(const skiff_app *app) { return app->env.now_ms(app->env.ctx); }

static int has_locks(const skiff_app *app) { return app->config.lock != NULL; }

void app_lock_manifest(skiff_app *app) {
    if (has_locks(app)) {
        app->config.lock(app->config.manifest_lock);
    }
}

void app_unlock_manifest(skiff_app *app) {
    if (has_locks(app)) {
        app->config.unlock(app->config.manifest_lock);
    }
}

static void log_free_space(skiff_app *app, skiff_err err, int64_t elapsed_ms) {
    skiff_log_write(app->log, SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                    "free space: %llu MiB in %lld ms: %s (%d)",
                    (unsigned long long)(app->free_known ? app->free_bytes / APP_BYTES_PER_MIB : 0),
                    (long long)elapsed_ms, skiff_err_name(err), (int)err);
}

/* A first count can take seconds. Even a later query may queue behind a
 * download write. Only probe on the caller, keeping the last value on screen. */
void app_free_space_start(skiff_app *app) {
    if (app_call_busy(app)) {
        app->free_wanted = 1;
        return;
    }
    app->free_wanted = 0;
    app->call.storage = app->config.storage;
    app->call.roots = app->config.roots;
    app->call.now_ms = app->env.now_ms;
    app->call.clock_ctx = app->env.ctx;
    app->call.free_bytes = 0;
    app->call.free_space_ms = 0;
    app->free_pending = 1;
    app_call_start(app, CALL_FREE_SPACE);
}

void app_free_space_done(skiff_app *app) {
    const skiff_err err = app->call.err;
    app->free_pending = 0;
    app->free_known = err == SKIFF_OK;
    app->free_bytes = app->free_known ? app->call.free_bytes : 0;
    log_free_space(app, err, app->call.free_space_ms);
    app->dirty = 1;
}

void app_set_screen(skiff_app *app, skiff_app_screen screen) {
    if (app->screen != screen) {
        app->browser.panel = PANEL_NONE;
    }
    app->screen = screen;
    app->dirty = 1;
    app->free_wanted = !app->free_pending &&
                       (screen == SKIFF_APP_SCREEN_DETAILS || screen == SKIFF_APP_SCREEN_SETTINGS);
}

static void show_note(skiff_app *app, skiff_text_id named, const char *text) {
    snprintf(app->note.text, sizeof app->note.text, "%s", text);
    app->note.named = named;
    app->note_until_ms = app_now(app) + SKIFF_APP_NOTE_MS;
    app->dirty = 1;
}

void app_note(skiff_app *app, const char *text) { show_note(app, SKIFF_TEXT_COUNT, text); }

void app_note_named(skiff_app *app, skiff_text_id id, const char *name) {
    show_note(app, id, name);
}

static size_t wrap_into(skiff_app *app, const char *text) {
    app_message *message = &app->message;
    const size_t room = SKIFF_APP_LINES_MAX - message->line_count;
    const size_t added = skiff_app_wrap(text, SKIFF_APP_TEXT_WIDTH, app->env.measure, app->env.ctx,
                                        &message->lines[message->line_count], room);
    message->line_count += added;
    return added;
}

static void message_begin(skiff_app *app, skiff_text_id title, app_message_action ok,
                          app_message_action other, skiff_text_id other_label,
                          skiff_app_screen back) {
    memset(&app->message, 0, sizeof app->message);
    app->message.title = title;
    app->message.ok = ok;
    app->message.other = other;
    app->message.other_label = other_label;
    app->message.back = back;
}

void app_message_add(skiff_app *app, const char *text) {
    (void)wrap_into(app, text);
    app->dirty = 1;
}

void app_show_text(skiff_app *app, skiff_text_id title, const char *text, app_message_action ok,
                   skiff_app_screen back) {
    message_begin(app, title, ok, MESSAGE_NONE, SKIFF_TEXT_OK, back);
    wrap_into(app, text);
    app_set_screen(app, SKIFF_APP_SCREEN_MESSAGE);
}

void app_show_error(skiff_app *app, skiff_err err, const skiff_config_issue *issue,
                    app_message_action ok, app_message_action other, skiff_text_id other_label,
                    skiff_app_screen back) {
    message_begin(app, SKIFF_TEXT_TITLE_ERROR, ok, other, other_label, back);
    char line[SKIFF_TEXT_MAX];
    (void)skiff_error_line(app->config.language, err, line, sizeof line);
    wrap_into(app, line);
    if (issue != NULL && issue->key[0] != '\0') {
        char number[16];
        snprintf(number, sizeof number, "%d", issue->line);
        if (issue->line > 0) {
            const char *args[] = {number, issue->section, issue->key};
            app_format(app, SKIFF_TEXT_CONFIG_ISSUE, args, 3, line);
        } else {
            const char *args[] = {issue->section, issue->key};
            app_format(app, SKIFF_TEXT_CONFIG_MISSING, args, 2, line);
        }
        wrap_into(app, line);
    }
    skiff_log_write(app->log, SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG, "shown: %s (%d)",
                    skiff_err_name(err), (int)err);
    app_set_screen(app, SKIFF_APP_SCREEN_MESSAGE);
}

void app_confirm(skiff_app *app, skiff_text_id question, app_confirm_action action, uint32_t job) {
    app->confirm = action;
    app->confirm_text = question;
    app->confirm_job = job;
    app_set_screen(app, SKIFF_APP_SCREEN_CONFIRM);
}

/* ---- config.ini ---- */

static skiff_err config_path(const skiff_app *app, char *out, size_t size) {
    return skiff_storage_resolve(&app->config.roots, APP_CONFIG_FILE, out, size);
}

static void register_secrets(skiff_app *app) {
    if (strlen(app->settings.token) >= SKIFF_LOG_SECRET_MIN) {
        (void)skiff_log_add_secret(app->log, app->settings.token);
    }
    /* A shorter value cannot be found reliably; registering it would withhold every line. */
    for (size_t i = 0; i < app->settings.header_count; i++) {
        if (strlen(app->settings.headers[i].value) >= SKIFF_LOG_SECRET_MIN) {
            (void)skiff_log_add_secret(app->log, app->settings.headers[i].value);
        }
    }
}

static skiff_err save_config(skiff_app *app, const char *text, size_t length, const char *owner) {
    char path[SKIFF_STORAGE_PATH_MAX];
    skiff_err err = config_path(app, path, sizeof path);
    if (err == SKIFF_OK) {
        const int64_t started = app_now(app);
        err = skiff_config_save(app->config.storage, path, text, length);
        if (app->config.diagnostics) {
            skiff_log_write(app->log, SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                            "config write: %s %lld ms, result %d", owner,
                            (long long)(app_now(app) - started), (int)err);
        }
    }
    if (err != SKIFF_OK) {
        skiff_log_write(app->log, SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                        "config.ini not saved: %s (%d)", skiff_err_name(err), (int)err);
    }
    return err;
}

static skiff_err replace_config(skiff_app *app, const char *text, size_t length, int preference) {
    skiff_config parsed;
    skiff_err err = skiff_config_parse(text, length, &parsed, NULL);
    if (err == SKIFF_OK && !preference) {
        /* Account and connection changes must be durable before taking effect.
         * They also persist any preferences still waiting for the caller. */
        err = app->call.kind == CALL_PREFERENCES ? SKIFF_ERR_STORAGE_IO
                                                 : save_config(app, text, length, "UI");
    }
    if (err != SKIFF_OK) {
        return err;
    }
    if (text != app->config_text) {
        memmove(app->config_text, text, length);
    }
    app->config_text[length] = '\0';
    app->config_length = length;
    app->settings = parsed;
    app->preferences_pending = preference;
    if (!preference) {
        register_secrets(app);
    }
    return SKIFF_OK;
}

skiff_err app_config_replace(skiff_app *app, const char *text, size_t length) {
    return replace_config(app, text, length, 0);
}

skiff_err app_config_set(skiff_app *app, const char *section, const char *key, const char *value,
                         skiff_config_issue *issue) {
    size_t length = 0;
    const skiff_err err =
        skiff_config_set(app->config_text, app->config_length, section, key, value, app->edit_text,
                         sizeof app->edit_text, &length, issue);
    if (err != SKIFF_OK) {
        return err;
    }
    return replace_config(app, app->edit_text, length, strcmp(section, "ui") == 0);
}

/* While the caller is busy, newer edits collapse into one validated document.
 * The current transaction keeps its own immutable copy until the completion poll. */
static void start_preferences(skiff_app *app) {
    if (!app->preferences_pending || app_call_busy(app) || app->launch.pending ||
        app->edit != EDIT_NONE) {
        return;
    }
    memcpy(app->call.preferences, app->config_text, app->config_length + 1);
    app->preferences_pending = 0;
    app_call_start(app, CALL_PREFERENCES);
}

skiff_err app_preferences_run(skiff_app *app) {
    const char *text = app->call.preferences;
    return save_config(app, text, strlen(text), "caller");
}

void app_preferences_done(skiff_app *app) {
    memset(app->call.preferences, 0, sizeof app->call.preferences);
    if (app->call.err != SKIFF_OK && !app->preferences_pending) {
        app_note(app, app_words(app, "Settings changed but could not be saved",
                                "Cambios aplicados, pero no se pudieron guardar"));
    }
}

/* ---- Startup ---- */

static skiff_err start_log(skiff_app *app) {
    char path[SKIFF_STORAGE_PATH_MAX];
    skiff_err err = skiff_storage_resolve(&app->config.roots, APP_LOG_FILE, path, sizeof path);
    if (err != SKIFF_OK) {
        return err;
    }
    const skiff_log_config log_config = {
        .storage = app->config.storage,
        .path = path,
        .level = app->config.diagnostics ? SKIFF_LOG_DEBUG : app->settings.log_level,
        .clock = app->config.clock,
        .clock_ctx = app->config.clock_ctx,
        .lock = app->config.lock,
        .unlock = app->config.unlock,
        .lock_ctx = app->config.log_lock,
    };
    return skiff_log_create(&log_config, &app->log);
}

/*
 * Records a finished install and saves installed.json. The UI reads the manifest under its lock
 * while it draws, so the lock is held only to change it and copy it; the copy is saved without it
 * (only this thread saves while the worker runs). Without memory for the copy the record stays in
 * memory and the next save writes it.
 */
static skiff_err record_and_save(skiff_app *app, const skiff_install_record *record,
                                 const char *path) {
    skiff_install_manifest *snapshot = NULL;
    const skiff_err copy_err = skiff_install_manifest_create(&snapshot);
    app_lock_manifest(app);
    skiff_err err = skiff_install_manifest_record(app->manifest, record);
    if (err == SKIFF_OK && copy_err == SKIFF_OK) {
        *snapshot = *app->manifest;
    }
    app_unlock_manifest(app);
    if (err == SKIFF_OK) {
        err = copy_err;
    }
    if (err == SKIFF_OK) {
        err = skiff_install_manifest_save(snapshot, app->config.storage, path);
    }
    if (err == SKIFF_OK) {
        /* A damaged file set aside by this save is not set aside again. */
        app_lock_manifest(app);
        app->manifest->set_aside_damaged = snapshot->set_aside_damaged;
        app_unlock_manifest(app);
    }
    skiff_install_manifest_destroy(snapshot);
    return err;
}

static void on_downloaded(void *ctx, const skiff_job *job, const skiff_jobs_installed *file) {
    skiff_app *app = ctx;
    skiff_install_record record;
    memset(&record, 0, sizeof record);
    skiff_err err = skiff_storage_logical_path(&app->config.roots, job->target, record.path,
                                               sizeof record.path);
    char manifest_path[SKIFF_STORAGE_PATH_MAX];
    if (err == SKIFF_OK) {
        err = skiff_storage_resolve(&app->config.roots, APP_MANIFEST_FILE, manifest_path,
                                    sizeof manifest_path);
    }
    if (err == SKIFF_OK) {
        record.rom_id = job->rom_id;
        if (strlen(job->title) < sizeof record.title) {
            memcpy(record.title, job->title, strlen(job->title) + 1);
        }
        memcpy(record.cover, job->cover, sizeof record.cover);
        for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
            const skiff_installer *platform = skiff_install_find_installer(app_platform_slug(i));
            if (platform &&
                !strncmp(record.path, platform->target_dir, strlen(platform->target_dir)) &&
                record.path[strlen(platform->target_dir)] == '/') {
                snprintf(record.system, sizeof record.system, "%s", app_platform_slug(i));
            }
        }
        snprintf(record.file_name, sizeof record.file_name, "%s", job->file_name);
        /* What is on the Memory Stick, which Skiff compares its own copy against later. */
        record.size = file->size;
        record.has_crc32 = 1;
        record.crc32 = file->crc32;
        /* RomM's file is not what is on the Memory Stick: converted, or unpacked from its
         * archive. */
        if (job->format != SKIFF_ROMM_FORMAT_STORED || job->unpack_extensions[0] != '\0') {
            record.has_source = 1;
            record.source_size = job->size;
            record.has_source_crc32 = job->has_crc32;
            record.source_crc32 = job->crc32;
        }
        if (app->config.clock == NULL ||
            app->config.clock(app->config.clock_ctx, &record.installed_ms) == 0) {
            record.installed_ms = 0;
        }
        err = record_and_save(app, &record, manifest_path);
    }
    app->install_error = err;
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_WARN, SKIFF_APP_LOG_TAG,
                    "job %u installed as %s: %s (%d)", (unsigned)job->id, record.path,
                    skiff_err_name(err), (int)err);
}

static skiff_err start_queue(skiff_app *app) {
    char path[SKIFF_STORAGE_PATH_MAX];
    const skiff_err err =
        skiff_storage_resolve(&app->config.roots, APP_QUEUE_FILE, path, sizeof path);
    if (err != SKIFF_OK) {
        return err;
    }
    const skiff_jobs_config jobs_config = {
        .storage = app->config.storage,
        .path = path,
        .log = app->log,
        .lock = app->config.lock,
        .unlock = app->config.unlock,
        .lock_ctx = app->config.jobs_lock,
        .save_lock_ctx = app->config.jobs_save_lock,
        .downloaded = on_downloaded,
        .downloaded_ctx = app,
    };
    return skiff_jobs_create(&jobs_config, &app->jobs);
}

static void start_manifest(skiff_app *app) {
    char path[SKIFF_STORAGE_PATH_MAX];
    skiff_install_load_result result = SKIFF_INSTALL_NO_MANIFEST;
    skiff_err err = skiff_storage_resolve(&app->config.roots, APP_MANIFEST_FILE, path, sizeof path);
    if (err == SKIFF_OK) {
        err = skiff_install_manifest_load(app->manifest, app->config.storage, path, &result);
    }
    size_t forgotten = 0;
    if (err == SKIFF_OK) {
        err = skiff_install_manifest_reconcile(app->manifest, app->config.storage,
                                               &app->config.roots, &forgotten);
    }
    if (err == SKIFF_OK && forgotten > 0) {
        err = skiff_install_manifest_save(app->manifest, app->config.storage, path);
    }
    app->forgotten = forgotten > 0;
    if (result == SKIFF_INSTALL_DAMAGED) {
        skiff_log_write(app->log, SKIFF_LOG_WARN, SKIFF_APP_LOG_TAG,
                        "installed.json could not be read; it is kept as %s%s",
                        SKIFF_INSTALL_MANIFEST_NAME, SKIFF_INSTALL_DAMAGED_SUFFIX);
    }
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_WARN, SKIFF_APP_LOG_TAG,
                    "installed.json: %zu game(s), %zu gone: %s (%d)", app->manifest->count,
                    forgotten, skiff_err_name(err), (int)err);
}

/* Only the browsing thread touches startup data until the completion poll.
 * The UI continues presenting its already-built starting view. */
skiff_err app_start_run(skiff_app *app) {
    char path[SKIFF_STORAGE_PATH_MAX];
    skiff_config_issue issue;
    memset(&issue, 0, sizeof issue);
    skiff_err config_err = config_path(app, path, sizeof path);
    if (config_err == SKIFF_OK) {
        config_err = skiff_config_load(app->config.storage, path, app->config_text,
                                       sizeof app->config_text, &app->config_length);
    }
    if (config_err == SKIFF_OK) {
        config_err =
            skiff_config_parse(app->config_text, app->config_length, &app->settings, &issue);
    }
    if (config_err != SKIFF_OK) {
        /* Parsing leaves the defaults, so the log still starts at its usual level. */
        (void)skiff_config_parse("", 0, &app->settings, NULL);
    }
    skiff_err err = start_log(app);
    if (err != SKIFF_OK) {
        return err;
    }
    skiff_log_write(
        app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG, "Skiff %s, language %d, log %s",
        skiff_version_string(), (int)app->config.language,
        skiff_log_level_name(app->config.diagnostics ? SKIFF_LOG_DEBUG : app->settings.log_level));
    if (config_err != SKIFF_OK) {
        skiff_log_write(app->log, SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                        "config.ini line %d [%s] %s: %s (%d)", issue.line, issue.section, issue.key,
                        skiff_err_name(config_err), (int)config_err);
        app->call.startup_issue = issue;
        return config_err;
    }
    if (app->settings.unknown_count > 0) {
        skiff_log_write(app->log, SKIFF_LOG_WARN, SKIFF_APP_LOG_TAG,
                        "config.ini: %d unknown key(s), the first line %d [%s] %s",
                        app->settings.unknown_count, app->settings.first_unknown.line,
                        app->settings.first_unknown.section, app->settings.first_unknown.key);
    }
    register_secrets(app);
    app->profile = app->settings.network_profile;
    err = start_queue(app);
    if (err == SKIFF_OK) {
        err = skiff_install_manifest_create(&app->manifest);
    }
    if (err != SKIFF_OK) {
        return err;
    }
    start_manifest(app);
    app->call.startup_recovery = app_saves_start(app);
    return SKIFF_OK;
}

void app_start_done(skiff_app *app) {
    if (app->call.err != SKIFF_OK) {
        app_show_error(app, app->call.err, &app->call.startup_issue, MESSAGE_QUIT, MESSAGE_NONE,
                       SKIFF_TEXT_OK, SKIFF_APP_SCREEN_STARTING);
        return;
    }
    app_queue_refresh(app);
    const skiff_err recovered = app->call.startup_recovery;
    if (recovered == SKIFF_ERR_STORAGE_SAVE_RESTORE_FINISHED ||
        recovered == SKIFF_ERR_STORAGE_SAVE_RESTORE_UNFINISHED) {
        char line[SKIFF_TEXT_MAX];
        (void)skiff_error_line(app->config.language, recovered, line, sizeof line);
        app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, line, MESSAGE_START_CONTINUE,
                      SKIFF_APP_SCREEN_STARTING);
        return;
    }
    app_start_continue(app);
}

void app_start_continue(skiff_app *app) {
    /* After start()'s own files: while the count holds the Memory Stick, this thread's reads wait
     * behind it (S1 on 443d32d: the count off the screen's thread, but installed.json's read
     * after it still held a frame for 3.3 s). */
    if (!app->free_known && !app->free_pending) {
        app_free_space_start(app);
    }
    if (app->forgotten) {
        app_note(app, app_words(app, "Missing or changed games removed from Installed",
                                "Se omitieron juegos ausentes o modificados"));
    }
    if (!app->config.classic_navigation &&
        (app->offline_requested || app->config.recover_offline || app->settings.start_offline ||
         (app->manifest->count && !app->env.switch_on(app->env.ctx)))) {
        app_offline(app);
        return;
    }
    if (app->config.offline_grace_ms && app->manifest->count) {
        app->join_retry_ms = app_now(app) + app->config.offline_grace_ms;
    }
    if (app->settings.server_url[0] == '\0') {
        app_set_screen(app, SKIFF_APP_SCREEN_SERVER);
        return;
    }
    app_connect_begin(app, CONNECT_NETWORK);
}

/* ---- The worker ---- */

/* The worker's client only builds download URLs and the Authorization header (skiff/jobs.h): it
 * never sends a request. It gets this transport, which refuses one and lives for the program,
 * rather than borrowing the browse transport, which a lost connection replaces. */
static skiff_err refuse_request(skiff_transport *transport, const skiff_http_request *request,
                                skiff_http_response *response) {
    (void)transport;
    (void)request;
    (void)response;
    return SKIFF_ERR_NOT_IMPLEMENTED;
}

static void keep_transport(skiff_transport *transport) { (void)transport; }

static const skiff_transport_ops NO_REQUEST_OPS = {refuse_request, keep_transport};
static skiff_transport no_requests = {&NO_REQUEST_OPS};

skiff_err app_start_worker(skiff_app *app) {
    if (app->worker_running) {
        return SKIFF_OK;
    }
    if (app->jobs == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    app->worker_settings = app->settings;
    skiff_err err = skiff_app_transport_settings_from(&app->worker_settings, &app->config.roots,
                                                      &app->worker_transport);
    if (err == SKIFF_OK) {
        err = skiff_romm_client_init(&app->worker_romm, &no_requests,
                                     app->worker_settings.server_url, app->worker_settings.token);
    }
    if (err == SKIFF_OK) {
        const skiff_app_worker_spec spec = {app->jobs, &app->worker_romm, &app->worker_transport,
                                            app->profile, app->log};
        err = app->env.start_worker(app->env.ctx, &spec);
    }
    app->worker_running = err == SKIFF_OK;
    app->worker_profile = app->profile;
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                    "worker start: %s (%d)", skiff_err_name(err), (int)err);
    return err;
}

int app_stop_worker(skiff_app *app) {
    if (!app->worker_running) {
        return 1;
    }
    const skiff_err err = app->env.stop_worker(app->env.ctx);
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                    "worker stop: %s (%d)", skiff_err_name(err), (int)err);
    if (err != SKIFF_OK) {
        return 0;
    }
    app->worker_running = 0;
    skiff_romm_client_clear(&app->worker_romm);
    return 1;
}

skiff_err app_reset_server(skiff_app *app) {
    skiff_jobs_destroy(app->jobs);
    app->jobs = NULL;
    /* What a running request brings back belongs to the old server. */
    app_call_abandon(app);
    app_drop_client(app);
    app->has_server = 0;
    memset(app->platforms, 0, sizeof app->platforms);
    app_list_platform(app, APP_PLATFORM_FIRST);
    app->total_known = 0;
    app->has_rom = 0;
    /* A cover of the old server's: a ROM of the new one may have the same id. */
    app_art_clear(app);
    app->browser.started = 0;
    app->browser.preloaded = 0;
    memset(app->browser.previews, 0, sizeof app->browser.previews);
    app->browser.panel = PANEL_NONE;
    app->browser.index_valid = 0;
    app->browser.mixed = 0;
    app->browser.installed = 0;
    memset(app->browser.position, 0, sizeof app->browser.position);
    memset(app->browser.system_pos, 0, sizeof app->browser.system_pos);
    app->request = REQUEST_NONE;
    app->failed_request = REQUEST_NONE;
    memset(app->pages, 0, sizeof app->pages);
    /* Another server or token may see other collections, or be allowed to list them. */
    app_collections_forget(app);
    app->batch.step = BATCH_NONE;
    app_sends_reset(app);
    const skiff_err err = start_queue(app);
    memset(app->queue.label_titles, 0, sizeof app->queue.label_titles);
    app_queue_refresh(app);
    return err;
}

/* ---- Public API ---- */

static int env_valid(const skiff_app_env *env) {
    return env->now_ms != NULL && env->measure != NULL && env->switch_on != NULL &&
           env->net_start != NULL && env->net_poll != NULL && env->net_online != NULL &&
           env->net_failed != NULL && env->net_profile != NULL && env->net_profile_name != NULL &&
           env->tls_start != NULL && env->open_transport != NULL && env->random != NULL &&
           env->start_worker != NULL && env->stop_worker != NULL && env->call_start != NULL &&
           env->call_done != NULL && env->call_cancel != NULL && env->suspends != NULL;
}

static int locks_valid(const skiff_app_config *config) {
    const int any = config->lock != NULL || config->unlock != NULL || config->log_lock != NULL ||
                    config->jobs_lock != NULL || config->jobs_save_lock != NULL ||
                    config->manifest_lock != NULL;
    if (!any) {
        return 1;
    }
    const void *const mutexes[] = {config->log_lock, config->jobs_lock, config->jobs_save_lock,
                                   config->manifest_lock};
    for (size_t i = 0; i < 4; i++) {
        for (size_t j = i + 1; j < 4; j++) {
            if (mutexes[i] == mutexes[j]) {
                return 0;
            }
        }
    }
    return config->lock != NULL && config->unlock != NULL && config->log_lock != NULL &&
           config->jobs_lock != NULL && config->jobs_save_lock != NULL &&
           config->manifest_lock != NULL;
}

skiff_err skiff_app_create(const skiff_app_config *config, const skiff_app_env *env,
                           skiff_app **out) {
    if (out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    *out = NULL;
    if (config == NULL || env == NULL || config->storage == NULL || !env_valid(env) ||
        !locks_valid(config)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    skiff_app *app = calloc(1, sizeof *app);
    if (app == NULL) {
        return SKIFF_ERR_NO_MEMORY;
    }
    if (app_saves_create(&app->saves) != SKIFF_OK) {
        free(app);
        return SKIFF_ERR_NO_MEMORY;
    }
    app_art_init(app);
    app->config = *config;
    app->env = *env;
    app->suspends_seen = env->suspends(env->ctx);
    app->installer = skiff_install_find_installer(SKIFF_APP_PLATFORM_SLUG);
    app->dirty = 1;
    app->screen = SKIFF_APP_SCREEN_STARTING;
    skiff_ui_list_init(&app->library, 0, APP_LIBRARY_ROWS);
    skiff_ui_list_init(&app->queue_list, 0, config->classic_navigation ? APP_QUEUE_ROWS : 10);
    skiff_ui_list_init(&app->settings_list, 0, APP_SETTINGS_ROWS);
    *out = app;
    return SKIFF_OK;
}

void skiff_app_destroy(skiff_app *app) {
    if (app == NULL) {
        return;
    }
    /* HOME can stop the caller before it picks up its last request. Both
     * threads have joined here. Only shutdown may flush a pending edit inline. */
    if (app->preferences_pending ||
        (app->call.kind == CALL_PREFERENCES && app->call.err != SKIFF_OK)) {
        (void)save_config(app, app->config_text, app->config_length, "shutdown");
    }
    skiff_romm_pairing_clear(&app->pairing.pairing, NULL);
    skiff_romm_pairing_clear(&app->call.pairing, &app->call.pairing_result);
    app_sends_dropped(app);
    skiff_romm_client_clear(&app->romm);
    skiff_romm_client_clear(&app->worker_romm);
    skiff_transport_destroy(app->transport);
    skiff_jobs_destroy(app->jobs);
    skiff_install_manifest_destroy(app->manifest);
    skiff_log_destroy(app->log);
    app_saves_destroy(app->saves);
    app_art_free(app);
    free(app);
}

static void take_events(skiff_app *app) {
    if (app->jobs == NULL) {
        return;
    }
    skiff_jobs_event event;
    while (skiff_jobs_next_event(app->jobs, &event)) {
        app_queue_event(app, &event);
    }
}

static void message_update(skiff_app *app, unsigned actions) {
    app_message_action action = MESSAGE_NONE;
    if (actions & SKIFF_UI_ACTION_CONFIRM) {
        action = app->message.ok;
    } else if ((actions & SKIFF_UI_ACTION_MENU) && app->message.other != MESSAGE_NONE) {
        action = app->message.other;
    } else if ((actions & SKIFF_UI_ACTION_BACK) &&
               (app->message.ok == MESSAGE_BACK || app->message.other == MESSAGE_BACK)) {
        action = MESSAGE_BACK;
    }
    switch (action) {
    case MESSAGE_BACK:
        /* What failed is given up. */
        app->failed_request = REQUEST_NONE;
        app_set_screen(app, app->message.back);
        break;
    case MESSAGE_RETRY_CONNECT:
        app_connect_begin(app, app->connect);
        break;
    case MESSAGE_RETRY_REQUEST:
        if (!app->net_joined) {
            app_connect_begin(app, CONNECT_NETWORK);
        } else if (app->failed_request == REQUEST_ROM) {
            app_set_screen(app, SKIFF_APP_SCREEN_DETAILS);
            app->request = REQUEST_ROM;
        } else {
            app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
            app->request = REQUEST_PAGE;
            app->request_page = app->failed_page;
        }
        break;
    case MESSAGE_RETRY_WORKER: {
        const skiff_err err = app_start_worker(app);
        if (err != SKIFF_OK) {
            app_show_error(app, err, NULL, MESSAGE_RETRY_WORKER, MESSAGE_QUIT, SKIFF_TEXT_QUIT,
                           SKIFF_APP_SCREEN_LIBRARY);
        } else {
            app_resume_after_connect(app);
        }
        break;
    }
    case MESSAGE_RESUME:
        app_connect_begin(app, app->connect);
        break;
    case MESSAGE_PICK_NETWORK:
        app->profile = 0;
        app_connect_begin(app, CONNECT_NETWORK);
        break;
    case MESSAGE_NOTICE_SEEN: {
        char seen[SKIFF_CONFIG_NOTICE_MAX];
        if (app->server.version_known) {
            snprintf(seen, sizeof seen, "%d.%d", app->server.major, app->server.minor);
        } else {
            snprintf(seen, sizeof seen, "%s", app->server.version);
        }
        const skiff_err err = app_config_set(app, SKIFF_CONFIG_SECTION_SKIFF,
                                             SKIFF_CONFIG_KEY_ROMM_NOTICE, seen, NULL);
        skiff_log_write(app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG, "RomM %s notice seen: %s (%d)",
                        app->server.version, skiff_err_name(err), (int)err);
        app_connect_begin(app, CONNECT_PAIRING);
        break;
    }
    case MESSAGE_NEW_PAIRING:
        if (app->net_joined) {
            app_pair_begin(app);
        } else {
            app->pairing_requested = 1;
            app_connect_begin(app, CONNECT_NETWORK);
        }
        break;
    case MESSAGE_SETTINGS:
        app_set_screen(app, SKIFF_APP_SCREEN_SETTINGS);
        break;
    case MESSAGE_QUIT:
        app->quit = 1;
        break;
    case MESSAGE_START_CONTINUE:
        app_start_continue(app);
        break;
    case MESSAGE_NONE:
        break;
    }
}

static void confirm_update(skiff_app *app, unsigned actions) {
    if (actions & SKIFF_UI_ACTION_BACK) {
        if (app->confirm == CONFIRM_DOWNLOAD_ALL) {
            app_batch_cancel(app);
            app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
            return;
        }
        app_set_screen(app, app->confirm == CONFIRM_REPLACE          ? SKIFF_APP_SCREEN_DETAILS
                            : app->confirm == CONFIRM_CANCEL_JOB     ? SKIFF_APP_SCREEN_QUEUE
                            : app->confirm == CONFIRM_RESTORE_BACKUP ? SKIFF_APP_SCREEN_SAVE_BACKUPS
                                                                     : app->keyboard_from);
        return;
    }
    /* What would change the queue or the server waits while games sent from RomM are queued (well
     * under a second): OK does nothing until then. */
    if (!(actions & SKIFF_UI_ACTION_CONFIRM) ||
        (app_sends_queueing(app) && app->confirm != CONFIRM_RESTORE_BACKUP)) {
        return;
    }
    switch (app->confirm) {
    case CONFIRM_REPLACE:
        app_download_confirmed(app);
        break;
    case CONFIRM_CANCEL_JOB:
        app_cancel_confirmed(app, app->confirm_job);
        break;
    case CONFIRM_SERVER_CHANGE:
        app_server_change_confirmed(app);
        break;
    case CONFIRM_DOWNLOAD_ALL:
        app_batch_confirmed(app);
        break;
    case CONFIRM_RESTORE_BACKUP:
        app_saves_restore_confirmed(app);
        break;
    }
}

static void server_update(skiff_app *app, unsigned actions) {
    if (actions & SKIFF_UI_ACTION_CONFIRM) {
        app->keyboard_from = SKIFF_APP_SCREEN_SERVER;
        app->dialog = SKIFF_APP_DIALOG_KEYBOARD;
        app->dirty = 1;
    }
}

/* Check the preceding tick so the last animated frame is always replaced by
 * the exact resting pose, even when a frame is missed. */
static int moving(const skiff_app_view *v) {
    return v->motion && ((v->moved_ms > 0 && v->now_ms - v->moved_ms < 140) ||
                         (v->menu_ms > 0 && v->now_ms - v->menu_ms < 160) ||
                         (v->shelf_ms > 0 && v->now_ms - v->shelf_ms < 160) ||
                         (v->tinted_ms > 0 && v->now_ms - v->tinted_ms < 200));
}

void skiff_app_update(skiff_app *app, unsigned actions) {
    if (app == NULL || app->quit) {
        return;
    }
    if (app->launch.ready) {
        return;
    }
    if (!app->config.classic_navigation && app->screen == SKIFF_APP_SCREEN_STARTING &&
        (actions & SKIFF_UI_ACTION_EXTRA)) {
        app->offline_requested = 1;
        actions = 0;
    }
    /* Input belongs to the waiting panel, even when the response below
     * opens a choice between two saves or restores the Play button. */
    if (app->view.save_wait) {
        actions &= SKIFF_UI_ACTION_BACK;
    }
    /* A ROM response can add Play, Download or new options this frame.
     * Only accept buttons shown before dispatching that response. */
    if (!app->config.classic_navigation && app->screen == SKIFF_APP_SCREEN_DETAILS &&
        !app->has_rom && !app->browser.local_detail && app->browser.panel == PANEL_NONE) {
        unsigned allowed = SKIFF_UI_ACTION_SELECT;
        for (size_t i = 0; i < app->view.hint_count; ++i) {
            allowed |= app->view.hints[i].action;
        }
        actions &= allowed;
    }
    app->view.redraw = moving(&app->view);
    if (app->dialog != SKIFF_APP_DIALOG_NONE) {
        actions = 0;
    }
    /* Startup owns the new objects, and a queue edit borrows the current game and
     * queue snapshot. Do not refresh either or dispatch another action until the
     * worker publishes its result. The renderer keeps ticking independently. */
    if (app->call.kind == CALL_STARTUP || app->call.kind == CALL_QUEUE_EDIT) {
        app_call_update(app);
        if (app->call.kind == CALL_STARTUP || app->call.kind == CALL_QUEUE_EDIT) {
            if (app->screen == SKIFF_APP_SCREEN_QUEUE &&
                skiff_ui_list_apply(&app->queue_list, actions)) {
                app_view_build(app);
                app_view_set_status(app, app_words(app, "Saving queue...", "Guardando cola..."));
            }
            app->view.now_ms = app_now(app);
            return;
        }
        /* The action belongs to the previous screen. */
        actions = 0;
        take_events(app);
        app_notice_suspend(app);
    } else {
        take_events(app);
        app_notice_suspend(app);
        if (app->call.kind == CALL_LAUNCH) {
            /* Input predates the validation result. Never dismiss a failure on
             * the same frame that creates its message. Back still cancels. */
            if (actions & SKIFF_UI_ACTION_BACK) {
                app->launch.cancel = 1;
            }
            actions = 0;
        }
        app_call_update(app);
    }
    start_preferences(app);
    if (app->launch.pending) {
        if (!app->launch.ready) {
            app_launch_update(app, actions);
        }
        if (app->dirty) {
            app_view_build(app);
            app->dirty = 0;
        }
        app->view.now_ms = app_now(app);
        return;
    }
    if ((actions & SKIFF_UI_ACTION_EXTRA) && app_offline_available(app)) {
        app_offline(app);
        actions = 0;
    }
    if (app->edit != EDIT_NONE && (actions & SKIFF_UI_ACTION_BACK)) {
        /* Still waiting for the caller. Nothing has been committed yet. */
        app->edit = EDIT_NONE;
        app->dirty = 1;
        actions = 0;
    }
    if (app->edit == EDIT_NONE) {
        if (!app->offline) {
            app_batch_update(app);
            app_sends_update(app);
            app_saves_update(app);
        }
    } else {
        actions &= SKIFF_UI_ACTION_UP | SKIFF_UI_ACTION_DOWN | SKIFF_UI_ACTION_PAGE_UP |
                   SKIFF_UI_ACTION_PAGE_DOWN;
    }
    if (app->note.text[0] != '\0' && app_now(app) >= app->note_until_ms) {
        app->note.text[0] = '\0';
        app->dirty = 1;
    }
    if (!app->config.classic_navigation && !app->dialog && app_browser_input(app, actions)) {
        actions = 0;
    }
    switch (app->screen) {
    case SKIFF_APP_SCREEN_STARTING:
        if (app->starting_frames < SKIFF_APP_STARTING_FRAMES) {
            app->starting_frames++;
            app->dirty = 1;
        } else {
            app->call.app = app;
            app->view.now_ms = app_now(app);
            app_call_start(app, CALL_STARTUP);
            return;
        }
        break;
    case SKIFF_APP_SCREEN_SERVER:
        server_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_CONNECTING:
        app_connect_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_PAIR:
        app_pair_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_LIBRARY:
        if (app->config.classic_navigation ||
            (!app->browser.installed && !(app->browser.home && app->browser.shelf == SYSTEMS))) {
            app_library_update(app, actions);
        }
        break;
    case SKIFF_APP_SCREEN_DETAILS:
        app_details_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_QUEUE:
        app_queue_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_SETTINGS:
        app_settings_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_MESSAGE:
        message_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_CONFIRM:
        confirm_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_SAVES:
        app_saves_screen_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_SAVE_BACKUPS:
        app_saves_backups_update(app, actions);
        break;
    case SKIFF_APP_SCREEN_SAVE_CHOICE:
        app_saves_choice_update(app, actions);
        break;
    }
    const int64_t now = app_now(app);
    const int shows_progress =
        app->screen == SKIFF_APP_SCREEN_QUEUE || app->screen == SKIFF_APP_SCREEN_LIBRARY;
    if (shows_progress && app->queue.progress_job != 0 &&
        now - app->last_refresh_ms >= SKIFF_APP_PROGRESS_REFRESH_MS) {
        app->dirty = 1;
    }
    start_preferences(app);
    if (!app->launch.pending && app->free_wanted && app->edit == EDIT_NONE && !app_call_busy(app) &&
        app->request == REQUEST_NONE && !app->dialog) {
        app_free_space_start(app);
    }
    if (!app->launch.pending && !app->config.classic_navigation && app->edit == EDIT_NONE) {
        app_browser_idle(app);
    }
    if (app->dirty) {
        app_view_build(app);
        app->last_refresh_ms = now;
        app->dirty = 0;
    }
    app->view.now_ms = now;
    if (app->edit != EDIT_NONE) {
        if (app_call_busy(app)) {
            if (app->view.redraw) {
                app_view_set_status(app, app_words(app, "Waiting... Back to cancel",
                                                   "Esperando... Volver cancela"));
            }
        } else {
            app_view_set_status(app, app_words(app, "Saving queue...", "Guardando cola..."));
            app->view.redraw = 1;
            app->call.app = app;
            app_call_start(app, CALL_QUEUE_EDIT);
        }
    }
}

const skiff_app_view *skiff_app_view_now(const skiff_app *app) {
    return app != NULL ? &app->view : NULL;
}

void skiff_app_dialog_done(skiff_app *app, skiff_app_dialog_result result, const char *text) {
    if (app == NULL || app->dialog == SKIFF_APP_DIALOG_NONE) {
        return;
    }
    const skiff_app_dialog dialog = app->dialog;
    app->dialog = SKIFF_APP_DIALOG_NONE;
    app->dirty = 1;
    if (dialog == SKIFF_APP_DIALOG_NETWORK) {
        app_network_picked(app, result);
        return;
    }
    if (result == SKIFF_APP_DIALOG_ACCEPTED && text != NULL) {
        app_server_entered(app, text);
    }
}

int skiff_app_quit_requested(const skiff_app *app) { return app != NULL && app->quit; }

skiff_log *skiff_app_log(const skiff_app *app) {
    return app != NULL && app->call.kind != CALL_STARTUP ? app->log : NULL;
}

int skiff_app_downloading(const skiff_app *app) {
    if (app == NULL || !app->worker_running) {
        return 0;
    }
    for (size_t i = 0; i < app->queue.count; i++) {
        const skiff_job_state state = app->queue.jobs[i].state;
        if (state == SKIFF_JOB_QUEUED || state == SKIFF_JOB_ACTIVE) {
            return 1;
        }
    }
    return 0;
}

skiff_err skiff_app_transport_settings_from(const skiff_config *config,
                                            const skiff_storage_roots *roots,
                                            skiff_app_transport_settings *out) {
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    if (config == NULL || roots == NULL || out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    const char *const ca_file =
        config->ca_file[0] != '\0' ? config->ca_file : SKIFF_APP_DEFAULT_CA_FILE;
    const char *const names[] = {ca_file, config->cert_file, config->key_file};
    char *const paths[] = {out->ca_file, out->client_cert, out->client_key};
    for (size_t i = 0; i < 3; i++) {
        if (names[i][0] == '\0') {
            continue;
        }
        char logical[SKIFF_STORAGE_PATH_MAX];
        snprintf(logical, sizeof logical, "%s/%s", SKIFF_STORAGE_ROOT_APP, names[i]);
        const skiff_err err =
            skiff_storage_resolve(roots, logical, paths[i], SKIFF_STORAGE_PATH_MAX);
        if (err != SKIFF_OK) {
            memset(out, 0, sizeof *out);
            return err;
        }
    }
    out->header_count = skiff_config_headers(config, out->headers, SKIFF_CONFIG_HEADERS_MAX);
    return SKIFF_OK;
}
