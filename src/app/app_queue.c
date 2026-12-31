#include <stdio.h>
#include <string.h>

#include "app_internal.h"

int app_job_unfinished(const skiff_job *job) {
    return job->state == SKIFF_JOB_QUEUED || job->state == SKIFF_JOB_ACTIVE ||
           job->state == SKIFF_JOB_FAILED;
}

int app_same_path(const char *a, const char *b) {
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        const char lower_a = (char)(*a >= 'A' && *a <= 'Z' ? *a - 'A' + 'a' : *a);
        const char lower_b = (char)(*b >= 'A' && *b <= 'Z' ? *b - 'A' + 'a' : *b);
        if (lower_a != lower_b) {
            return 0;
        }
    }
    return *a == *b;
}

size_t app_queue_unfinished(const skiff_app *app) {
    size_t count = 0;
    for (size_t i = 0; i < app->queue.count; i++) {
        count += (size_t)app_job_unfinished(&app->queue.jobs[i]);
    }
    return count;
}

uint64_t app_queue_unfinished_bytes(const skiff_app *app) {
    uint64_t bytes = 0;
    for (size_t i = 0; i < app->queue.count; i++) {
        if (app_job_unfinished(&app->queue.jobs[i])) {
            const skiff_job *job = &app->queue.jobs[i];
            bytes += skiff_install_needed_bytes(job->size, job->format,
                                                job->unpack_extensions[0] != '\0');
        }
    }
    return bytes;
}

const skiff_job *app_queue_job_for(const skiff_app *app, uint64_t rom_id) {
    for (size_t i = 0; i < app->queue.count; i++) {
        if (app->queue.jobs[i].rom_id == rom_id && app_job_unfinished(&app->queue.jobs[i])) {
            return &app->queue.jobs[i];
        }
    }
    return NULL;
}

void app_queue_refresh(skiff_app *app) {
    app_queue_view *queue = &app->queue;
    if (app->jobs == NULL) {
        queue->count = 0;
    } else {
        const size_t count = skiff_jobs_list(app->jobs, queue->jobs, SKIFF_JOBS_MAX);
        queue->count = count < SKIFF_JOBS_MAX ? count : SKIFF_JOBS_MAX;
    }
    skiff_ui_list_set_count(&app->queue_list, queue->count);
    app->dirty = 1;
}

void app_queue_event(skiff_app *app, const skiff_jobs_event *event) {
    app_queue_view *queue = &app->queue;
    const uint64_t now = (uint64_t)app_now(app);
    switch (event->kind) {
    case SKIFF_JOBS_EVENT_STATE:
        if (event->state == SKIFF_JOB_DONE) {
            app->browser.index_valid = 0;
        }
        /* A job that stops leaves its progress and its recovery behind, even one without bytes. */
        if (event->state != SKIFF_JOB_ACTIVE) {
            if (event->job_id == queue->progress_job) {
                queue->progress_job = 0;
            }
            if (queue->has_recovery && queue->recovery.job_id == event->job_id) {
                queue->has_recovery = 0;
            }
        }
        app_queue_refresh(app);
        app_library_refresh_markers(app);
        break;
    case SKIFF_JOBS_EVENT_PROGRESS:
        if (event->job_id != queue->progress_job) {
            /* Its first bytes: whatever held it up before them (RomM converting it) is over. */
            queue->progress_job = event->job_id;
            queue->has_recovery = 0;
            skiff_ui_progress_start(&queue->progress, event->done, event->total, now);
        } else {
            if (event->done > queue->progress.done) {
                queue->has_recovery = 0;
            }
            skiff_ui_progress_update(&queue->progress, event->done, now);
        }
        break;
    case SKIFF_JOBS_EVENT_RECOVERY:
        queue->has_recovery = 1;
        queue->recovery = *event;
        app->dirty = 1;
        break;
    }
}

static const skiff_job *selected(const skiff_app *app) {
    return app->queue.count > 0 ? &app->queue.jobs[app->queue_list.selected] : NULL;
}

void app_queue_edit(skiff_app *app, app_edit edit, uint32_t id) {
    if (app->edit != EDIT_NONE) {
        return;
    }
    if (app->call.kind == CALL_COVER || app->call.kind == CALL_PREVIEW ||
        (app->call.kind == CALL_PAGE && app->call.speculative)) {
        app_call_abandon(app);
    }
    app->edit = edit;
    app->edit_id = id;
    app->dirty = 1;
}

void app_cancel_confirmed(skiff_app *app, uint32_t id) { app_queue_edit(app, EDIT_CANCEL, id); }

static skiff_err commit_edit(skiff_app *app) {
    switch (app->edit) {
    case EDIT_DOWNLOAD:
        return app_download_run(app);
    case EDIT_CLEAR:
        return skiff_jobs_clear_finished(app->jobs);
    case EDIT_RETRY:
        return skiff_jobs_retry(app->jobs, app->edit_id);
    case EDIT_CANCEL:
        return skiff_jobs_cancel(app->jobs, app->edit_id);
    case EDIT_NONE:
        return SKIFF_ERR_INVALID_ARG;
    }
    return SKIFF_ERR_INVALID_ARG;
}

skiff_err app_edit_run(skiff_app *app) {
    const app_edit edit = app->edit;
    const skiff_err err = commit_edit(app);
    if (edit != EDIT_DOWNLOAD) {
        const char *what = edit == EDIT_CLEAR    ? "clear finished"
                           : edit == EDIT_CANCEL ? "cancel"
                                                 : "retry";
        skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_ERROR,
                        SKIFF_APP_LOG_TAG, "%s job %u: %s (%d)", what, (unsigned)app->edit_id,
                        skiff_err_name(err), (int)err);
    }
    return err;
}

void app_edit_done(skiff_app *app) {
    const app_edit edit = app->edit;
    const skiff_err err = app->call.err;
    /* An error shown while the edit waited (a save sync's) stays until the player answers it. */
    const int answering = app->screen == SKIFF_APP_SCREEN_MESSAGE;
    app->edit = EDIT_NONE;
    app_queue_refresh(app);
    if (err != SKIFF_OK) {
        app_show_error(app, err, NULL, MESSAGE_BACK, MESSAGE_NONE, SKIFF_TEXT_OK,
                       edit == EDIT_DOWNLOAD ? SKIFF_APP_SCREEN_DETAILS : SKIFF_APP_SCREEN_QUEUE);
    } else if (edit == EDIT_DOWNLOAD) {
        app_note_named(app, SKIFF_TEXT_QUEUE_ADDED, app_rom_name(&app->rom.summary));
        if (!answering) {
            app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
        }
    } else if (edit == EDIT_CANCEL && !answering) {
        app_set_screen(app, SKIFF_APP_SCREEN_QUEUE);
    }
}

void app_queue_update(skiff_app *app, unsigned actions) {
    if (actions & SKIFF_UI_ACTION_BACK) {
        app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    if (skiff_ui_list_apply(&app->queue_list, actions)) {
        app->dirty = 1;
    }
    const skiff_job *job = selected(app);
    /* Not while games sent from RomM are queued (well under a second): their room is counted. */
    if (app_sends_queueing(app)) {
        return;
    }
    if ((actions & SKIFF_UI_ACTION_MENU) && app->jobs != NULL) {
        app_queue_edit(app, EDIT_CLEAR, 0);
        return;
    }
    if (job == NULL) {
        return;
    }
    if ((actions & SKIFF_UI_ACTION_EXTRA) && app_job_unfinished(job)) {
        app_confirm(app, SKIFF_TEXT_CONFIRM_CANCEL, CONFIRM_CANCEL_JOB, job->id);
        return;
    }
    if ((actions & SKIFF_UI_ACTION_CONFIRM) &&
        (job->state == SKIFF_JOB_FAILED || job->state == SKIFF_JOB_CANCELLED)) {
        /* A cancelled job gave up its place in installed.json; a failed one still holds it. */
        if (job->state == SKIFF_JOB_CANCELLED &&
            !app_installed_room(app, job->rom_id, job->file_name)) {
            app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, app_text(app, SKIFF_TEXT_INSTALLED_FULL),
                          MESSAGE_BACK, SKIFF_APP_SCREEN_QUEUE);
            return;
        }
        app_queue_edit(app, EDIT_RETRY, job->id);
    }
}
