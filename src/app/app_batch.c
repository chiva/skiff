/*
 * "Download all": START on the favourites, or on an open collection, checks every game of the list,
 * then asks to queue what fits. The pages, the free space and the queueing run on the browsing
 * thread, one call at a time, so the screen never waits for RomM or the Memory Stick; the screen's
 * thread only sorts each page's games as it arrives (memory lookups) and asks.
 *
 * A game is left out when it is installed, changed in RomM (replacing stays a choice made game by
 * game), already in Downloads, or one Skiff cannot install. The rest are taken in name order while
 * they fit the queue (SKIFF_JOBS_MAX unfinished), installed.json (SKIFF_INSTALL_RECORDS_MAX
 * records, those queued downloads will need included) and the free space (with the downloads still
 * to come and SKIFF_STORAGE_FREE_MARGIN_BYTES); what does not fit is counted and said, never
 * queued.
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "app_internal.h"

/* The placeholders a confirmation line fills, as text. */
#define NUMBER_TEXT_MAX 24

static void end_batch(skiff_app *app) {
    app->batch.step = BATCH_NONE;
    app->dirty = 1;
}

void app_batch_start(skiff_app *app) {
    /* Not while a round of games sent from RomM may still take room the batch would count. */
    if (app->batch.step != BATCH_NONE || app_sends_taking_room(app)) {
        return;
    }
    /* The batch's calls are the only ones while it runs: a library page still on its way is
     * dropped (its error would otherwise show over the batch), and loads again afterwards. */
    if (app_call_busy(app) && app->call.kind == CALL_PAGE) {
        app_call_abandon(app);
    }
    if (app->request == REQUEST_PAGE) {
        app->request = REQUEST_NONE;
    }
    if (app->failed_request == REQUEST_PAGE) {
        app->failed_request = REQUEST_NONE;
    }
    app_batch *batch = &app->batch;
    app_batch_reset(app, batch);
    app_current_list(app, &batch->filter, &batch->collection_id);
    if (app->source == SOURCE_COLLECTIONS) {
        app_fit(app, app_collection_name(app, &app->collection), SKIFF_APP_LABEL_WIDTH, batch->name,
                sizeof batch->name);
    }
    batch->step = BATCH_SCANNING;
    app->dirty = 1;
    char list[APP_LIST_NAME_MAX];
    app_list_name(batch->filter, batch->collection_id, list, sizeof list);
    skiff_log_write(app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                    "download all of %s: room for %zu downloads, %zu records", list,
                    batch->queue_room, batch->record_room);
}

void app_batch_cancel(skiff_app *app) {
    if (app->batch.step == BATCH_NONE || app->batch.step == BATCH_QUEUEING) {
        return;
    }
    if (app_call_busy(app) &&
        (app->call.kind == CALL_BATCH_PAGE || app->call.kind == CALL_BATCH_SPACE)) {
        app_call_abandon(app);
    }
    skiff_log_write(app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG, "download all: stopped");
    end_batch(app);
}

void app_batch_update(skiff_app *app) {
    const app_batch *batch = &app->batch;
    if (app_call_busy(app) || (batch->step != BATCH_SCANNING && batch->step != BATCH_SPACE)) {
        return;
    }
    /* A lost network is joined again; the player starts the batch again from there. */
    if (!app->net_joined) {
        end_batch(app);
        app_connect_begin(app, CONNECT_NETWORK);
        return;
    }
    if (batch->step == BATCH_SCANNING) {
        app_scope(app);
        app->call.filter = batch->filter;
        app->call.collection_id = batch->collection_id;
        app->call.with_files = 1;
        app->call.page_index = batch->next_page;
        app_call_start(app, CALL_BATCH_PAGE);
        return;
    }
    app->call.storage = app->config.storage;
    app->call.roots = app->config.roots;
    app->call.free_bytes = 0;
    app_call_start(app, CALL_BATCH_SPACE);
}

void app_batch_reset(skiff_app *app, app_batch *batch) {
    memset(batch, 0, offsetof(app_batch, games));
    memset(batch->covers, 0, sizeof batch->covers);
    app_queue_refresh(app);
    const size_t unfinished = app_queue_unfinished(app);
    batch->queue_room = unfinished < SKIFF_JOBS_MAX ? SKIFF_JOBS_MAX - unfinished : 0;
    batch->record_room = app_installed_records_free(app);
}

app_batch_outcome app_batch_take(skiff_app *app, app_batch *batch,
                                 const skiff_romm_rom_summary *rom) {
    /* Offset pages can repeat a game when the list changes while it is read: once is enough, and a
     * second copy must not take room another game could use. */
    for (size_t i = 0; i < batch->count; i++) {
        if (batch->games[i].id == rom->id) {
            return OUTCOME_REPEATED;
        }
    }
    /* An empty file is refused by the queue, and would take the whole batch down with it. */
    const skiff_installer *installer = app_installer_for(app, rom->platform_id);
    const skiff_install_support support = skiff_install_check(installer, rom, &rom->file);
    /* A game stored as CHD comes converted when the heartbeat says RomM converts downloads: a
     * list has no download_formats, and a RomM that will not convert it fails its job (221). */
    const int installable =
        rom->has_file && rom->file.size > 0 && rom->file.size <= SKIFF_STORAGE_MAX_FILE_BYTES &&
        (support == SKIFF_INSTALL_SUPPORTED || support == SKIFF_INSTALL_NEEDS_UNPACKING ||
         (support == SKIFF_INSTALL_NEEDS_CONVERSION && app->server.conversion_enabled));
    if (!installable) {
        batch->refused++;
        return OUTCOME_REFUSED;
    }
    if (app_queue_job_for(app, rom->id) != NULL) {
        batch->queued++;
        return OUTCOME_QUEUED;
    }
    app_lock_manifest(app);
    const skiff_install_state state = skiff_install_state_of(app->manifest, rom);
    app_unlock_manifest(app);
    if (state == SKIFF_INSTALL_INSTALLED) {
        batch->installed++;
        return OUTCOME_INSTALLED;
    }
    if (state == SKIFF_INSTALL_CHANGED) {
        batch->changed++;
        return OUTCOME_CHANGED;
    }
    if (batch->count >= batch->queue_room) {
        batch->over_queue++;
        return OUTCOME_OVER_QUEUE;
    }
    if (batch->count >= batch->record_room) {
        batch->over_records++;
        return OUTCOME_OVER_RECORDS;
    }
    /* A CHD comes as a CSO, whose size only its download tells: reckoned (the first format the
     * installer asks for, as the queue run plans it); so is a zipped game, beside its zip. */
    batch->game_bytes[batch->count] = skiff_install_needed_bytes(
        rom->file.size,
        skiff_install_format_for(installer, rom->file.file_name, SKIFF_INSTALL_ANY_FORMAT),
        skiff_install_unpacks(installer, rom->file.file_name));
    batch->games[batch->count++] = *rom;
    return OUTCOME_TAKEN;
}

void app_batch_page_done(skiff_app *app) {
    app_batch *batch = &app->batch;
    const app_call *call = &app->call;
    const skiff_err err = call->err;
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_DEBUG : SKIFF_LOG_ERROR,
                    SKIFF_APP_LOG_TAG, "download all: page %llu, %zu of %llu: %s (%d)",
                    (unsigned long long)call->page_index, err == SKIFF_OK ? call->page.count : 0,
                    (unsigned long long)(err == SKIFF_OK ? call->page.total : 0),
                    skiff_err_name(err), (int)err);
    if (batch->step != BATCH_SCANNING) {
        return;
    }
    if (err != SKIFF_OK) {
        end_batch(app);
        app_network_failed(app, err);
        app_show_error(app, err, NULL, MESSAGE_BACK, MESSAGE_NONE, SKIFF_TEXT_OK,
                       SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    for (size_t i = 0; i < call->page.count; i++) {
        if (app_batch_take(app, batch, &call->page.items[i]) == OUTCOME_TAKEN) {
            char *target = batch->covers[batch->count - 1];
            target[0] = 0;
            if (strlen(call->page.covers[i]) < sizeof batch->covers[0]) {
                memcpy(target, call->page.covers[i], strlen(call->page.covers[i]) + 1);
            }
        }
    }
    batch->total = call->page.total;
    batch->seen += call->page.count;
    batch->next_page++;
    /* The list may change meanwhile: an empty page ends it too. */
    if (call->page.count == 0 || batch->seen >= batch->total) {
        batch->step = BATCH_SPACE;
    }
    app->dirty = 1;
}

/* Keeps the longest run of chosen games, in order, that fits the free space. */
static void fit_space(app_batch *batch) {
    batch->bytes = 0;
    if (!batch->free_known) {
        for (size_t i = 0; i < batch->count; i++) {
            batch->bytes += batch->game_bytes[i];
        }
        return;
    }
    const uint64_t reserved = batch->pending_bytes + SKIFF_STORAGE_FREE_MARGIN_BYTES;
    const uint64_t room = batch->free_bytes > reserved ? batch->free_bytes - reserved : 0;
    size_t fits = 0;
    while (fits < batch->count && batch->game_bytes[fits] <= room - batch->bytes) {
        batch->bytes += batch->game_bytes[fits];
        fits++;
    }
    batch->over_space = batch->count - fits;
    batch->count = fits;
}

/* "{1} ..." with count, and a second placeholder when the line has one. */
static size_t add_line(const skiff_app *app, char lines[][SKIFF_TEXT_MAX], size_t capacity,
                       size_t used, skiff_text_id id, size_t count, const char *second) {
    if (count == 0 || used >= capacity) {
        return used;
    }
    char number[NUMBER_TEXT_MAX];
    snprintf(number, sizeof number, "%zu", count);
    const char *args[] = {number, second};
    app_format(app, id, args, second != NULL ? 2 : 1, lines[used]);
    return used + 1;
}

size_t app_batch_lines(const skiff_app *app, char lines[][SKIFF_TEXT_MAX], size_t capacity) {
    const app_batch *batch = &app->batch;
    size_t used = 0;
    char size[SKIFF_APP_DETAIL_MAX];
    if (batch->count > 0 && capacity > 0) {
        char number[NUMBER_TEXT_MAX];
        snprintf(number, sizeof number, "%zu", batch->count);
        app_format_bytes(app, batch->bytes, size, sizeof size);
        if (batch->filter == SKIFF_ROMM_LIST_FAVOURITES) {
            const char *args[] = {number, size};
            app_format(app, SKIFF_TEXT_BATCH_QUESTION, args, 2, lines[used++]);
        } else {
            const char *args[] = {number, batch->name, size};
            app_format(app, SKIFF_TEXT_BATCH_QUESTION_COLLECTION, args, 3, lines[used++]);
        }
    } else if (capacity > 0) {
        snprintf(lines[used++], SKIFF_TEXT_MAX, "%s", app_text(app, SKIFF_TEXT_BATCH_NOTHING));
    }
    if (app->browser.mixed && batch->count && used < capacity) {
        size_t at = 0;
        lines[used][0] = 0;
        for (int p = 0; p < APP_PLATFORM_COUNT; p++) {
            for (size_t i = 0; i < batch->count; i++) {
                if (app->platforms[p].id == batch->games[i].platform_id) {
                    at += (size_t)snprintf(lines[used] + at, SKIFF_TEXT_MAX - at, "%s%s",
                                           at ? " / " : "", app_platform_label(p));
                    break;
                }
            }
        }
        used++;
    }
    char queue_max[NUMBER_TEXT_MAX];
    snprintf(queue_max, sizeof queue_max, "%d", SKIFF_JOBS_MAX);
    char records_max[NUMBER_TEXT_MAX];
    snprintf(records_max, sizeof records_max, "%d", SKIFF_INSTALL_RECORDS_MAX);
    app_format_bytes(app, batch->free_bytes, size, sizeof size);
    used = add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_INSTALLED, batch->installed, NULL);
    used = add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_QUEUED, batch->queued, NULL);
    used = add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_CHANGED, batch->changed, NULL);
    used = add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_REFUSED, batch->refused, NULL);
    used = add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_OVER_QUEUE, batch->over_queue,
                    queue_max);
    used = add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_OVER_RECORDS, batch->over_records,
                    records_max);
    used =
        add_line(app, lines, capacity, used, SKIFF_TEXT_BATCH_OVER_SPACE, batch->over_space, size);
    return used;
}

void app_batch_fit(skiff_app *app, app_batch *batch, skiff_err free_err, uint64_t free_bytes) {
    /* What unfinished downloads still need, as the queue stands now: one that finished while the
     * list was read is already in the free space. */
    app_queue_refresh(app);
    batch->pending_bytes = app_queue_unfinished_bytes(app);
    /* A Memory Stick that cannot say is not held against the batch: each download checks room. */
    batch->free_known = free_err == SKIFF_OK;
    batch->free_bytes = batch->free_known ? free_bytes : 0;
    fit_space(batch);
}

void app_batch_space_done(skiff_app *app) {
    app_batch *batch = &app->batch;
    const app_call *call = &app->call;
    if (batch->step != BATCH_SPACE) {
        return;
    }
    app_batch_fit(app, batch, call->err, call->free_bytes);
    skiff_log_write(app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                    "download all: %llu checked, %zu to download (%llu bytes); "
                    "installed %zu, queued %zu, changed %zu, refused %zu, over queue %zu, over "
                    "records %zu, over space %zu; free space %s",
                    (unsigned long long)batch->seen, batch->count, (unsigned long long)batch->bytes,
                    batch->installed, batch->queued, batch->changed, batch->refused,
                    batch->over_queue, batch->over_records, batch->over_space,
                    skiff_err_name(call->err));
    if (batch->count == 0) {
        char lines[SKIFF_APP_LINES_MAX][SKIFF_TEXT_MAX];
        const size_t count = app_batch_lines(app, lines, SKIFF_APP_LINES_MAX);
        end_batch(app);
        app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, lines[0], MESSAGE_BACK,
                      SKIFF_APP_SCREEN_LIBRARY);
        for (size_t i = 1; i < count; i++) {
            app_message_add(app, lines[i]);
        }
        return;
    }
    batch->step = BATCH_CONFIRMING;
    app_confirm(app, SKIFF_TEXT_BATCH_QUESTION, CONFIRM_DOWNLOAD_ALL, 0);
}

void app_batch_confirmed(skiff_app *app) {
    app_batch *batch = &app->batch;
    if (batch->step != BATCH_CONFIRMING || app_call_busy(app)) {
        return;
    }
    const skiff_err worker = app_start_worker(app);
    if (worker != SKIFF_OK) {
        end_batch(app);
        app_show_error(app, worker, NULL, MESSAGE_BACK, MESSAGE_NONE, SKIFF_TEXT_OK,
                       SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    batch->step = BATCH_QUEUEING;
    app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
    app->call.app = app;
    app_call_start(app, CALL_BATCH_QUEUE);
}

/* ---- On the browsing thread ---- */

/* What planning's taken hook reads. */
typedef struct promise_ctx {
    const skiff_app *app;
    const app_batch *batch;
} promise_ctx;

/* skiff_install_plan_download()'s taken hook: a target an unfinished job uses, or one planned for
 * an earlier game of this batch (two games whose safe names are the same). */
static int promised(void *ctx, const char *logical_path) {
    const promise_ctx *promise = ctx;
    const skiff_app *app = promise->app;
    const app_batch *batch = promise->batch;
    char path[SKIFF_STORAGE_PATH_MAX];
    if (skiff_storage_resolve(&app->config.roots, logical_path, path, sizeof path) != SKIFF_OK) {
        return 1;
    }
    for (size_t i = 0; i < batch->listed_count; i++) {
        if (app_job_unfinished(&batch->listed[i]) && app_same_path(batch->listed[i].target, path)) {
            return 1;
        }
    }
    for (size_t i = 0; i < batch->request_count; i++) {
        if (app_same_path(batch->requests[i].target, path)) {
            return 1;
        }
    }
    return 0;
}

/* The folder of every platform the batch's games go to (a game sent from RomM may be of any),
 * made once each. */
static skiff_err make_target_dirs(skiff_app *app, const app_batch *batch) {
    const skiff_installer *made[APP_PLATFORM_COUNT] = {NULL};
    size_t made_count = 0;
    for (size_t i = 0; i < batch->count; i++) {
        const skiff_installer *installer = app_installer_for(app, batch->games[i].platform_id);
        size_t seen = 0;
        while (seen < made_count && made[seen] != installer) {
            seen++;
        }
        if (installer == NULL || seen < made_count || made_count == APP_PLATFORM_COUNT) {
            continue;
        }
        char folder[SKIFF_STORAGE_PATH_MAX];
        skiff_err err =
            skiff_storage_resolve(&app->config.roots, installer->target_dir, folder, sizeof folder);
        if (err == SKIFF_OK) {
            err = skiff_storage_mkdirs(app->config.storage, folder);
        }
        if (err != SKIFF_OK) {
            return err;
        }
        made[made_count++] = installer;
    }
    return SKIFF_OK;
}

skiff_err app_batch_queue_run(skiff_app *app, app_batch *batch) {
    /* The queue first: a job that finishes after this is listed as unfinished (its target stays
     * promised), and its record is in the snapshot below. */
    batch->listed_count = skiff_jobs_list(app->jobs, batch->listed, SKIFF_JOBS_MAX);
    batch->request_count = 0;
    batch->added = 0;
    batch->plan_failures = 0;
    batch->plan_error = SKIFF_OK;
    skiff_err err = make_target_dirs(app, batch);
    /* Planned against a copy: planning checks the Memory Stick for every game, and the screen's
     * thread takes the manifest lock to draw the library. */
    skiff_install_manifest *snapshot = NULL;
    if (err == SKIFF_OK) {
        err = skiff_install_manifest_create(&snapshot);
    }
    if (err != SKIFF_OK) {
        return err;
    }
    app_lock_manifest(app);
    *snapshot = *app->manifest;
    app_unlock_manifest(app);
    promise_ctx promise = {.app = app, .batch = batch};
    /* The requests point into games[] and plans[]. */
    for (size_t i = 0; i < batch->count; i++) {
        const skiff_romm_rom_summary *rom = &batch->games[i];
        skiff_install_plan *plan = &batch->plans[i];
        /* The game's own platform's installer (a game sent from RomM may be of any), and the
         * first format it asks for: only the heartbeat said RomM converts. */
        const skiff_installer *installer = app_installer_for(app, rom->platform_id);
        const skiff_romm_format format =
            skiff_install_format_for(installer, rom->file.file_name, SKIFF_INSTALL_ANY_FORMAT);
        const skiff_err planned =
            skiff_install_plan_download(installer, rom, &rom->file, format, &app->config.roots,
                                        snapshot, app->config.storage, promised, &promise, plan);
        const skiff_err listed =
            planned == SKIFF_OK
                ? skiff_install_unpack_extensions(installer, rom->file.file_name,
                                                  batch->unpack_extensions[i],
                                                  sizeof batch->unpack_extensions[i])
                : planned;
        batch->planned[i] = listed == SKIFF_OK;
        batch->plan_errors[i] = listed;
        if (!batch->planned[i]) {
            if (batch->plan_failures++ == 0) {
                batch->plan_error = listed;
            }
            continue;
        }
        batch->requests[batch->request_count++] = (skiff_job_request){
            .rom_id = rom->id,
            .title = app_rom_name(rom),
            .cover = batch->covers[i],
            .file_name = rom->file.file_name,
            .format = format,
            /* A sent PS1 disc's cue sheet, one of its ROM's several (app_sends.c). */
            .file_id = rom->multiple_files ? rom->file.id : 0,
            .target = plan->path,
            .size = rom->file.size,
            .has_crc32 = rom->file.has_crc32,
            .crc32 = rom->file.crc32,
            .replace_target = plan->replaces_own,
            .own_folder = installer->folder_file_name != NULL,
            .replace_size = plan->own_size,
            .unpack_extensions = batch->unpack_extensions[i],
        };
    }
    skiff_install_manifest_destroy(snapshot);
    return skiff_jobs_add_many(app->jobs, batch->requests, batch->request_count, batch->ids,
                               &batch->added);
}

/* ---- Back on the screen's thread ---- */

void app_batch_queued(skiff_app *app) {
    app_batch *batch = &app->batch;
    const skiff_err err = app->call.err;
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                    "download all: queued %zu of %zu (%zu planned, first failure %s): "
                    "%s (%d)",
                    batch->added, batch->count, batch->request_count,
                    skiff_err_name(batch->plan_error), skiff_err_name(err), (int)err);
    end_batch(app);
    app_queue_refresh(app);
    if (err != SKIFF_OK) {
        app_show_error(app, err, NULL, MESSAGE_BACK, MESSAGE_NONE, SKIFF_TEXT_OK,
                       SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    char added[NUMBER_TEXT_MAX];
    snprintf(added, sizeof added, "%zu", batch->added);
    char chosen[NUMBER_TEXT_MAX];
    snprintf(chosen, sizeof chosen, "%zu", batch->count);
    const char *args[] = {added, chosen};
    char text[SKIFF_TEXT_MAX];
    if (batch->added == batch->count) {
        app_format(app, SKIFF_TEXT_BATCH_ADDED, args, 1, text);
        app_note(app, text);
        return;
    }
    /* Each reason a game was left out, so a full queue is never blamed for another failure. */
    app_format(app, SKIFF_TEXT_BATCH_ADDED_SOME, args, 2, text);
    app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, text, MESSAGE_BACK, SKIFF_APP_SCREEN_LIBRARY);
    char lines[2][SKIFF_TEXT_MAX];
    char sentence[SKIFF_TEXT_MAX];
    (void)skiff_error_line(app->config.language, batch->plan_error, sentence, sizeof sentence);
    size_t used = add_line(app, lines, 2, 0, SKIFF_TEXT_BATCH_LEFT_FULL,
                           batch->request_count - batch->added, NULL);
    used =
        add_line(app, lines, 2, used, SKIFF_TEXT_BATCH_LEFT_ERROR, batch->plan_failures, sentence);
    for (size_t i = 0; i < used; i++) {
        app_message_add(app, lines[i]);
    }
}
