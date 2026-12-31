#include <stdio.h>
#include <string.h>

#include "skiff/disc_image.h"
#include "skiff/unpack.h"

#include "jobs_internal.h"

/* How often the PSP is kept awake during a transfer. */
#define KEEP_AWAKE_INTERVAL_MS 1000
/* A speed is shown once an attempt has run this long. */
#define RATE_MIN_ELAPSED_MS 1000
#define MS_PER_S 1000U

/* One job being run: what the hooks the download engine calls need. */
typedef struct run {
    skiff_jobs *jobs;
    const skiff_jobs_env *env;
    uint32_t job_id;
    /* The format the job asks RomM for (skiff_job.format), for the check of the finished file. */
    skiff_romm_format format;
    /* The job, for unpacking its archive (skiff_job.unpack_extensions), and the game that came out
     * of it. */
    const skiff_job *job;
    skiff_unpack_result unpacked;
    /* The suspend count when the attempt started: a different one means the PSP slept. */
    uint32_t suspends_seen;
    int suspended;
    /* The Memory Stick's error that ended the last attempt, until the stick answers again. */
    skiff_err checkpoint_error;
    int64_t last_awake_ms;
    /* Where and when this attempt's first bytes arrived, for its speed. */
    int has_rate_start;
    int64_t rate_start_ms;
    uint64_t rate_start_done;
} run;

static int env_valid(const skiff_jobs_env *env) {
    return env->open_transport != NULL && env->switch_on != NULL && env->online != NULL &&
           env->rejoin != NULL && env->reload != NULL && env->suspends != NULL &&
           env->keep_awake != NULL && env->now_ms != NULL && env->sleep_ms != NULL &&
           env->romm != NULL;
}

/* SKIFF_ERR_CANCELLED once the player cancelled the job or Skiff is quitting. */
static skiff_err asked_to_stop(run *r) {
    jobs_lock(r->jobs);
    const int stop = r->jobs->cancel_active || r->jobs->stop_requested || r->jobs->held;
    jobs_unlock(r->jobs);
    return stop ? SKIFF_ERR_CANCELLED : SKIFF_OK;
}

/* Keeps the PSP awake, about once every KEEP_AWAKE_INTERVAL_MS however often it is called. */
static void stay_awake(run *r) {
    const skiff_jobs_env *env = r->env;
    const int64_t now = env->now_ms(env->ctx);
    if (now - r->last_awake_ms >= KEEP_AWAKE_INTERVAL_MS) {
        env->keep_awake(env->ctx);
        r->last_awake_ms = now;
    }
}

static skiff_err should_stop(void *ctx) {
    run *r = ctx;
    const skiff_jobs_env *env = r->env;
    stay_awake(r);
    const skiff_err stop = asked_to_stop(r);
    if (stop != SKIFF_OK) {
        return stop;
    }
    if (env->suspends(env->ctx) != r->suspends_seen) {
        r->suspended = 1;
        return SKIFF_ERR_NET_CONNECTION_LOST;
    }
    if (!env->switch_on(env->ctx)) {
        return SKIFF_ERR_NET_UNAVAILABLE;
    }
    return env->online(env->ctx) ? SKIFF_OK : SKIFF_ERR_NET_CONNECTION_LOST;
}

static void on_progress(void *ctx, uint64_t done, uint64_t total) {
    run *r = ctx;
    const int64_t now = r->env->now_ms(r->env->ctx);
    if (!r->has_rate_start) {
        r->has_rate_start = 1;
        r->rate_start_ms = now;
        r->rate_start_done = done;
    }
    skiff_jobs_event event;
    memset(&event, 0, sizeof event);
    event.kind = SKIFF_JOBS_EVENT_PROGRESS;
    event.job_id = r->job_id;
    event.done = done;
    event.total = total;
    const int64_t elapsed = now - r->rate_start_ms;
    if (elapsed >= RATE_MIN_ELAPSED_MS) {
        event.bytes_per_s = (done - r->rate_start_done) * MS_PER_S / (uint64_t)elapsed;
    }
    jobs_lock(r->jobs);
    jobs_set_progress(r->jobs, &event);
    jobs_unlock(r->jobs);
}

/* Reception is paused while the Memory Stick writes, so the log's batch goes out now for free. */
static void after_write(void *ctx) {
    const run *r = ctx;
    skiff_log_flush(r->jobs->log);
}

static void push_recovery(run *r, skiff_jobs_recovery step, uint32_t retry_in_ms) {
    skiff_jobs_event event;
    memset(&event, 0, sizeof event);
    event.kind = SKIFF_JOBS_EVENT_RECOVERY;
    event.job_id = r->job_id;
    event.step = step;
    event.retry_in_ms = retry_in_ms;
    jobs_lock(r->jobs);
    jobs_push_event(r->jobs, &event);
    jobs_unlock(r->jobs);
}

/* Sleeps ms in SKIFF_JOBS_POLL_MS steps; SKIFF_ERR_CANCELLED as soon as a stop is asked for. */
static skiff_err wait_ms(run *r, uint32_t ms) {
    while (ms > 0) {
        const skiff_err stop = asked_to_stop(r);
        if (stop != SKIFF_OK) {
            return stop;
        }
        const uint32_t step = ms < SKIFF_JOBS_POLL_MS ? ms : SKIFF_JOBS_POLL_MS;
        r->env->sleep_ms(r->env->ctx, step);
        ms -= step;
    }
    return asked_to_stop(r);
}

/* As wait_ms(), keeping the PSP awake: a job is still running, RomM converting its file. */
static skiff_err wait_awake_ms(run *r, uint32_t ms) {
    while (ms > 0) {
        stay_awake(r);
        const uint32_t step = ms < SKIFF_JOBS_POLL_MS ? ms : SKIFF_JOBS_POLL_MS;
        const skiff_err stop = wait_ms(r, step);
        if (stop != SKIFF_OK) {
            return stop;
        }
        ms -= step;
    }
    return SKIFF_OK;
}

/* How long to wait before asking RomM again for a file it is converting: its Retry-After, within
 * the runner's bounds. */
static uint32_t conversion_wait_ms(const skiff_http_response *response) {
    if (!response->has_retry_after) {
        return SKIFF_JOBS_CONVERT_WAIT_DEFAULT_MS;
    }
    const uint64_t ms = (uint64_t)response->retry_after_s * MS_PER_S;
    if (ms < SKIFF_JOBS_CONVERT_WAIT_MIN_MS) {
        return SKIFF_JOBS_CONVERT_WAIT_MIN_MS;
    }
    return ms > SKIFF_JOBS_CONVERT_WAIT_MAX_MS ? SKIFF_JOBS_CONVERT_WAIT_MAX_MS : (uint32_t)ms;
}

/* The download engine's check of a finished file RomM converted (skiff/disc_image.h). */
static skiff_err check_converted(void *ctx, skiff_storage *storage, const char *part_path,
                                 uint64_t size) {
    const run *r = ctx;
    return skiff_disc_image_check(storage, part_path, size, r->format);
}

static int unpack_should_stop(void *ctx) { return asked_to_stop(ctx) != SKIFF_OK; }

/* The finished archive at part_path: its game is unpacked beside it, checked against RomM's CRC-32
 * (skiff/unpack.h), and takes the .part file's place, so the download puts the game at the target.
 * The archive is gone once the game is in its place. */
static skiff_err check_unpacked(void *ctx, skiff_storage *storage, const char *part_path,
                                uint64_t size) {
    run *r = ctx;
    const skiff_job *job = r->job;
    char list[SKIFF_JOBS_EXTENSIONS_MAX];
    const char *extensions[SKIFF_JOBS_EXTENSION_COUNT_MAX + 1];
    char unpacking[SKIFF_DOWNLOAD_PATH_MAX];
    if (jobs_split_extensions(job->unpack_extensions, list, sizeof list, extensions) == 0 ||
        snprintf(unpacking, sizeof unpacking, "%s%s", job->target, SKIFF_UNPACK_SUFFIX) >=
            (int)sizeof unpacking) {
        return SKIFF_ERR_INVALID_ARG;
    }
    stay_awake(r);
    push_recovery(r, SKIFF_JOBS_UNPACKING, 0);
    const int64_t started = r->env->now_ms(r->env->ctx);
    skiff_err err =
        skiff_unpack_largest(storage, part_path, size, extensions, job->has_crc32, job->crc32,
                             unpacking, unpack_should_stop, r, &r->unpacked);
    /* A cancel that came as the last buffer was written still keeps the game out, and the copy
     * it would replace in place. */
    if (err == SKIFF_OK && asked_to_stop(r) != SKIFF_OK) {
        (void)skiff_storage_remove(storage, unpacking);
        err = SKIFF_ERR_CANCELLED;
    }
    if (err == SKIFF_OK) {
        err = skiff_storage_remove(storage, part_path);
    }
    if (err == SKIFF_OK) {
        err = skiff_storage_rename(storage, unpacking, part_path);
    }
    skiff_log_write(r->jobs->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_ERROR, JOBS_LOG_TAG,
                    "job %u: unpacked %llu bytes from a %llu-byte archive in %lld ms: %s (%d)",
                    (unsigned)r->job_id, (unsigned long long)r->unpacked.size,
                    (unsigned long long)size, (long long)(r->env->now_ms(r->env->ctx) - started),
                    skiff_err_name(err), (int)err);
    return err;
}

static int resume_pending(const skiff_jobs_env *env) {
    return env->resume_pending != NULL && env->resume_pending(env->ctx);
}

/* SKIFF_OK once the app's storage answers, without writing to it. The queue file can be missing on
 * a healthy stick: a suspend may cut its save between the remove and the rename, which the next
 * save or load finishes (skiff_storage_replace_whole()). Its folder then stands for the device. */
static skiff_err probe_storage(const skiff_jobs *jobs) {
    uint64_t size = 0;
    const skiff_err err = skiff_storage_size(jobs->storage, jobs->path, &size);
    const char *name = strrchr(jobs->path, '/');
    if (err != SKIFF_ERR_STORAGE_NOT_FOUND || name == NULL) {
        return err;
    }
    char folder[SKIFF_STORAGE_PATH_MAX];
    const int length =
        snprintf(folder, sizeof folder, "%.*s", (int)(name - jobs->path), jobs->path);
    if (length <= 0 || (size_t)length >= sizeof folder) {
        return err;
    }
    skiff_storage_info info;
    return skiff_storage_stat(jobs->storage, folder, &info);
}

/* The suspend callback fires before the PSP sleeps. During that gap the worker can still
 * run, even though the stick already refuses I/O. Wait without a lock or an open transport.
 * Bound the wait in case a callback is lost or the device never recovers. */
static skiff_err wait_for_storage(run *r) {
    const uint32_t limit_ms = 15000;
    push_recovery(r, SKIFF_JOBS_WAITING_FOR_STORAGE, 0);
    skiff_err err = SKIFF_ERR_STORAGE_NO_MEDIA;
    for (uint32_t elapsed = 0; elapsed < limit_ms; elapsed += SKIFF_JOBS_POLL_MS) {
        if (wait_ms(r, SKIFF_JOBS_POLL_MS) != SKIFF_OK) {
            return SKIFF_ERR_CANCELLED;
        }
        if (resume_pending(r->env)) {
            continue;
        }
        err = probe_storage(r->jobs);
        if (err == SKIFF_OK) {
            skiff_log_write(r->jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG,
                            "job %u: storage ready after %u polls", (unsigned)r->job_id,
                            (unsigned)(elapsed / SKIFF_JOBS_POLL_MS + 1));
            return SKIFF_OK;
        }
    }
    return err;
}

/* Waits for the Wi-Fi switch, however long it takes. */
static skiff_err wait_for_switch(run *r) {
    if (r->env->switch_on(r->env->ctx)) {
        return SKIFF_OK;
    }
    skiff_log_write(r->jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG, "job %u: waiting for Wi-Fi",
                    (unsigned)r->job_id);
    push_recovery(r, SKIFF_JOBS_WAITING_FOR_WIFI, 0);
    while (!r->env->switch_on(r->env->ctx)) {
        const skiff_err stop = wait_ms(r, SKIFF_JOBS_POLL_MS);
        if (stop != SKIFF_OK) {
            return stop;
        }
    }
    return SKIFF_OK;
}

/* Joins the network again when it is gone: the access point first, then the modules. */
static skiff_err reconnect(run *r) {
    const skiff_jobs_env *env = r->env;
    if (!r->suspended && env->online(env->ctx)) {
        return SKIFF_OK;
    }
    r->suspended = 0;
    push_recovery(r, SKIFF_JOBS_REJOINING, 0);
    skiff_err err = env->rejoin(env->ctx);
    skiff_log_write(r->jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG, "job %u: rejoin: %s (%d)",
                    (unsigned)r->job_id, skiff_err_name(err), (int)err);
    if (err == SKIFF_OK) {
        return SKIFF_OK;
    }
    push_recovery(r, SKIFF_JOBS_RELOADING, 0);
    err = env->reload(env->ctx);
    skiff_log_write(r->jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG, "job %u: reload: %s (%d)",
                    (unsigned)r->job_id, skiff_err_name(err), (int)err);
    return err;
}

static uint32_t backoff_ms(int idle_attempts) {
    uint32_t delay = SKIFF_JOBS_BACKOFF_FIRST_MS;
    for (int i = 1; i < idle_attempts && delay < SKIFF_JOBS_BACKOFF_MAX_MS; i++) {
        delay *= 2;
    }
    return delay < SKIFF_JOBS_BACKOFF_MAX_MS ? delay : SKIFF_JOBS_BACKOFF_MAX_MS;
}

/* The folder target is in ("ms0:/ISO" for "ms0:/ISO/Game.iso"); 0 without one. */
static int folder_of(const char *target, char *out, size_t out_size) {
    const char *last_slash = strrchr(target, '/');
    if (last_slash == NULL || last_slash == target || (size_t)(last_slash - target) >= out_size) {
        return 0;
    }
    const size_t length = (size_t)(last_slash - target);
    memcpy(out, target, length);
    out[length] = '\0';
    return 1;
}

/* One attempt at job; result filled. */
static skiff_err attempt(run *r, skiff_transport *transport, const skiff_job *job,
                         skiff_download_result *result) {
    memset(result, 0, sizeof *result);
    char folder[SKIFF_JOBS_TARGET_MAX];
    if (!folder_of(job->target, folder, sizeof folder)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    /* A missing folder fails the attempt before its request (skiff_download_attempt()). */
    skiff_err err = skiff_storage_mkdirs(r->jobs->storage, folder);
    if (err != SKIFF_OK) {
        return err;
    }
    skiff_romm_file file;
    memset(&file, 0, sizeof file);
    memcpy(file.file_name, job->file_name, strlen(job->file_name) + 1);
    file.name_status = SKIFF_ROMM_NAME_OK;
    file.id = job->file_id;
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    err = job->file_id != 0 ? skiff_romm_member_url(r->env->romm, job->rom_id, &file, job->format,
                                                    url, sizeof url)
                            : skiff_romm_content_url(r->env->romm, job->rom_id, &file, job->format,
                                                     url, sizeof url);
    if (err != SKIFF_OK) {
        return err;
    }
    skiff_http_header authorization;
    const size_t header_count = skiff_romm_auth_header(r->env->romm, &authorization);
    const int converted = job->format != SKIFF_ROMM_FORMAT_STORED;
    const int unpacks = job->unpack_extensions[0] != '\0';
    const skiff_download_spec spec = {
        .url = url,
        .headers = header_count > 0 ? &authorization : NULL,
        .header_count = header_count,
        .target_path = job->target,
        .replace_target = job->replace_target,
        .replace_size = job->replace_size,
        /* A converted file's size and CRC-32 are not RomM's file's: the response gives the size,
         * and the finished file's structure is checked instead. An archive's CRC-32 is the game's
         * inside it, which the unpacked game is checked against; its size is only the packing's,
         * which a ROM manager repacking the zip after RomM's scan changes (seen on hardware: a
         * SNES zip 3,933 bytes smaller than RomM listed, the same game inside), so the response
         * gives that too. */
        .expected_size = converted || unpacks ? 0 : job->size,
        .has_expected_crc32 = !converted && !unpacks && job->has_crc32,
        .expected_crc32 = converted || unpacks ? 0 : job->crc32,
        .check = converted ? check_converted
                 : unpacks ? check_unpacked
                           : NULL,
        .check_ctx = r,
        .should_stop = should_stop,
        .stop_ctx = r,
        .on_progress = on_progress,
        .progress_ctx = r,
        .after_write = after_write,
        .write_ctx = r,
    };
    r->has_rate_start = 0;
    return skiff_download_attempt(transport, r->jobs->storage, &spec, result);
}

/* Skiff is quitting: no job starts, however late the request came. */
static int stop_requested(skiff_jobs *jobs) {
    jobs_lock(jobs);
    const int stop = jobs->stop_requested || jobs->held;
    jobs_unlock(jobs);
    return stop;
}

/* The first queued job, read under the commit lock; NULL when none is queued. */
static const skiff_job *first_queued(skiff_jobs *jobs) {
    for (size_t i = 0; i < jobs->table.count; i++) {
        if (jobs->table.jobs[i].state == SKIFF_JOB_QUEUED) {
            return &jobs->table.jobs[i];
        }
    }
    return NULL;
}

/* Takes the first queued job, marks it active and copies it into *out; 0 when none is queued. */
static int take_next(skiff_jobs *jobs, skiff_job *out) {
    jobs_commit_lock(jobs);
    const skiff_job *queued = stop_requested(jobs) ? NULL : first_queued(jobs);
    if (queued == NULL) {
        jobs_commit_unlock(jobs);
        return 0;
    }
    const uint32_t id = queued->id;
    skiff_job *job = jobs_table_find(jobs_stage(jobs), id);
    if (job == NULL) {
        jobs_commit_unlock(jobs);
        return 0;
    }
    job->state = SKIFF_JOB_ACTIVE;
    job->error = SKIFF_OK;
    /* Never drain the queue into failures while the device is unavailable. Leave the
     * job queued for the worker's next idle poll. Other save errors are logged as usual. */
    if (jobs_save_staged(jobs) == SKIFF_ERR_STORAGE_NO_MEDIA) {
        jobs_commit_unlock(jobs);
        return 0;
    }
    jobs_lock(jobs);
    /* A stop asked for during the save still starts nothing. The file may then say active, which a
     * restart reads as queued. */
    int started = !jobs->stop_requested && !jobs->held;
    if (started) {
        jobs_publish(jobs);
        const skiff_job *active = jobs_table_find(&jobs->table, id);
        started = active != NULL;
        if (started) {
            jobs->active_id = id;
            jobs->cancel_active = 0;
            jobs_push_state_event(jobs, active);
            *out = *active;
        }
    }
    jobs_unlock(jobs);
    jobs_commit_unlock(jobs);
    return started;
}

/* How the job ended. The job may have moved in the table (UI calls), so it is found by id. */
static void conclude(run *r, const skiff_job *taken, skiff_job_state state, skiff_err error,
                     uint32_t attempts) {
    skiff_jobs *jobs = r->jobs;
    jobs_commit_lock(jobs);
    /* From here the job is no longer the active one: a cancel waits for the commit lock and acts on
     * the outcome as published. One that arrived since the attempt ended is honoured now. */
    jobs_lock(jobs);
    if (jobs->cancel_active && (state == SKIFF_JOB_QUEUED || state == SKIFF_JOB_FAILED)) {
        state = SKIFF_JOB_CANCELLED;
        error = SKIFF_ERR_CANCELLED;
    }
    /* A job queued again keeps no error, but a launch must not follow a checkpoint that failed. */
    if (jobs->held) {
        jobs->pause_error = state == SKIFF_JOB_FAILED ? error : r->checkpoint_error;
    }
    jobs->active_id = 0;
    jobs->cancel_active = 0;
    jobs_unlock(jobs);
    const skiff_err saved =
        jobs_commit_state(jobs, r->job_id, state, error, attempts, JOBS_COMMIT_ALWAYS);
    /* A cancel's partial files go only once the queue file says cancelled: if it could not be
     * saved, a restart finds the job queued with its progress intact. The commit lock is held until
     * they are gone, so no other job can claim the target meanwhile, while the UI keeps reading the
     * queue. A cancel that cannot be saved, or files that cannot be deleted, fail the job with the
     * Memory Stick's error: a retry resumes from them, a second cancel tries again. Left cancelled,
     * the next save of the queue would make it final with nothing left to delete the files. */
    if (state == SKIFF_JOB_CANCELLED) {
        const skiff_err err = saved == SKIFF_OK
                                  ? jobs_discard_download(jobs, taken->target, taken->own_folder)
                                  : saved;
        if (err != SKIFF_OK) {
            state = SKIFF_JOB_FAILED;
            error = err;
            (void)jobs_commit_state(jobs, r->job_id, state, error, attempts, JOBS_COMMIT_ALWAYS);
        }
    }
    jobs_commit_unlock(jobs);
    skiff_log_write(jobs->log, state == SKIFF_JOB_FAILED ? SKIFF_LOG_ERROR : SKIFF_LOG_INFO,
                    JOBS_LOG_TAG, "job %u %s after %u attempt(s): %s (%d)", (unsigned)r->job_id,
                    skiff_job_state_name(state), (unsigned)attempts, skiff_err_name(error),
                    (int)error);
}

/* The state a stopped attempt leaves: cancelled by the player, or queued again for later. */
static skiff_job_state stopped_state(skiff_jobs *jobs) {
    jobs_lock(jobs);
    const int cancelled = jobs->cancel_active;
    jobs_unlock(jobs);
    return cancelled ? SKIFF_JOB_CANCELLED : SKIFF_JOB_QUEUED;
}

skiff_err skiff_jobs_run_one(skiff_jobs *jobs, const skiff_jobs_env *env, int *ran) {
    if (ran != NULL) {
        *ran = 0;
    }
    if (jobs == NULL || env == NULL || ran == NULL || !env_valid(env)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    skiff_job job;
    if (resume_pending(env) || !take_next(jobs, &job)) {
        return SKIFF_OK;
    }
    *ran = 1;
    run r;
    memset(&r, 0, sizeof r);
    r.jobs = jobs;
    r.env = env;
    r.job_id = job.id;
    r.format = job.format;
    r.job = &job;
    r.last_awake_ms = env->now_ms(env->ctx);
    skiff_log_write(jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG, "job %u: start, %llu bytes",
                    (unsigned)job.id, (unsigned long long)job.size);
    skiff_transport *transport = NULL;
    uint32_t attempts = job.attempts;
    int idle_attempts = 0;
    /* When RomM first answered that it was converting the file; -1 before. */
    int64_t converting_since_ms = -1;
    skiff_job_state state = SKIFF_JOB_FAILED;
    skiff_err err = SKIFF_OK;
    skiff_jobs_installed installed = {0, 0};
    for (;;) {
        if (transport == NULL) {
            err = env->open_transport(env->ctx, &transport);
            if (err != SKIFF_OK) {
                transport = NULL;
                break;
            }
        }
        skiff_download_result result;
        r.suspends_seen = env->suspends(env->ctx);
        r.checkpoint_error = SKIFF_OK;
        err = attempt(&r, transport, &job, &result);
        attempts++;
        skiff_log_write(jobs->log, SKIFF_LOG_DEBUG, JOBS_LOG_TAG,
                        "job %u attempt %u: saved %llu, part %llu, offset %llu, HTTP %ld, "
                        "restarted %d, received %llu",
                        (unsigned)job.id, (unsigned)attempts,
                        (unsigned long long)result.saved_offset,
                        (unsigned long long)result.part_size,
                        (unsigned long long)result.resumed_from, (long)result.response.status,
                        result.restarted, (unsigned long long)result.bytes_received);
        if (err == SKIFF_OK) {
            if (job.format != SKIFF_ROMM_FORMAT_STORED) {
                skiff_log_write(jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG,
                                "job %u: RomM converted it to %s, %llu bytes", (unsigned)job.id,
                                skiff_romm_format_name(job.format),
                                (unsigned long long)result.size);
            }
            installed.size = result.size;
            installed.crc32 = result.crc32;
            if (job.unpack_extensions[0] != '\0') {
                installed.size = r.unpacked.size;
                installed.crc32 = r.unpacked.crc32;
            }
            state = SKIFF_JOB_DONE;
            break;
        }
        if (err == SKIFF_ERR_CANCELLED) {
            state = stopped_state(jobs);
            break;
        }
        if (err == SKIFF_ERR_ROMM_CONVERTING) {
            const int64_t now = env->now_ms(env->ctx);
            if (converting_since_ms < 0) {
                converting_since_ms = now;
            }
            if (now - converting_since_ms >= (int64_t)SKIFF_JOBS_CONVERT_TIMEOUT_MS) {
                err = SKIFF_ERR_ROMM_CONVERSION_TIMEOUT;
                break;
            }
            const uint32_t delay = conversion_wait_ms(&result.response);
            skiff_log_write(jobs->log, SKIFF_LOG_INFO, JOBS_LOG_TAG,
                            "job %u: RomM is converting it to %s, asking again in %u s",
                            (unsigned)job.id, skiff_romm_format_name(job.format),
                            (unsigned)(delay / MS_PER_S));
            idle_attempts = 0;
            push_recovery(&r, SKIFF_JOBS_CONVERTING, delay);
            if (wait_awake_ms(&r, delay) == SKIFF_ERR_CANCELLED) {
                err = SKIFF_ERR_CANCELLED;
                state = stopped_state(jobs);
                break;
            }
            /* A suspend during the wait leaves a connection that is gone, while the access point
             * may still read as joined: rejoin before asking again. A failed rejoin is left to the
             * next attempt, whose network error the retry policy handles. */
            if (env->suspends(env->ctx) != r.suspends_seen) {
                r.suspended = 1;
            }
            if (r.suspended || !env->online(env->ctx)) {
                skiff_transport_destroy(transport);
                transport = NULL;
                if (r.suspended) {
                    err = wait_for_storage(&r);
                    if (err != SKIFF_OK) {
                        if (err == SKIFF_ERR_CANCELLED) {
                            state = stopped_state(jobs);
                        }
                        break;
                    }
                }
                (void)reconnect(&r);
            }
            continue;
        }
        skiff_log_write(jobs->log, SKIFF_LOG_WARN, JOBS_LOG_TAG,
                        "job %u attempt %u: %s (%d), %llu bytes received", (unsigned)job.id,
                        (unsigned)attempts, skiff_err_name(err), (int)err,
                        (unsigned long long)result.bytes_received);
        /* A suspend invalidates open Memory Stick files: a write that failed across one costs the
         * attempt, not the job, and the download resumes from its last checkpoint. */
        if (env->suspends(env->ctx) != r.suspends_seen) {
            r.suspended = 1;
        }
        const int no_media = err == SKIFF_ERR_STORAGE_NO_MEDIA;
        r.checkpoint_error = result.checkpoint_error;
        if (r.checkpoint_error == SKIFF_OK && (no_media || err == SKIFF_ERR_STORAGE_IO)) {
            r.checkpoint_error = err;
        }
        if (!skiff_download_retryable(err) && !no_media &&
            !(r.suspended && err == SKIFF_ERR_STORAGE_IO)) {
            break;
        }
        /* A broken connection is not reused; the next attempt opens a new one. */
        skiff_transport_destroy(transport);
        transport = NULL;
        if (r.suspended || no_media) {
            const skiff_err storage_err = wait_for_storage(&r);
            if (storage_err != SKIFF_OK) {
                err = storage_err;
                if (err == SKIFF_ERR_CANCELLED) {
                    state = stopped_state(jobs);
                }
                break;
            }
            r.checkpoint_error = SKIFF_OK;
        }
        if (result.bytes_received > 0) {
            idle_attempts = 0;
        } else if (err != SKIFF_ERR_NET_UNAVAILABLE) {
            idle_attempts++;
        }
        if (idle_attempts >= SKIFF_JOBS_IDLE_ATTEMPTS_MAX) {
            break;
        }
        skiff_err step = SKIFF_OK;
        if (idle_attempts > 0) {
            const uint32_t delay = backoff_ms(idle_attempts);
            push_recovery(&r, SKIFF_JOBS_RETRYING, delay);
            step = wait_ms(&r, delay);
        }
        if (step == SKIFF_OK) {
            step = wait_for_switch(&r);
        }
        if (step == SKIFF_OK && reconnect(&r) != SKIFF_OK) {
            /* Counted like an attempt that received nothing; the next one tries again. */
            idle_attempts++;
            if (idle_attempts >= SKIFF_JOBS_IDLE_ATTEMPTS_MAX) {
                break;
            }
        }
        if (step == SKIFF_ERR_CANCELLED) {
            err = SKIFF_ERR_CANCELLED;
            state = stopped_state(jobs);
            break;
        }
    }
    skiff_transport_destroy(transport);
    if (state == SKIFF_JOB_DONE || state == SKIFF_JOB_QUEUED) {
        err = SKIFF_OK;
    } else if (state == SKIFF_JOB_CANCELLED) {
        err = SKIFF_ERR_CANCELLED;
    }
    /* Before the queue says done, so the UI never sees a finished job the installer has not
     * recorded. */
    if (state == SKIFF_JOB_DONE && jobs->downloaded != NULL) {
        jobs->downloaded(jobs->downloaded_ctx, &job, &installed);
    }
    conclude(&r, &job, state, err, attempts);
    return SKIFF_OK;
}
