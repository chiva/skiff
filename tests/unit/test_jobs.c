/*
 * The download queue and its runner (skiff/jobs.h) against the fake transport, a fake Memory Stick
 * over a temporary directory and a scripted platform: a clock that only moves when the runner
 * sleeps, a Wi-Fi switch and access point the test turns off and on, suspends, and cancels or a
 * quit arriving mid-transfer. Every branch of the retry policy, the queue file surviving restarts
 * and damage, and the events the UI sees.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "skiff/jobs.h"
#include "skiff/unpack.h"
#include "skiff/zip_format.h"

#include "fake_storage.h"
#include "fake_transport.h"
#include "storage_posix.h"
#include "temp_dir.h"
#include "unity.h"

#define SERVER "https://romm.test"
#define TOKEN "rmm_test_token_0123456789"
#define ROM_ID 7U
#define FILE_NAME "Skiff Test.iso"
#define CONTENT_PATH "/api/roms/7/content/Skiff%20Test.iso"
/* The same ROM stored as a zip, holding the body as "Skiff Test.nes" and a readme. */
#define ZIP_NAME "Skiff Test.zip"
#define ZIP_CONTENT_PATH "/api/roms/7/content/Skiff%20Test.zip"
#define ZIP_GAME_NAME "Skiff Test.nes"
#define ZIP_README_NAME "readme.txt"
#define ZIP_README "Not the game.\n"
#define ETAG "\"v1\""
#define MIB ((uint64_t)1024 * 1024)
/* Two full write buffers and a tail. */
#define BODY_BYTES (2 * MIB + 777)
#define HEADERS_MAX 256
#define SCRIPT_MAX 16
#define EVENTS_MAX 256
#define TEXT_MAX 4096

/* ---- The scripted platform ---- */

typedef struct attempt_script {
    skiff_err fail_before_response;
    skiff_err fail_mid_body;
    uint64_t fail_after_bytes;
} attempt_script;

/* Hands the runner the fake transport without letting it free the fake's routes. */
typedef struct proxy_transport {
    skiff_transport base;
    fake_transport *fake;
    int destroys;
} proxy_transport;

typedef struct fake_env {
    int64_t now;
    int switch_on;
    int online;
    uint32_t suspends;
    int opens;
    skiff_err open_error;
    int rejoins;
    skiff_err rejoin_result;
    int reloads;
    skiff_err reload_result;
    int keep_awakes;
    int sleeps;
    uint64_t slept_ms;
    /* Stop-hook checks so far, and what happens at a given one (0 for never). */
    int checks;
    int suspend_at;
    int switch_off_at;
    int cancel_at;
    int stop_at;
    int pause_at;
    int refuse_pause_at;
    /* From the pause on, the part file cannot be synced: the error it gets, and whether the PSP
     * slept then too. */
    skiff_err checkpoint_error;
    int suspend_at_pause;
    /* At this check the test reads the events, as the UI would during the transfer. */
    int peek_at;
    uint32_t cancel_id;
    /* The PSP suspends during the write that runs out of the storage's write budget: the attempt
     * sees a Memory Stick error, and the suspend count changes only after it. */
    int suspend_on_storage_error;
    int resume_after_sleeps;
    int media_after_sleeps;
    /* That suspend also cuts a save of the queue between removing the old file and renaming the new
     * one (skiff_storage_replace_whole()). */
    int suspend_cuts_queue_save;
    /* From the cancel on, the queue file's saves fail. */
    int refuse_saves_at_cancel;
    /* The cancel arrives after this many sleeps (0 for never). */
    int cancel_after_sleeps;
    /* The switch comes back after this many sleeps (0 for never). */
    int switch_back_after_sleeps;
    /* The PSP suspends during this sleep (0 for never): the connection is gone, though the access
     * point may still read as joined (online_after_suspend). */
    int suspend_after_sleeps;
    int online_after_suspend;
    /* What each attempt meets, by the order of transport openings. */
    attempt_script script[SCRIPT_MAX];
} fake_env;

/* ---- Locks that record how they are used ---- */

typedef struct tracked_lock {
    int held;
    int takes;
    /* Taken while already held: a deadlock on a real mutex. */
    int nested;
} tracked_lock;

typedef struct lock_tracker {
    tracked_lock state;
    tracked_lock commit;
    /* The commit lock taken while the state lock was held (the wrong order). */
    int commit_under_state;
    /* While set, taking the commit lock is a fault: the call must not wait for a save. */
    int forbid_commit;
    int forbidden_commits;
    /* Memory Stick calls (opens and removes) made while the state lock was held. */
    int io_under_state;
    /* Opens of the queue file (saves), and those made without the commit lock. */
    int queue_opens;
    int queue_opens_without_commit;
    /* Runs once, just before the commit lock is taken for the commit_hook_at-th time. */
    void (*commit_hook)(void);
    int commit_hook_at;
} lock_tracker;

static lock_tracker locks;

static void tracked_lock_take(void *ctx) {
    tracked_lock *lock = ctx;
    if (lock == &locks.commit && locks.commit_hook != NULL &&
        locks.commit.takes + 1 == locks.commit_hook_at) {
        void (*hook)(void) = locks.commit_hook;
        locks.commit_hook = NULL;
        hook();
    }
    if (lock == &locks.commit) {
        locks.commit_under_state += locks.state.held;
        locks.forbidden_commits += locks.forbid_commit;
    }
    lock->nested += lock->held;
    lock->held = 1;
    lock->takes++;
}

static void tracked_lock_give(void *ctx) { ((tracked_lock *)ctx)->held = 0; }

static char dir[TEMP_DIR_PATH_MAX];
static char queue_path[TEMP_DIR_PATH_MAX];
static char log_path[TEMP_DIR_PATH_MAX];
static char target[TEMP_DIR_PATH_MAX];
static char part[TEMP_DIR_PATH_MAX + sizeof SKIFF_DOWNLOAD_PART_SUFFIX];
static char state_file[TEMP_DIR_PATH_MAX + sizeof SKIFF_DOWNLOAD_STATE_SUFFIX];
static skiff_storage *posix;
static fake_storage storage;
static fake_transport transport;
static proxy_transport proxy;
static fake_route *route;
static skiff_romm_client romm;
static skiff_jobs *jobs;
static skiff_log *logger;
static fake_env env_state;
static skiff_jobs_env env;
static void drain_events(void);
static unsigned char *body;
static uint32_t body_crc;
static skiff_jobs_event events[EVENTS_MAX];
static size_t event_count;

static skiff_err proxy_perform(skiff_transport *base, const skiff_http_request *request,
                               skiff_http_response *response) {
    proxy_transport *p = (proxy_transport *)base;
    return p->fake->base.ops->perform(&p->fake->base, request, response);
}

static void proxy_destroy(skiff_transport *base) { ((proxy_transport *)base)->destroys++; }

static const skiff_transport_ops PROXY_OPS = {proxy_perform, proxy_destroy};

static skiff_err env_open(void *ctx, skiff_transport **out) {
    fake_env *e = ctx;
    if (e->open_error != SKIFF_OK) {
        return e->open_error;
    }
    const attempt_script *step = &e->script[e->opens < SCRIPT_MAX ? e->opens : SCRIPT_MAX - 1];
    route->fail_before_response = step->fail_before_response;
    route->fail_mid_body = step->fail_mid_body;
    route->fail_after_bytes = step->fail_after_bytes;
    e->opens++;
    *out = &proxy.base;
    return SKIFF_OK;
}

static int env_switch_on(void *ctx) { return ((fake_env *)ctx)->switch_on; }

static int env_online(void *ctx) { return ((fake_env *)ctx)->online; }

static skiff_err env_rejoin(void *ctx) {
    fake_env *e = ctx;
    e->rejoins++;
    e->online = e->rejoin_result == SKIFF_OK && e->switch_on;
    return e->rejoin_result;
}

static skiff_err env_reload(void *ctx) {
    fake_env *e = ctx;
    e->reloads++;
    e->online = e->reload_result == SKIFF_OK && e->switch_on;
    return e->reload_result;
}

/* Asked once per attempt and at every stop-hook check: the test's events fire here. */
static uint32_t env_suspends(void *ctx) {
    fake_env *e = ctx;
    e->checks++;
    if (e->checks == e->suspend_at) {
        e->suspends++;
        e->online = 0;
    }
    if (e->checks == e->switch_off_at) {
        e->switch_on = 0;
        e->online = 0;
    }
    if (e->checks == e->cancel_at) {
        /* The active job's cancel is a flag: it never waits for a save. */
        locks.forbid_commit = 1;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, e->cancel_id));
        locks.forbid_commit = 0;
        if (e->refuse_saves_at_cancel) {
            storage.sync_error = SKIFF_ERR_STORAGE_IO;
        }
    }
    if (e->checks == e->pause_at) {
        TEST_ASSERT_FALSE(skiff_jobs_hold(jobs, 0));
        TEST_ASSERT_TRUE(skiff_jobs_hold(jobs, 1));
        storage.sync_error = e->checkpoint_error;
        e->suspends += (uint32_t)e->suspend_at_pause;
    }
    if (e->checks == e->refuse_pause_at) {
        TEST_ASSERT_FALSE(skiff_jobs_hold(jobs, 1));
        e->refuse_pause_at = 0;
    }
    if (e->checks == e->stop_at) {
        skiff_jobs_request_stop(jobs);
    }
    if (e->checks == e->peek_at) {
        drain_events();
    }
    if (e->suspend_on_storage_error && storage.write_error != SKIFF_OK &&
        storage.bytes_written >= storage.write_budget) {
        e->suspends++;
        e->online = 0;
        storage.write_error = SKIFF_OK;
        if (e->suspend_cuts_queue_save) {
            char pending[TEMP_DIR_PATH_MAX + sizeof SKIFF_STORAGE_PENDING_SUFFIX];
            snprintf(pending, sizeof pending, "%s%s", queue_path, SKIFF_STORAGE_PENDING_SUFFIX);
            TEST_ASSERT_EQUAL_INT(0, rename(queue_path, pending));
        }
        if (e->media_after_sleeps) {
            storage.cut_after_changes = storage.changes;
        }
    }
    return e->suspends;
}

static int env_resume_pending(void *ctx) {
    const fake_env *e = ctx;
    return e->suspends && e->sleeps < e->resume_after_sleeps;
}

static void env_keep_awake(void *ctx) { ((fake_env *)ctx)->keep_awakes++; }

/* Time moves a little with every look at the clock, and by the whole amount on a sleep. */
static int64_t env_now(void *ctx) {
    fake_env *e = ctx;
    e->now += 5;
    return e->now;
}

static void env_sleep(void *ctx, uint32_t ms) {
    fake_env *e = ctx;
    e->sleeps++;
    e->slept_ms += ms;
    if (e->sleeps == e->media_after_sleeps) {
        storage.cut_after_changes = 0;
    }
    e->now += ms;
    if (e->switch_back_after_sleeps != 0 && e->sleeps >= e->switch_back_after_sleeps) {
        e->switch_on = 1;
    }
    if (e->sleeps == e->suspend_after_sleeps) {
        e->suspends++;
        e->online = e->online_after_suspend;
    }
    if (e->sleeps == e->cancel_after_sleeps) {
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, e->cancel_id));
        if (e->refuse_saves_at_cancel) {
            storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
            storage.sync_error = SKIFF_ERR_STORAGE_IO;
        }
    }
}

/* ---- Fixture ---- */

static void serve(void) {
    char headers[HEADERS_MAX];
    const int used = snprintf(headers, sizeof headers,
                              "HTTP/1.1 200 OK\r\nETag: %s\r\nContent-Length: %llu\r\n\r\n", ETAG,
                              (unsigned long long)BODY_BYTES);
    const size_t raw_size = (size_t)used + BODY_BYTES;
    char *raw = malloc(raw_size);
    TEST_ASSERT_NOT_NULL(raw);
    memcpy(raw, headers, (size_t)used);
    memcpy(raw + used, body, BODY_BYTES);
    route = fake_transport_add_raw(&transport, CONTENT_PATH, raw, raw_size);
    free(raw);
    TEST_ASSERT_NOT_NULL(route);
}

/* What the downloaded hook saw: how often it ran, the last job, that job's state in the queue
 * then (the UI's view), and the queue locks held. */
typedef struct downloaded_hook {
    int calls;
    skiff_job job;
    skiff_jobs_installed file;
    skiff_job_state listed_state;
    int state_held;
    int commit_held;
} downloaded_hook;

static downloaded_hook handed_over;

static void on_downloaded(void *ctx, const skiff_job *job, const skiff_jobs_installed *file) {
    downloaded_hook *seen = ctx;
    seen->calls++;
    seen->job = *job;
    seen->file = *file;
    seen->state_held = locks.state.held;
    seen->commit_held = locks.commit.held;
    skiff_job listed[SKIFF_JOBS_MAX];
    const size_t count = skiff_jobs_list(jobs, listed, SKIFF_JOBS_MAX);
    for (size_t i = 0; i < count; i++) {
        if (listed[i].id == job->id) {
            seen->listed_state = listed[i].state;
        }
    }
}

static void create_jobs(void) {
    const skiff_jobs_config config = {.storage = &storage.base,
                                      .path = queue_path,
                                      .log = logger,
                                      .downloaded = on_downloaded,
                                      .downloaded_ctx = &handed_over};
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_create(&config, &jobs));
}

void setUp(void) {
    TEST_ASSERT_EQUAL_INT(0, temp_dir_create(dir, sizeof dir));
    TEST_ASSERT_TRUE(temp_dir_path(dir, SKIFF_JOBS_FILE_NAME, queue_path, sizeof queue_path));
    TEST_ASSERT_TRUE(temp_dir_path(dir, "skiff.log", log_path, sizeof log_path));
    /* The ISO folder does not exist yet: the runner creates it. */
    TEST_ASSERT_TRUE(temp_dir_path(dir, "ISO/" FILE_NAME, target, sizeof target));
    snprintf(part, sizeof part, "%s" SKIFF_DOWNLOAD_PART_SUFFIX, target);
    snprintf(state_file, sizeof state_file, "%s" SKIFF_DOWNLOAD_STATE_SUFFIX, target);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_posix_storage_create(&posix));
    fake_storage_init(&storage, posix);
    fake_transport_init(&transport);
    memset(&proxy, 0, sizeof proxy);
    proxy.base.ops = &PROXY_OPS;
    proxy.fake = &transport;
    body = malloc(BODY_BYTES);
    TEST_ASSERT_NOT_NULL(body);
    uint32_t seed = 0x5EED1234U;
    for (uint64_t i = 0; i < BODY_BYTES; i++) {
        seed = seed * 1103515245U + 12345U;
        body[i] = (unsigned char)(seed >> 16);
    }
    body_crc = (uint32_t)crc32(0L, body, (uInt)BODY_BYTES);
    serve();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_client_init(&romm, &proxy.base, SERVER, TOKEN));
    const skiff_log_config log_config = {&storage.base, log_path, 0,    0,    SKIFF_LOG_INFO,
                                         NULL,          NULL,     NULL, NULL, NULL};
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_log_create(&log_config, &logger));
    memset(&env_state, 0, sizeof env_state);
    memset(&locks, 0, sizeof locks);
    memset(&handed_over, 0, sizeof handed_over);
    env_state.switch_on = 1;
    env_state.online = 1;
    const skiff_jobs_env base_env = {env_open,   env_switch_on, env_online,     env_rejoin,
                                     env_reload, env_suspends,  env_keep_awake, env_now,
                                     env_sleep,  &env_state,    &romm,          env_resume_pending};
    env = base_env;
    event_count = 0;
    create_jobs();
}

void tearDown(void) {
    skiff_jobs_destroy(jobs);
    jobs = NULL;
    skiff_log_destroy(logger);
    logger = NULL;
    skiff_romm_client_clear(&romm);
    skiff_transport_destroy(&transport.base);
    skiff_storage_destroy(&storage.base);
    skiff_storage_destroy(posix);
    free(body);
    temp_dir_remove(dir);
}

static skiff_job_request request_for(const char *file_name, const char *job_target) {
    skiff_job_request request;
    memset(&request, 0, sizeof request);
    request.rom_id = ROM_ID;
    request.title = "Skiff Test";
    request.file_name = file_name;
    request.target = job_target;
    request.size = BODY_BYTES;
    request.has_crc32 = 1;
    request.crc32 = body_crc;
    return request;
}

/* A request for another file of the ROM, downloading to its own path in the ISO folder. */
static skiff_job_request request_named(const char *file_name, char *path, size_t path_size) {
    char relative[TEMP_DIR_PATH_MAX];
    snprintf(relative, sizeof relative, "ISO/%s", file_name);
    TEST_ASSERT_TRUE(temp_dir_path(dir, relative, path, path_size));
    return request_for(file_name, path);
}

static uint32_t add_job(void) {
    const skiff_job_request request = request_for(FILE_NAME, target);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    return id;
}

static skiff_job job_with(uint32_t id) {
    skiff_job list[SKIFF_JOBS_MAX];
    const size_t count = skiff_jobs_list(jobs, list, SKIFF_JOBS_MAX);
    for (size_t i = 0; i < count; i++) {
        if (list[i].id == id) {
            return list[i];
        }
    }
    TEST_FAIL_MESSAGE("no job with that id");
    return list[0];
}

static void drain_events(void) {
    while (event_count < EVENTS_MAX && skiff_jobs_next_event(jobs, &events[event_count])) {
        event_count++;
    }
}

static int count_events(skiff_jobs_event_kind kind, int step) {
    int count = 0;
    for (size_t i = 0; i < event_count; i++) {
        if (events[i].kind == kind && (step < 0 || (int)events[i].step == step)) {
            count++;
        }
    }
    return count;
}

static void run(void) {
    int ran = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(1, ran);
    drain_events();
}

static void report(uint32_t id) {
    const skiff_job job = job_with(id);
    TEST_PRINTF("job %u: %s, %s, %u attempt(s); opens %d, rejoins %d, reloads %d, slept %llu ms, "
                "%zu event(s)",
                (unsigned)job.id, skiff_job_state_name(job.state), skiff_err_name(job.error),
                (unsigned)job.attempts, env_state.opens, env_state.rejoins, env_state.reloads,
                (unsigned long long)env_state.slept_ms, event_count);
}

static int exists(const char *path) {
    uint64_t size = 0;
    return skiff_storage_size(posix, path, &size) == SKIFF_OK;
}

static void assert_complete(void) {
    uint64_t size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_size(posix, target, &size));
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, size);
    TEST_ASSERT_FALSE(exists(part));
    TEST_ASSERT_FALSE(exists(state_file));
}

static void read_text(const char *path, char *out, size_t size) {
    size_t length = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_read_whole(posix, path, out, size - 1, &length));
    out[length] = '\0';
}

static void write_text(const char *path, const char *text) {
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_replace_whole(posix, path, text, strlen(text)));
}

/* Puts a file at the job's target, in the ISO folder the runner would create. */
static void place_at_target(const char *text) {
    char folder[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "ISO", folder, sizeof folder));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(posix, folder));
    write_text(target, text);
}

/* ---- The queue ---- */

/* ---- Zipped cartridges ---- */

static void put16(unsigned char *at, uint16_t value) {
    at[0] = (unsigned char)value;
    at[1] = (unsigned char)(value >> 8);
}

static void put32(unsigned char *at, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        at[i] = (unsigned char)(value >> (8 * i));
    }
}

/* A zip entry's name is its bytes alone, with no terminator. */
static size_t name_bytes(const char *name) { return strlen(name); }

/* One stored entry's local header and data at zip + at; returns the bytes written. */
static size_t put_local(unsigned char *zip, size_t at, const char *name, const unsigned char *data,
                        size_t size) {
    unsigned char *local = zip + at;
    memset(local, 0, ZIP_LOCAL_BYTES);
    put32(local, ZIP_LOCAL_SIGNATURE);
    put16(local + ZIP_LOCAL_VERSION, ZIP_VERSION_20);
    put32(local + ZIP_LOCAL_CRC, (uint32_t)crc32(0L, data, (uInt)size));
    put32(local + ZIP_LOCAL_COMPRESSED, (uint32_t)size);
    put32(local + ZIP_LOCAL_SIZE, (uint32_t)size);
    put16(local + ZIP_LOCAL_NAME_LENGTH, (uint16_t)strlen(name));
    memcpy(local + ZIP_LOCAL_BYTES, name, name_bytes(name));
    memcpy(local + ZIP_LOCAL_BYTES + strlen(name), data, size);
    return ZIP_LOCAL_BYTES + strlen(name) + size;
}

/* The entry's central directory record at zip + at; returns the bytes written. */
static size_t put_central(unsigned char *zip, size_t at, const char *name,
                          const unsigned char *data, size_t size, size_t local_offset) {
    unsigned char *central = zip + at;
    memset(central, 0, ZIP_CENTRAL_BYTES);
    put32(central, ZIP_CENTRAL_SIGNATURE);
    put16(central + ZIP_CENTRAL_MADE_BY, ZIP_VERSION_20);
    put16(central + ZIP_CENTRAL_VERSION, ZIP_VERSION_20);
    put32(central + ZIP_CENTRAL_CRC, (uint32_t)crc32(0L, data, (uInt)size));
    put32(central + ZIP_CENTRAL_COMPRESSED, (uint32_t)size);
    put32(central + ZIP_CENTRAL_SIZE, (uint32_t)size);
    put16(central + ZIP_CENTRAL_NAME_LENGTH, (uint16_t)strlen(name));
    put32(central + ZIP_CENTRAL_OFFSET, (uint32_t)local_offset);
    memcpy(central + ZIP_CENTRAL_BYTES, name, name_bytes(name));
    return ZIP_CENTRAL_BYTES + strlen(name);
}

/* A zip of the body as ZIP_GAME_NAME and a readme, stored, as RomM's library keeps a cartridge;
 * served for ZIP_NAME. Returns its size; the caller frees *out. */
static size_t serve_zip(unsigned char **out) {
    const size_t capacity = BODY_BYTES + 1024;
    unsigned char *zip = calloc(1, capacity);
    TEST_ASSERT_NOT_NULL(zip);
    const unsigned char *readme = (const unsigned char *)ZIP_README;
    size_t at = put_local(zip, 0, ZIP_README_NAME, readme, strlen(ZIP_README));
    const size_t game_at = at;
    at += put_local(zip, at, ZIP_GAME_NAME, body, BODY_BYTES);
    const size_t directory_at = at;
    at += put_central(zip, at, ZIP_README_NAME, readme, strlen(ZIP_README), 0);
    at += put_central(zip, at, ZIP_GAME_NAME, body, BODY_BYTES, game_at);
    unsigned char *end = zip + at;
    memset(end, 0, ZIP_END_BYTES);
    put32(end, ZIP_END_SIGNATURE);
    put16(end + ZIP_END_DISK_ENTRIES, 2);
    put16(end + ZIP_END_ENTRIES, 2);
    put32(end + ZIP_END_DIRECTORY_SIZE, (uint32_t)(at - directory_at));
    put32(end + ZIP_END_DIRECTORY_OFFSET, (uint32_t)directory_at);
    const size_t size = at + ZIP_END_BYTES;
    char headers[HEADERS_MAX];
    const int used =
        snprintf(headers, sizeof headers,
                 "HTTP/1.1 200 OK\r\nETag: %s\r\nContent-Length: %zu\r\n\r\n", ETAG, size);
    char *raw = malloc((size_t)used + size);
    TEST_ASSERT_NOT_NULL(raw);
    memcpy(raw, headers, (size_t)used);
    memcpy(raw + used, zip, size);
    TEST_ASSERT_NOT_NULL(
        fake_transport_add_raw(&transport, ZIP_CONTENT_PATH, raw, (size_t)used + size));
    free(raw);
    *out = zip;
    return size;
}

/* A job for the zip, unpacked into target as an NES game; crc32 is what RomM lists. */
static uint32_t add_zip_job(size_t zip_size, uint32_t crc32_listed) {
    skiff_job_request request = request_for(ZIP_NAME, target);
    request.size = zip_size;
    request.crc32 = crc32_listed;
    request.unpack_extensions = ".nes";
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    return id;
}

static void assert_nothing_unpacking(void) {
    char unpacking[TEMP_DIR_PATH_MAX + sizeof SKIFF_UNPACK_SUFFIX];
    snprintf(unpacking, sizeof unpacking, "%s" SKIFF_UNPACK_SUFFIX, target);
    TEST_ASSERT_FALSE(exists(part));
    TEST_ASSERT_FALSE(exists(state_file));
    TEST_ASSERT_FALSE(exists(unpacking));
}

static void test_a_zipped_game_is_unpacked_into_its_target(void) {
    unsigned char *zip = NULL;
    const size_t zip_size = serve_zip(&zip);
    TEST_PRINTF("RomM lists the zip (%zu bytes) with its game's CRC-32 %08lx", zip_size,
                (unsigned long)body_crc);
    const uint32_t id = add_zip_job(zip_size, body_crc);
    env_state.refuse_pause_at = 1;
    run();
    TEST_ASSERT_EQUAL_INT(0, env_state.refuse_pause_at);
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_PRINTF("the screen was told the game is being unpacked, once");
    TEST_ASSERT_EQUAL_INT(1, count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_UNPACKING));
    uint64_t size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_size(posix, target, &size));
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, size);
    assert_nothing_unpacking();
    TEST_PRINTF("the manifest is told of the game, not the zip");
    TEST_ASSERT_EQUAL_INT(1, handed_over.calls);
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, handed_over.file.size);
    TEST_ASSERT_EQUAL_HEX32(body_crc, handed_over.file.crc32);
    TEST_ASSERT_EQUAL_STRING(".nes", handed_over.job.unpack_extensions);
    free(zip);
}

static void test_a_zip_repacked_since_romm_s_scan_still_installs_its_game(void) {
    unsigned char *zip = NULL;
    const size_t zip_size = serve_zip(&zip);
    TEST_PRINTF("RomM lists the zip %zu bytes larger than it serves; the game inside is the same",
                (size_t)3933);
    const uint32_t id = add_zip_job(zip_size + 3933, body_crc);
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, handed_over.file.size);
    TEST_ASSERT_EQUAL_HEX32(body_crc, handed_over.file.crc32);
    TEST_PRINTF("the manifest still compares RomM's listing: the job keeps RomM's size");
    TEST_ASSERT_EQUAL_UINT64(zip_size + 3933, handed_over.job.size);
    assert_nothing_unpacking();
    free(zip);
}

static void test_a_zip_holding_another_game_fails_and_leaves_nothing(void) {
    unsigned char *zip = NULL;
    const size_t zip_size = serve_zip(&zip);
    const uint32_t id = add_zip_job(zip_size, body_crc ^ 1U);
    run();
    report(id);
    const skiff_job job = job_with(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job.state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_CHECKSUM, job.error);
    TEST_ASSERT_FALSE(exists(target));
    assert_nothing_unpacking();
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
    free(zip);
}

/* Cancels the job as its game starts to be unpacked, as a player pressing cancel then. */
static uint32_t cancel_on_unpack_id;
static void cancel_on_unpack(void *ctx, const char *call, const char *path) {
    (void)ctx;
    const size_t length = strlen(path);
    const size_t suffix = sizeof SKIFF_UNPACK_SUFFIX - 1;
    if (strcmp(call, "open") == 0 && length > suffix &&
        strcmp(path + length - suffix, SKIFF_UNPACK_SUFFIX) == 0 && cancel_on_unpack_id != 0) {
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, cancel_on_unpack_id));
        cancel_on_unpack_id = 0;
    }
}

static void test_a_cancel_while_unpacking_installs_nothing(void) {
    unsigned char *zip = NULL;
    const size_t zip_size = serve_zip(&zip);
    TEST_PRINTF("Skiff's own copy is there: a cancelled update must keep it");
    place_at_target("own copy");
    skiff_job_request request = request_for(ZIP_NAME, target);
    request.size = zip_size;
    request.unpack_extensions = ".nes";
    request.replace_target = 1;
    request.replace_size = strlen("own copy");
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    cancel_on_unpack_id = id;
    storage.on_call = cancel_on_unpack;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    char text[TEXT_MAX];
    read_text(target, text, sizeof text);
    TEST_ASSERT_EQUAL_STRING("own copy", text);
    assert_nothing_unpacking();
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
    free(zip);
}

/* Skiff is told to quit as the game starts to be unpacked. */
static void quit_on_unpack(void *ctx, const char *call, const char *path) {
    (void)ctx;
    if (strcmp(call, "open") == 0 && strstr(path, SKIFF_UNPACK_SUFFIX) != NULL) {
        skiff_jobs_request_stop(jobs);
    }
}

static void test_a_quit_while_unpacking_keeps_the_archive_for_the_next_launch(void) {
    unsigned char *zip = NULL;
    const size_t zip_size = serve_zip(&zip);
    const uint32_t id = add_zip_job(zip_size, body_crc);
    storage.on_call = quit_on_unpack;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_FALSE(exists(target));
    TEST_ASSERT_TRUE(exists(part));
    TEST_ASSERT_TRUE(exists(state_file));
    TEST_PRINTF("the next launch unpacks what it has, without asking RomM again");
    storage.on_call = NULL;
    skiff_jobs_destroy(jobs);
    create_jobs();
    const size_t requests = transport.request_count;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_size_t(requests, transport.request_count);
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, handed_over.file.size);
    TEST_ASSERT_EQUAL_HEX32(body_crc, handed_over.file.crc32);
    assert_nothing_unpacking();
    free(zip);
}

static void test_an_unpack_list_survives_a_restart_and_bad_ones_are_refused(void) {
    const uint32_t id = add_zip_job(4096, body_crc);
    skiff_jobs_destroy(jobs);
    jobs = NULL;
    create_jobs();
    TEST_ASSERT_EQUAL_STRING(".nes", job_with(id).unpack_extensions);
    char other[TEMP_DIR_PATH_MAX];
    skiff_job_request request = request_named("Other.zip", other, sizeof other);
    uint32_t refused = 0;
    static const char *const BAD[] = {"nes", ". .nes", ".nes ", ".a .b .c .d .e .f .g .h .i",
                                      ".nes .sfc .smc .gb .gbc .gba .zz .yy"};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        request.unpack_extensions = BAD[i];
        TEST_PRINTF("'%s'", BAD[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &refused));
    }
    TEST_PRINTF("an archive is downloaded as stored: never with a format");
    request.unpack_extensions = ".nes";
    request.format = SKIFF_ROMM_FORMAT_CSO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &refused));
}

static void test_jobs_are_saved_and_survive_a_restart(void) {
    const uint32_t first = add_job();
    char other_path[TEMP_DIR_PATH_MAX];
    const skiff_job_request other = request_named("Other.iso", other_path, sizeof other_path);
    uint32_t second = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &other, &second));
    TEST_ASSERT_EQUAL_UINT32(first + 1, second);
    skiff_jobs_destroy(jobs);
    create_jobs();
    skiff_job list[SKIFF_JOBS_MAX];
    TEST_ASSERT_EQUAL_size_t(2, skiff_jobs_list(jobs, list, SKIFF_JOBS_MAX));
    TEST_ASSERT_EQUAL_STRING("Skiff Test", list[0].title);
    TEST_ASSERT_EQUAL_STRING(target, list[0].target);
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, list[0].size);
    TEST_ASSERT_EQUAL_HEX32(body_crc, list[0].crc32);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, list[1].state);
    TEST_PRINTF("ids keep counting after a restart");
    char third_path[TEMP_DIR_PATH_MAX];
    const skiff_job_request third = request_named("Third.iso", third_path, sizeof third_path);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &third, &id));
    TEST_ASSERT_EQUAL_UINT32(second + 1, id);
}

static void test_the_same_file_is_not_queued_twice(void) {
    const uint32_t id = add_job();
    TEST_ASSERT_EQUAL_UINT32(id, add_job());
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, NULL, 0));
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_PRINTF("a finished one is queued again, under its id");
    TEST_ASSERT_EQUAL_UINT32(id, add_job());
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, NULL, 0));
}

static void test_a_full_queue_makes_room_from_finished_jobs_only(void) {
    char name[32];
    uint32_t first = 0;
    for (int i = 0; i < SKIFF_JOBS_MAX; i++) {
        snprintf(name, sizeof name, "Game %02d.iso", i);
        char path[TEMP_DIR_PATH_MAX];
        const skiff_job_request request = request_named(name, path, sizeof path);
        uint32_t id = 0;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
        first = i == 0 ? id : first;
    }
    char extra_path[TEMP_DIR_PATH_MAX];
    const skiff_job_request extra = request_named("Extra.iso", extra_path, sizeof extra_path);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_BUFFER_TOO_SMALL, skiff_jobs_add(jobs, &extra, &id));
    TEST_PRINTF("a cancelled job is finished, so it makes room");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, first));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &extra, &id));
    TEST_ASSERT_EQUAL_size_t(SKIFF_JOBS_MAX, skiff_jobs_list(jobs, NULL, 0));
    skiff_job list[1];
    skiff_jobs_list(jobs, list, 1);
    TEST_ASSERT_NOT_EQUAL_UINT32(first, list[0].id);
}

static void test_unusable_requests_are_refused(void) {
    uint32_t id = 0;
    skiff_job_request request = request_for("Bad\x01name.iso", target);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    request = request_for("", target);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    request = request_for(FILE_NAME, "");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    request = request_for(FILE_NAME, target);
    request.size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    request.size = SKIFF_STORAGE_MAX_FILE_BYTES + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    request.size = BODY_BYTES;
    request.rom_id = 1000000000000000ULL;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    request = request_for(FILE_NAME, target);
    request.title = NULL;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_ASSERT_EQUAL_STRING("", job_with(id).title);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(NULL, &request, &id));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, NULL, &id));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, NULL));
}

static void test_a_job_the_file_cannot_hold_is_not_added(void) {
    add_job();
    storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
    storage.write_budget = storage.bytes_written + 3;
    storage.write_error = SKIFF_ERR_STORAGE_NO_SPACE;
    char other_path[TEMP_DIR_PATH_MAX];
    const skiff_job_request other = request_named("Other.iso", other_path, sizeof other_path);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_NO_SPACE, skiff_jobs_add(jobs, &other, &id));
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, NULL, 0));
    storage.write_error = SKIFF_OK;
    TEST_PRINTF("and the id it would have had is still free");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &other, &id));
    TEST_ASSERT_EQUAL_UINT32(2, id);
}

static void test_a_damaged_queue_file_starts_an_empty_queue(void) {
    skiff_jobs_destroy(jobs);
    write_text(queue_path, "{\"version\":1,\"next_id\":3,\"jobs\":[{\"id\":");
    create_jobs();
    TEST_ASSERT_EQUAL_size_t(0, skiff_jobs_list(jobs, NULL, 0));
    skiff_jobs_destroy(jobs);
    write_text(queue_path, "{\"version\":3,\"next_id\":1,\"jobs\":[]}");
    create_jobs();
    TEST_ASSERT_EQUAL_size_t(0, skiff_jobs_list(jobs, NULL, 0));
    skiff_log_flush(logger);
    char log_text[TEXT_MAX];
    read_text(log_path, log_text, sizeof log_text);
    TEST_PRINTF("log:\n%s", log_text);
    TEST_ASSERT_NOT_NULL(strstr(log_text, "the queue file is not usable"));
}

static void test_an_unusable_job_is_dropped_and_the_rest_kept(void) {
    skiff_jobs_destroy(jobs);
    write_text(queue_path,
               "{\"version\":1,\"next_id\":2,\"jobs\":["
               "{\"id\":5,\"rom_id\":7,\"title\":\"A\",\"file_name\":\"a.iso\",\"target\":"
               "\"ms0:/ISO/a.iso\",\"size\":10,\"crc32\":\"0000000a\",\"state\":\"active\","
               "\"error\":111,\"attempts\":2},"
               "{\"id\":6,\"rom_id\":7,\"title\":\"B\",\"file_name\":\"\",\"target\":\"x\","
               "\"size\":10,\"crc32\":null,\"state\":\"queued\",\"error\":0,\"attempts\":0},"
               "{\"id\":5,\"rom_id\":8,\"title\":\"dup\",\"file_name\":\"d.iso\",\"target\":\"x\","
               "\"size\":10,\"state\":\"queued\",\"error\":0,\"attempts\":0},"
               "{\"id\":7,\"rom_id\":9,\"title\":\"same\",\"file_name\":\"s.iso\",\"target\":"
               "\"MS0:/ISO/A.ISO.part\",\"size\":10,\"state\":\"queued\",\"error\":0,"
               "\"attempts\":0}]}");
    create_jobs();
    skiff_job list[SKIFF_JOBS_MAX];
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, list, SKIFF_JOBS_MAX));
    TEST_PRINTF("left active by a quit: queued again; the error and attempts stay");
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, list[0].state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_NET_CONNECTION_LOST, list[0].error);
    TEST_ASSERT_EQUAL_UINT32(2, list[0].attempts);
    TEST_PRINTF("the counter fell behind its jobs: ids are never reused");
    const skiff_job_request request = request_for(FILE_NAME, target);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_ASSERT_EQUAL_UINT32(8, id);
}

static void test_the_queue_file_round_trips(void) {
    skiff_job written[2];
    memset(written, 0, sizeof written);
    written[0].id = 1;
    written[0].rom_id = 999999999999999ULL;
    snprintf(written[0].title, sizeof written[0].title, "Caf\xC3\xA9 \"quoted\" \\ game");
    snprintf(written[0].file_name, sizeof written[0].file_name, "%s", FILE_NAME);
    snprintf(written[0].target, sizeof written[0].target, "ms0:/ISO/%s", FILE_NAME);
    written[0].size = SKIFF_STORAGE_MAX_FILE_BYTES;
    written[0].has_crc32 = 1;
    written[0].crc32 = 0xCBF43926U;
    written[0].state = SKIFF_JOB_FAILED;
    written[0].error = SKIFF_ERR_ROMM_CHECKSUM;
    written[0].attempts = 6;
    written[0].replace_target = 1;
    written[0].replace_size = 123456789;
    written[0].own_folder = 1;
    written[1] = written[0];
    written[1].own_folder = 0;
    written[1].replace_target = 0;
    written[1].replace_size = 0;
    written[1].id = 4;
    written[1].has_crc32 = 0;
    written[1].crc32 = 0;
    written[1].state = SKIFF_JOB_CANCELLED;
    char text[TEXT_MAX];
    size_t length = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_format(written, 2, 5, text, sizeof text, &length));
    TEST_PRINTF("%s", text);
    skiff_job read[SKIFF_JOBS_MAX];
    size_t count = 0;
    uint32_t next_id = 0;
    size_t dropped = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_jobs_parse(text, length, read, &count, &next_id, &dropped));
    TEST_ASSERT_EQUAL_size_t(2, count);
    TEST_ASSERT_EQUAL_size_t(0, dropped);
    TEST_ASSERT_EQUAL_UINT32(5, next_id);
    TEST_ASSERT_EQUAL_MEMORY(&written[0], &read[0], sizeof read[0]);
    TEST_ASSERT_EQUAL_MEMORY(&written[1], &read[1], sizeof read[1]);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_BUFFER_TOO_SMALL,
                          skiff_jobs_format(written, 2, 5, text, length, &length));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_CONFIG_PARSE,
                          skiff_jobs_parse("[]", 2, read, &count, &next_id, &dropped));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_format(written, SKIFF_JOBS_MAX + 1, 5,
                                                                   text, sizeof text, &length));
}

static void test_a_queue_file_without_the_replace_flag_never_replaces(void) {
    static const char OLDER[] =
        "{\"version\":1,\"next_id\":2,\"jobs\":[{\"id\":1,\"rom_id\":7,\"title\":\"\","
        "\"file_name\":\"Game.iso\",\"target\":\"ms0:/ISO/Game.iso\",\"size\":10,"
        "\"crc32\":null,\"state\":\"queued\",\"error\":0,\"attempts\":0}]}";
    skiff_job read[SKIFF_JOBS_MAX];
    size_t count = 0;
    uint32_t next_id = 0;
    size_t dropped = 0;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_jobs_parse(OLDER, sizeof OLDER - 1, read, &count, &next_id, &dropped));
    TEST_ASSERT_EQUAL_size_t(1, count);
    TEST_ASSERT_EQUAL_INT(0, read[0].replace_target);
    TEST_PRINTF("a mistyped flag drops the job, as any other mistyped field");
    static const char MISTYPED[] =
        "{\"version\":1,\"next_id\":2,\"jobs\":[{\"id\":1,\"rom_id\":7,\"title\":\"\","
        "\"file_name\":\"Game.iso\",\"target\":\"ms0:/ISO/Game.iso\",\"size\":10,"
        "\"crc32\":null,\"state\":\"queued\",\"error\":0,\"attempts\":0,\"replace\":1}]}";
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_parse(MISTYPED, sizeof MISTYPED - 1, read, &count,
                                                     &next_id, &dropped));
    TEST_ASSERT_EQUAL_size_t(0, count);
    TEST_ASSERT_EQUAL_size_t(1, dropped);
    TEST_PRINTF("replacing needs the size of the copy it may replace");
    static const char NO_SIZE[] =
        "{\"version\":1,\"next_id\":2,\"jobs\":[{\"id\":1,\"rom_id\":7,\"title\":\"\","
        "\"file_name\":\"Game.iso\",\"target\":\"ms0:/ISO/Game.iso\",\"size\":10,"
        "\"crc32\":null,\"state\":\"queued\",\"error\":0,\"attempts\":0,\"replace\":true}]}";
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_jobs_parse(NO_SIZE, sizeof NO_SIZE - 1, read, &count, &next_id, &dropped));
    TEST_ASSERT_EQUAL_size_t(0, count);
}

static void test_retry_and_clear_finished(void) {
    const uint32_t id = add_job();
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_retry(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_NOT_FOUND, skiff_jobs_retry(jobs, id + 99));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_NOT_FOUND, skiff_jobs_cancel(jobs, id + 99));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_retry(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_clear_finished(jobs));
    TEST_ASSERT_EQUAL_size_t(0, skiff_jobs_list(jobs, NULL, 0));
}

static void test_events_coalesce_progress_and_drop_the_oldest(void) {
    add_job();
    run();
    TEST_PRINTF("a finished job's last progress is superseded by its state");
    TEST_ASSERT_EQUAL_INT(0, count_events(SKIFF_JOBS_EVENT_PROGRESS, -1));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, events[event_count - 1].state);
    event_count = 0;
    enum { ADDED = SKIFF_JOBS_EVENTS_MAX + 4 };
    uint32_t ids[ADDED];
    char name[32];
    for (int i = 0; i < ADDED; i++) {
        snprintf(name, sizeof name, "More %02d.iso", i);
        char path[TEMP_DIR_PATH_MAX];
        const skiff_job_request request = request_named(name, path, sizeof path);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &ids[i]));
    }
    drain_events();
    TEST_PRINTF("a UI that fell behind finds the newest %d events", SKIFF_JOBS_EVENTS_MAX);
    TEST_ASSERT_EQUAL_size_t(SKIFF_JOBS_EVENTS_MAX, event_count);
    TEST_ASSERT_EQUAL_UINT32(ids[ADDED - SKIFF_JOBS_EVENTS_MAX], events[0].job_id);
    TEST_ASSERT_EQUAL_UINT32(ids[ADDED - 1], events[event_count - 1].job_id);
    skiff_jobs_event none;
    TEST_ASSERT_EQUAL_INT(0, skiff_jobs_next_event(jobs, &none));
}

static void test_player_changes_the_file_cannot_hold_are_undone(void) {
    const uint32_t id = add_job();
    storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
    storage.sync_error = SKIFF_ERR_STORAGE_IO;
    TEST_PRINTF("a cancel the queue file refuses leaves the job queued");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    storage.sync_error = SKIFF_OK;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    storage.sync_error = SKIFF_ERR_STORAGE_IO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_jobs_retry(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_jobs_clear_finished(jobs));
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, NULL, 0));
    storage.sync_error = SKIFF_OK;
    TEST_PRINTF("and the file still says what the queue shows");
    skiff_jobs_destroy(jobs);
    create_jobs();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
}

static void test_a_cancel_whose_files_cannot_be_deleted_is_refused(void) {
    const uint32_t id = add_job();
    char folder[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "ISO", folder, sizeof folder));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdir(posix, folder));
    write_text(part, "partial");
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.remove_error = SKIFF_ERR_STORAGE_IO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_jobs_cancel(jobs, id));
    TEST_PRINTF("not runnable, and a retry would resume from what is left");
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, job_with(id).error);
}

static void test_a_refused_cancel_keeps_the_progress(void) {
    const uint32_t id = add_job();
    char folder[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "ISO", folder, sizeof folder));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdir(posix, folder));
    write_text(part, "partial");
    storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
    storage.sync_error = SKIFF_ERR_STORAGE_IO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_TRUE(exists(part));
}

static void test_two_jobs_never_write_to_one_target(void) {
    const uint32_t id = add_job();
    char other_case[TEMP_DIR_PATH_MAX];
    snprintf(other_case, sizeof other_case, "%s", target);
    char *name = strrchr(other_case, '/') + 1;
    name[0] = (char)(name[0] == 'S' ? 's' : 'S');
    skiff_job_request other = request_for("Another file.iso", other_case);
    uint32_t other_id = 0;
    TEST_PRINTF("another ROM's file on the same path, even in another case, is refused");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &other, &other_id));
    TEST_PRINTF("nor one whose target is the first job's .part or .resume file");
    char sidecar[TEMP_DIR_PATH_MAX + sizeof SKIFF_DOWNLOAD_STATE_SUFFIX];
    snprintf(sidecar, sizeof sidecar, "%s" SKIFF_DOWNLOAD_STATE_SUFFIX, target);
    const skiff_job_request on_sidecar = request_for("Sidecar.iso", sidecar);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &on_sidecar, &other_id));
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_PRINTF("once the first job is done the path is the installer's to decide");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &other, &other_id));
}

static void test_a_target_too_long_for_its_partial_files_is_refused(void) {
    char long_target[SKIFF_DOWNLOAD_PATH_MAX];
    const size_t room = SKIFF_DOWNLOAD_PATH_MAX - sizeof SKIFF_DOWNLOAD_STATE_SUFFIX;
    memset(long_target, 'a', room + 1);
    long_target[room + 1] = '\0';
    long_target[0] = '/';
    skiff_job_request request = request_for(FILE_NAME, long_target);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
    long_target[room] = '\0';
    request = request_for(FILE_NAME, long_target);
    TEST_PRINTF("%zu bytes leave room for \".resume\"", strlen(long_target));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
}

/* ---- Running ---- */

static void test_a_job_downloads_into_a_folder_it_creates(void) {
    const uint32_t id = add_job();
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, job_with(id).error);
    TEST_ASSERT_EQUAL_UINT32(1, job_with(id).attempts);
    assert_complete();
    TEST_ASSERT_EQUAL_INT(1, env_state.opens);
    TEST_ASSERT_EQUAL_INT(1, proxy.destroys);
    TEST_ASSERT_EQUAL_UINT64(0, env_state.slept_ms);
    TEST_PRINTF("the token goes in the request, the PSP is kept awake");
    TEST_ASSERT_NOT_NULL(strstr(transport.log[0].headers, "Authorization: Bearer " TOKEN));
    TEST_ASSERT_GREATER_THAN_INT(0, env_state.keep_awakes);
    TEST_PRINTF("the UI saw queued, active, done");
    TEST_ASSERT_EQUAL_INT(3, count_events(SKIFF_JOBS_EVENT_STATE, -1));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, events[0].state);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_ACTIVE, events[1].state);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, events[event_count - 1].state);
    int ran = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
}

static void test_the_log_is_written_right_after_each_block(void) {
    add_job();
    run();
    TEST_PRINTF("info lines wait in memory; the engine's writes let them out while the job runs");
    char log_text[TEXT_MAX];
    read_text(log_path, log_text, sizeof log_text);
    TEST_PRINTF("log:\n%s", log_text);
    TEST_ASSERT_NOT_NULL(strstr(log_text, "job 1: start"));
    TEST_ASSERT_NULL(strstr(log_text, TOKEN));
}

static void test_progress_reports_bytes_and_speed(void) {
    add_job();
    env_state.peek_at = 1500;
    run();
    int progress = 0;
    for (size_t i = 0; i < event_count; i++) {
        if (events[i].kind == SKIFF_JOBS_EVENT_PROGRESS) {
            progress++;
            TEST_PRINTF("progress %llu of %llu at %llu B/s", (unsigned long long)events[i].done,
                        (unsigned long long)events[i].total,
                        (unsigned long long)events[i].bytes_per_s);
            TEST_ASSERT_GREATER_THAN_UINT64(MIB, events[i].done);
            TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, events[i].total);
            TEST_ASSERT_GREATER_THAN_UINT64(0, events[i].bytes_per_s);
        }
    }
    TEST_PRINTF("only the latest progress waited for the UI");
    TEST_ASSERT_EQUAL_INT(1, progress);
}

static void test_an_error_a_retry_cannot_fix_fails_the_job(void) {
    char missing_path[TEMP_DIR_PATH_MAX];
    skiff_job_request request = request_named("Missing.iso", missing_path, sizeof missing_path);
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_NOT_FOUND, job_with(id).error);
    TEST_ASSERT_EQUAL_UINT32(1, job_with(id).attempts);
    TEST_ASSERT_EQUAL_UINT64(0, env_state.slept_ms);
    TEST_PRINTF("a failed job has no file to hand over");
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
}

static void test_a_file_found_at_the_target_fails_the_job_and_keeps_it(void) {
    serve();
    place_at_target("mine");
    const uint32_t id = add_job();
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_NAME_TAKEN, job_with(id).error);
    char kept[8];
    read_text(target, kept, sizeof kept);
    TEST_ASSERT_EQUAL_STRING("mine", kept);
    TEST_PRINTF("moved away by the player, a retry finishes from the kept download");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_remove(posix, target));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_retry(jobs, id));
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    assert_complete();
}

static void test_skiffs_own_copy_is_replaced_when_the_job_says_so(void) {
    serve();
    static const char OLDER_COPY[] = "an older copy Skiff installed";
    place_at_target(OLDER_COPY);
    skiff_job_request request = request_for(FILE_NAME, target);
    request.replace_target = 1;
    request.replace_size = sizeof OLDER_COPY - 1;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_ASSERT_EQUAL_INT(1, job_with(id).replace_target);
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    assert_complete();
}

static void test_a_connection_lost_with_progress_is_retried_at_once(void) {
    const uint32_t id = add_job();
    env_state.script[0].fail_mid_body = SKIFF_ERR_NET_CONNECTION_LOST;
    env_state.script[0].fail_after_bytes = MIB + 100;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT32(2, job_with(id).attempts);
    TEST_ASSERT_EQUAL_UINT64(0, env_state.slept_ms);
    TEST_ASSERT_EQUAL_INT(0, env_state.rejoins);
    TEST_PRINTF("the second attempt resumed with a range on a new connection");
    TEST_ASSERT_TRUE(transport.log[1].has_range);
    TEST_ASSERT_EQUAL_INT(2, proxy.destroys);
    assert_complete();
}

static void test_attempts_that_get_nothing_back_off_then_fail(void) {
    const uint32_t id = add_job();
    for (int i = 0; i < SCRIPT_MAX; i++) {
        env_state.script[i].fail_before_response = SKIFF_ERR_NET_CONNECT;
    }
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_NET_CONNECT, job_with(id).error);
    TEST_ASSERT_EQUAL_UINT32(SKIFF_JOBS_IDLE_ATTEMPTS_MAX, job_with(id).attempts);
    TEST_PRINTF("waits of 1, 2, 4, 8 and 16 s between the six attempts");
    TEST_ASSERT_EQUAL_UINT64(31000, env_state.slept_ms);
    TEST_ASSERT_EQUAL_INT(5, count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_RETRYING));
    uint32_t expected = SKIFF_JOBS_BACKOFF_FIRST_MS;
    for (size_t i = 0; i < event_count; i++) {
        if (events[i].kind == SKIFF_JOBS_EVENT_RECOVERY && events[i].step == SKIFF_JOBS_RETRYING) {
            TEST_ASSERT_EQUAL_UINT32(expected, events[i].retry_in_ms);
            expected *= 2;
        }
    }
}

static void test_bytes_received_reset_the_count_of_idle_attempts(void) {
    const uint32_t id = add_job();
    for (int i = 0; i < SCRIPT_MAX; i++) {
        env_state.script[i].fail_before_response = SKIFF_ERR_NET_TIMEOUT;
    }
    /* Five idle attempts, then one that gets a block, then five idle again, then success. */
    env_state.script[5].fail_before_response = SKIFF_OK;
    env_state.script[5].fail_mid_body = SKIFF_ERR_NET_TIMEOUT;
    env_state.script[5].fail_after_bytes = MIB + 1;
    env_state.script[11].fail_before_response = SKIFF_OK;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT32(12, job_with(id).attempts);
    assert_complete();
}

static void test_with_the_switch_off_the_runner_waits_without_failing(void) {
    const uint32_t id = add_job();
    env_state.switch_off_at = 300;
    env_state.switch_back_after_sleeps = 400;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT32(2, job_with(id).attempts);
    TEST_PRINTF("100 s with the switch off cost no failed attempt; then the profile is rejoined");
    TEST_ASSERT_EQUAL_UINT64(400 * SKIFF_JOBS_POLL_MS, env_state.slept_ms);
    TEST_ASSERT_EQUAL_INT(1, count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_WAITING_FOR_WIFI));
    TEST_ASSERT_EQUAL_INT(1, env_state.rejoins);
    TEST_ASSERT_EQUAL_INT(0, env_state.reloads);
    size_t wait = 0;
    while (wait < event_count && !(events[wait].kind == SKIFF_JOBS_EVENT_RECOVERY &&
                                   events[wait].step == SKIFF_JOBS_WAITING_FOR_WIFI)) {
        wait++;
    }
    TEST_PRINTF("event %zu of %zu is the wait for the Wi-Fi; the one before it is the progress the "
                "switch cut: %s",
                wait, event_count,
                wait > 0 && events[wait - 1].kind == SKIFF_JOBS_EVENT_PROGRESS ? "yes" : "no");
    TEST_ASSERT_TRUE(wait > 0 && wait < event_count);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOBS_EVENT_PROGRESS, events[wait - 1].kind);
    TEST_ASSERT_EQUAL_UINT32(id, events[wait - 1].job_id);
    TEST_ASSERT_TRUE(events[wait - 1].done > 0);
    assert_complete();
}

static void test_after_a_suspend_the_profile_is_rejoined(void) {
    const uint32_t id = add_job();
    env_state.suspend_at = 600;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(1, env_state.rejoins);
    TEST_ASSERT_EQUAL_INT(1, count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_REJOINING));
    assert_complete();
}

static void test_a_memory_stick_error_across_a_suspend_costs_only_the_attempt(void) {
    const uint32_t id = add_job();
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.write_budget = MIB + 10;
    storage.write_error = SKIFF_ERR_STORAGE_IO;
    env_state.suspend_on_storage_error = 1;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT32(2, job_with(id).attempts);
    TEST_ASSERT_EQUAL_INT(1, env_state.rejoins);
    assert_complete();
}

static void test_batch_waits_for_the_stick_after_resume(void) {
    const uint32_t first = add_job();
    char path[TEMP_DIR_PATH_MAX];
    const skiff_job_request another = request_named("Next.iso", path, sizeof path);
    uint32_t second = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &another, &second));
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.write_budget = MIB + 10;
    storage.write_error = SKIFF_ERR_STORAGE_IO;
    env_state.suspend_on_storage_error = 1;
    env_state.resume_after_sleeps = 30;
    env_state.media_after_sleeps = 36;
    run();
    report(first);
    TEST_ASSERT_EQUAL_INT(36, env_state.sleeps);
    TEST_ASSERT_EQUAL_INT(1,
                          count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_WAITING_FOR_STORAGE));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(first).state);
    TEST_ASSERT_EQUAL_UINT32(2, job_with(first).attempts);
    TEST_ASSERT_EQUAL_INT(1, env_state.rejoins);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(second).state);
    assert_complete();
    snprintf(route->path, sizeof route->path, "/api/roms/7/content/Next.iso");
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(second).state);
    TEST_ASSERT_TRUE(exists(path));
}

static void test_a_queue_save_cut_by_the_suspend_does_not_fail_the_download(void) {
    const uint32_t id = add_job();
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.write_budget = MIB + 10;
    storage.write_error = SKIFF_ERR_STORAGE_IO;
    env_state.suspend_on_storage_error = 1;
    env_state.suspend_cuts_queue_save = 1;
    run();
    report(id);
    TEST_PRINTF("the storage was taken as back after %d sleeps", env_state.sleeps);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT32(2, job_with(id).attempts);
    TEST_ASSERT_TRUE(exists(queue_path));
    assert_complete();
}

static void test_missing_media_does_not_consume_the_next_job(void) {
    const uint32_t id = add_job();
    TEST_PRINTF("no Memory Stick before the job starts: it stays queued, and runs once it is back");
    storage.cut_after_changes = storage.changes;
    int ran = -1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(0, env_state.opens);
    storage.cut_after_changes = 0;
    run();
    assert_complete();
}

static void test_cancelling_a_job_during_the_resume_wait(void) {
    const uint32_t id = add_job();
    TEST_PRINTF(
        "the Memory Stick is gone after a suspend, and the player cancels while Skiff waits "
        "for it");
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.write_budget = MIB + 10;
    storage.write_error = SKIFF_ERR_STORAGE_NO_MEDIA;
    env_state.suspend_on_storage_error = 1;
    env_state.resume_after_sleeps = 20;
    env_state.cancel_after_sleeps = 2;
    env_state.cancel_id = id;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(2, env_state.sleeps);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(0, env_state.rejoins);
    TEST_ASSERT_FALSE(exists(part));
    TEST_ASSERT_FALSE(exists(state_file));
}

static void test_a_cancel_the_stick_cannot_save_never_strands_the_partial_files(void) {
    const uint32_t id = add_job();
    TEST_PRINTF("the player cancels during the wait, and the queue file cannot be saved either");
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.write_budget = MIB + 10;
    storage.write_error = SKIFF_ERR_STORAGE_NO_MEDIA;
    env_state.suspend_on_storage_error = 1;
    env_state.resume_after_sleeps = 20;
    env_state.cancel_after_sleeps = 2;
    env_state.cancel_id = id;
    env_state.refuse_saves_at_cancel = 1;
    run();
    report(id);
    TEST_ASSERT_TRUE(exists(part));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, job_with(id).error);

    TEST_PRINTF("the stick is back: another change saves the queue, and Clear keeps the job");
    storage.sync_error = SKIFF_OK;
    char path[TEMP_DIR_PATH_MAX];
    const skiff_job_request another = request_named("Next.iso", path, sizeof path);
    uint32_t second = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &another, &second));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_clear_finished(jobs));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);

    TEST_PRINTF("cancelled again: now its files go");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_FALSE(exists(part));
    TEST_ASSERT_FALSE(exists(state_file));
}

static void test_a_memory_stick_error_without_a_suspend_fails_the_job(void) {
    const uint32_t id = add_job();
    storage.fail_suffix = SKIFF_DOWNLOAD_PART_SUFFIX;
    storage.write_budget = MIB + 10;
    storage.write_error = SKIFF_ERR_STORAGE_IO;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, job_with(id).error);
}

static void test_when_rejoining_fails_the_modules_are_reloaded(void) {
    const uint32_t id = add_job();
    env_state.suspend_at = 600;
    env_state.rejoin_result = SKIFF_ERR_NET_WIFI_JOIN;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(1, env_state.rejoins);
    TEST_ASSERT_EQUAL_INT(1, env_state.reloads);
    TEST_ASSERT_EQUAL_INT(1, count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_RELOADING));
}

static void test_a_network_that_never_comes_back_fails_the_job(void) {
    const uint32_t id = add_job();
    env_state.suspend_at = 600;
    env_state.rejoin_result = SKIFF_ERR_NET_WIFI_JOIN;
    env_state.reload_result = SKIFF_ERR_NET_WIFI_JOIN;
    for (int i = 1; i < SCRIPT_MAX; i++) {
        env_state.script[i].fail_before_response = SKIFF_ERR_NET_CONNECT;
    }
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_TRUE(exists(part));
    TEST_PRINTF("the progress stays for a retry");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_retry(jobs, id));
    env_state.rejoin_result = SKIFF_OK;
    env_state.online = 1;
    memset(env_state.script, 0, sizeof env_state.script);
    env_state.opens = 0;
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_TRUE(transport.log[transport.log_count - 1].has_range);
}

static void test_a_cancel_mid_transfer_stops_and_deletes_the_progress(void) {
    const uint32_t id = add_job();
    env_state.cancel_at = 900;
    env_state.cancel_id = id;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_CANCELLED, job_with(id).error);
    TEST_ASSERT_FALSE(exists(part));
    TEST_ASSERT_FALSE(exists(state_file));
    TEST_ASSERT_FALSE(exists(target));
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
}

static void test_a_cancel_during_a_wait_ends_the_wait(void) {
    const uint32_t id = add_job();
    for (int i = 0; i < SCRIPT_MAX; i++) {
        env_state.script[i].fail_before_response = SKIFF_ERR_NET_CONNECT;
    }
    env_state.cancel_after_sleeps = 1;
    env_state.cancel_id = id;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_PRINTF("the 1 s wait ended at its first step");
    TEST_ASSERT_EQUAL_UINT64(SKIFF_JOBS_POLL_MS, env_state.slept_ms);
}

/* ---- Files RomM converts ---- */

#define CONVERTED_PATH CONTENT_PATH "?format=cso"
#define CONVERTED_NAME "Skiff Test.cso"
/* A synthetic CSO of a disc of CSO_BLOCKS sectors: header, index, every block stored as it is. */
#define CSO_BLOCKS 8U
#define CSO_SECTOR 2048U
#define CSO_HEADER 24U
#define CSO_INDEX ((CSO_BLOCKS + 1) * 4U)
#define CSO_BYTES (CSO_HEADER + CSO_INDEX + CSO_BLOCKS * CSO_SECTOR)
#define LOG_TEXT_MAX (64 * 1024)
#define PENDING_202(retry_after) "HTTP/1.1 202 Accepted\r\n" retry_after "Content-Length: 0\r\n\r\n"

static char converted_target[TEMP_DIR_PATH_MAX];
/* The CRC-32 of the CSO serve_conversion() serves last. */
static uint32_t cso_crc32;

static void put_le32(unsigned char *at, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        at[i] = (unsigned char)(value >> (8 * i));
    }
}

/* RomM answers 202 to the first `pending` requests to path (each answer one of `answers`, in
 * order, the last repeated), then serves the CSO (or `damaged` bytes in its place). */
static void serve_conversion_at(const char *path, const char *const *answers, size_t answer_count,
                                int pending, int damaged) {
    for (int i = 0; i < pending; i++) {
        const char *answer = answers[(size_t)i < answer_count ? (size_t)i : answer_count - 1];
        fake_route *wait = fake_transport_add_raw(&transport, path, answer, strlen(answer));
        TEST_ASSERT_NOT_NULL(wait);
        wait->max_uses = 1;
    }
    static unsigned char cso[CSO_BYTES];
    memset(cso, 0, sizeof cso);
    static const unsigned char MAGIC[] = {'C', 'I', 'S', 'O'};
    static const unsigned char NOT_MAGIC[] = {'H', 'T', 'M', 'L'};
    memcpy(cso, damaged ? NOT_MAGIC : MAGIC, sizeof MAGIC);
    put_le32(cso + 4, CSO_HEADER);
    put_le32(cso + 8, CSO_BLOCKS * CSO_SECTOR);
    put_le32(cso + 16, CSO_SECTOR);
    cso[20] = 1;
    for (uint32_t block = 0; block <= CSO_BLOCKS; block++) {
        put_le32(cso + CSO_HEADER + (size_t)4 * block, CSO_HEADER + CSO_INDEX + block * CSO_SECTOR);
    }
    cso_crc32 = (uint32_t)crc32(0L, cso, (uInt)CSO_BYTES);
    char headers[HEADERS_MAX];
    const int used = snprintf(headers, sizeof headers,
                              "HTTP/1.1 200 OK\r\nETag: %s\r\nContent-Length: %u\r\n\r\n", ETAG,
                              (unsigned)CSO_BYTES);
    char *raw = malloc((size_t)used + CSO_BYTES);
    TEST_ASSERT_NOT_NULL(raw);
    memcpy(raw, headers, (size_t)used);
    memcpy(raw + used, cso, CSO_BYTES);
    TEST_ASSERT_NOT_NULL(fake_transport_add_raw(&transport, path, raw, (size_t)used + CSO_BYTES));
    free(raw);
}

static void serve_conversion(const char *const *answers, size_t answer_count, int pending,
                             int damaged) {
    serve_conversion_at(CONVERTED_PATH, answers, answer_count, pending, damaged);
}

static uint32_t add_converted_job(void) {
    TEST_ASSERT_TRUE(
        temp_dir_path(dir, "ISO/" CONVERTED_NAME, converted_target, sizeof converted_target));
    skiff_job_request request = request_for(FILE_NAME, converted_target);
    request.format = SKIFF_ROMM_FORMAT_CSO;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    return id;
}

/* ---- A file that is one of its ROM's several: a disc's cue sheet ---- */

#define MEMBER_FILE_ID 31U
#define MEMBER_PATH CONVERTED_PATH "&file_ids=31"

static void test_a_file_of_several_is_asked_for_by_its_id(void) {
    serve_conversion_at(MEMBER_PATH, NULL, 0, 0, 0);
    TEST_ASSERT_TRUE(
        temp_dir_path(dir, "ISO/" CONVERTED_NAME, converted_target, sizeof converted_target));
    skiff_job_request request = request_for(FILE_NAME, converted_target);
    request.format = SKIFF_ROMM_FORMAT_CSO;
    request.file_id = MEMBER_FILE_ID;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_ASSERT_EQUAL_UINT64(MEMBER_FILE_ID, job_with(id).file_id);
    run();
    report(id);
    TEST_PRINTF("requested: %s", transport.log[0].url);
    TEST_ASSERT_EQUAL_STRING(SERVER MEMBER_PATH, transport.log[0].url);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_TRUE(exists(converted_target));

    TEST_PRINTF("one file of several is never asked for as stored, nor by an id JSON cannot hold");
    char other[TEMP_DIR_PATH_MAX];
    skiff_job_request stored = request_named("Other.iso", other, sizeof other);
    stored.file_id = MEMBER_FILE_ID;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &stored, &id));
    stored.format = SKIFF_ROMM_FORMAT_CSO;
    stored.file_id = 1000000000000000ULL;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &stored, &id));
}

static void test_a_queue_file_keeps_the_id_of_a_file_of_several(void) {
    static const char JOB[] =
        "{\"version\":2,\"next_id\":2,\"jobs\":[{\"id\":1,\"rom_id\":7,\"title\":\"\","
        "\"file_name\":\"Game.cue\",\"target\":\"ms0:/PSP/GAME/Game/EBOOT.PBP\",\"size\":10,"
        "\"crc32\":null,\"state\":\"queued\",\"error\":0,\"attempts\":0%s}]}";
    static const struct {
        const char *fields;
        size_t count;
        uint64_t file_id;
    } CASES[] = {
        {",\"format\":\"pbp\"", 1, 0},
        {",\"format\":\"pbp\",\"file_id\":31", 1, 31},
        {",\"format\":\"pbp\",\"file_id\":999999999999999", 1, 999999999999999ULL},
        {",\"format\":\"pbp\",\"file_id\":0", 0, 0},
        {",\"format\":\"pbp\",\"file_id\":1.5", 0, 0},
        {",\"format\":\"pbp\",\"file_id\":\"31\"", 0, 0},
        {",\"format\":\"pbp\",\"file_id\":1000000000000000", 0, 0},
        /* The stored file of one of several is not something Skiff downloads. */
        {",\"file_id\":31", 0, 0},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char text[TEXT_MAX];
        const int length = snprintf(text, sizeof text, JOB, CASES[i].fields);
        skiff_job read[SKIFF_JOBS_MAX];
        size_t count = 0;
        uint32_t next_id = 0;
        size_t dropped = 0;
        TEST_PRINTF("'%s'", CASES[i].fields);
        TEST_ASSERT_EQUAL_INT(
            SKIFF_OK, skiff_jobs_parse(text, (size_t)length, read, &count, &next_id, &dropped));
        TEST_ASSERT_EQUAL_size_t(CASES[i].count, count);
        if (count == 1) {
            TEST_ASSERT_EQUAL_UINT64(CASES[i].file_id, read[0].file_id);
            char written[TEXT_MAX];
            size_t written_length = 0;
            TEST_ASSERT_EQUAL_INT(
                SKIFF_OK, skiff_jobs_format(read, 1, 2, written, sizeof written, &written_length));
            TEST_ASSERT_EQUAL_INT(CASES[i].file_id != 0, strstr(written, "\"file_id\"") != NULL);
        }
    }
}

/* The waits RomM's 202s caused, in order, from the recovery events. */
static size_t conversion_waits(uint32_t *out, size_t max) {
    size_t count = 0;
    for (size_t i = 0; i < event_count && count < max; i++) {
        if (events[i].kind == SKIFF_JOBS_EVENT_RECOVERY &&
            events[i].step == SKIFF_JOBS_CONVERTING) {
            out[count++] = events[i].retry_in_ms;
        }
    }
    return count;
}

static void test_a_converted_job_waits_for_romm_then_downloads(void) {
    static const char *const ANSWERS[] = {PENDING_202("Retry-After: 30\r\n")};
    serve_conversion(ANSWERS, 1, 2, 0);
    const uint32_t id = add_converted_job();
    env_state.refuse_pause_at = 1;
    run();
    TEST_ASSERT_EQUAL_INT(0, env_state.refuse_pause_at);
    report(id);
    const skiff_job job = job_with(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job.state);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, job.error);
    TEST_ASSERT_EQUAL_UINT32(3, job.attempts);
    TEST_ASSERT_EQUAL_STRING(SERVER CONVERTED_PATH, transport.log[0].url);
    uint32_t waits[4] = {0};
    TEST_ASSERT_EQUAL_size_t(2, conversion_waits(waits, 4));
    TEST_ASSERT_EQUAL_UINT32(30000, waits[0]);
    TEST_ASSERT_EQUAL_UINT32(30000, waits[1]);
    TEST_ASSERT_EQUAL_UINT64(60000, env_state.slept_ms);
    TEST_PRINTF("kept awake %d times over the minute of waiting", env_state.keep_awakes);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(55, env_state.keep_awakes);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, env_state.rejoins, "a 202 is not a network failure");
    uint64_t size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_size(posix, converted_target, &size));
    TEST_ASSERT_EQUAL_UINT64(CSO_BYTES, size);
    TEST_ASSERT_EQUAL_INT(1, handed_over.calls);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_CSO, handed_over.job.format);
    TEST_PRINTF("the installer gets the CSO's size and CRC-32, the job keeps RomM's file's");
    TEST_ASSERT_EQUAL_UINT64(CSO_BYTES, handed_over.file.size);
    TEST_ASSERT_EQUAL_HEX32(cso_crc32, handed_over.file.crc32);
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, handed_over.job.size);
    static char log_text[LOG_TEXT_MAX];
    skiff_log_flush(logger);
    read_text(log_path, log_text, sizeof log_text);
    TEST_ASSERT_NOT_NULL(strstr(log_text, "RomM is converting it to cso, asking again in 30 s"));
    TEST_ASSERT_NOT_NULL(strstr(log_text, "RomM converted it to cso"));
}

static void test_retry_after_is_kept_within_bounds(void) {
    static const char *const ANSWERS[] = {PENDING_202("Retry-After: 1\r\n"),
                                          PENDING_202("Retry-After: 600\r\n"), PENDING_202("")};
    serve_conversion(ANSWERS, 3, 3, 0);
    const uint32_t id = add_converted_job();
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    uint32_t waits[4] = {0};
    TEST_ASSERT_EQUAL_size_t(3, conversion_waits(waits, 4));
    TEST_PRINTF("waits %u, %u, %u ms", (unsigned)waits[0], (unsigned)waits[1], (unsigned)waits[2]);
    TEST_ASSERT_EQUAL_UINT32(SKIFF_JOBS_CONVERT_WAIT_MIN_MS, waits[0]);
    TEST_ASSERT_EQUAL_UINT32(SKIFF_JOBS_CONVERT_WAIT_MAX_MS, waits[1]);
    TEST_ASSERT_EQUAL_UINT32(SKIFF_JOBS_CONVERT_WAIT_DEFAULT_MS, waits[2]);
}

static void test_a_cancel_while_romm_converts_ends_the_wait(void) {
    static const char *const ANSWERS[] = {PENDING_202("Retry-After: 30\r\n")};
    serve_conversion(ANSWERS, 1, 1, 0);
    const uint32_t id = add_converted_job();
    env_state.cancel_after_sleeps = 1;
    env_state.cancel_id = id;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_EQUAL_UINT64(SKIFF_JOBS_POLL_MS, env_state.slept_ms);
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
}

static void test_a_suspend_while_romm_converts_rejoins_before_asking_again(void) {
    static const char *const ANSWERS[] = {PENDING_202("Retry-After: 30\r\n")};
    serve_conversion(ANSWERS, 1, 1, 0);
    const uint32_t id = add_converted_job();
    env_state.suspend_after_sleeps = 3;
    env_state.online_after_suspend = 1;
    run();
    report(id);
    TEST_PRINTF("the access point still read as joined after the suspend");
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, env_state.rejoins, "rejoined before asking again");
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, env_state.opens, "on a new connection");
    TEST_ASSERT_EQUAL_INT(1, count_events(SKIFF_JOBS_EVENT_RECOVERY, SKIFF_JOBS_REJOINING));
}

static void test_romm_converting_too_long_fails_the_job(void) {
    static const char PENDING[] = PENDING_202("Retry-After: 60\r\n");
    TEST_ASSERT_NOT_NULL(
        fake_transport_add_raw(&transport, CONVERTED_PATH, PENDING, sizeof PENDING - 1));
    const uint32_t id = add_converted_job();
    run();
    report(id);
    const skiff_job job = job_with(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job.state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_CONVERSION_TIMEOUT, job.error);
    TEST_PRINTF("asked %zu times over %llu ms", transport.request_count,
                (unsigned long long)env_state.slept_ms);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(
        SKIFF_JOBS_CONVERT_TIMEOUT_MS - SKIFF_JOBS_CONVERT_WAIT_MAX_MS, env_state.slept_ms);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(SKIFF_JOBS_CONVERT_TIMEOUT_MS, env_state.slept_ms);
    TEST_ASSERT_FALSE(exists(converted_target));
}

static void test_romm_unable_to_convert_fails_at_once(void) {
    static const char REFUSED[] = "HTTP/1.1 406 Not Acceptable\r\nContent-Length: 2\r\n\r\n{}";
    TEST_ASSERT_NOT_NULL(
        fake_transport_add_raw(&transport, CONVERTED_PATH, REFUSED, sizeof REFUSED - 1));
    const uint32_t id = add_converted_job();
    run();
    report(id);
    const skiff_job job = job_with(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job.state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_CONVERSION_UNAVAILABLE, job.error);
    TEST_ASSERT_EQUAL_UINT32(1, job.attempts);
    TEST_ASSERT_EQUAL_UINT64(0, env_state.slept_ms);
}

static void test_a_damaged_conversion_fails_and_leaves_nothing(void) {
    serve_conversion(NULL, 0, 0, 1);
    const uint32_t id = add_converted_job();
    run();
    report(id);
    const skiff_job job = job_with(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job.state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_CONVERTED_DAMAGED, job.error);
    TEST_ASSERT_FALSE(exists(converted_target));
    char converted_part[TEMP_DIR_PATH_MAX + sizeof SKIFF_DOWNLOAD_PART_SUFFIX];
    snprintf(converted_part, sizeof converted_part, "%s" SKIFF_DOWNLOAD_PART_SUFFIX,
             converted_target);
    TEST_ASSERT_FALSE(exists(converted_part));
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
}

static void test_a_converted_job_survives_a_restart(void) {
    const uint32_t id = add_converted_job();
    char text[TEXT_MAX];
    read_text(queue_path, text, sizeof text);
    TEST_PRINTF("queue file: %s", text);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"version\":2"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"format\":\"cso\""));
    skiff_jobs_destroy(jobs);
    create_jobs();
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_CSO, job_with(id).format);
    TEST_PRINTF("a job that downloads the stored file writes no format");
    char other[TEMP_DIR_PATH_MAX];
    const skiff_job_request request = request_named("Other.iso", other, sizeof other);
    uint32_t stored = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &stored));
    TEST_ASSERT_NOT_EQUAL_UINT32(id, stored);
    read_text(queue_path, text, sizeof text);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_STORED, job_with(stored).format);
    const char *format = strstr(text, "\"format\"");
    TEST_ASSERT_NOT_NULL(format);
    TEST_ASSERT_NULL_MESSAGE(strstr(format + 1, "\"format\""), "only the converted job has one");
}

static void test_queue_files_and_requests_with_formats(void) {
    skiff_jobs_destroy(jobs);
    write_text(queue_path,
               "{\"version\":1,\"next_id\":3,\"jobs\":["
               "{\"id\":1,\"rom_id\":7,\"title\":\"A\",\"file_name\":\"a.iso\",\"target\":"
               "\"ms0:/ISO/a.iso\",\"size\":10,\"state\":\"queued\",\"error\":0,\"attempts\":0},"
               "{\"id\":2,\"rom_id\":8,\"title\":\"B\",\"file_name\":\"b.chd\",\"format\":\"cso\","
               "\"target\":\"ms0:/ISO/b.cso\",\"size\":10,\"state\":\"queued\",\"error\":0,"
               "\"attempts\":0}]}");
    create_jobs();
    skiff_job list[SKIFF_JOBS_MAX];
    TEST_PRINTF("a version 1 file holds only stored downloads: a format there is not one of its");
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, list, SKIFF_JOBS_MAX));
    TEST_ASSERT_EQUAL_UINT32(1, list[0].id);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_STORED, list[0].format);
    skiff_jobs_destroy(jobs);
    write_text(queue_path,
               "{\"version\":2,\"next_id\":3,\"jobs\":["
               "{\"id\":1,\"rom_id\":7,\"title\":\"A\",\"file_name\":\"a.chd\",\"format\":\"zso\","
               "\"target\":\"ms0:/ISO/a.zso\",\"size\":10,\"state\":\"queued\",\"error\":0,"
               "\"attempts\":0},"
               "{\"id\":2,\"rom_id\":8,\"title\":\"B\",\"file_name\":\"b.chd\",\"format\":\"rvz\","
               "\"target\":\"ms0:/ISO/b.rvz\",\"size\":10,\"state\":\"queued\",\"error\":0,"
               "\"attempts\":0}]}");
    create_jobs();
    TEST_PRINTF("a format Skiff does not ask for drops its job");
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, list, SKIFF_JOBS_MAX));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_ZSO, list[0].format);
    TEST_PRINTF("and a request for one is refused");
    skiff_job_request request = request_for(FILE_NAME, target);
    request.format = SKIFF_ROMM_FORMAT_COUNT;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_add(jobs, &request, &id));
}

static void test_an_active_cancel_whose_files_stay_fails_the_job(void) {
    const uint32_t id = add_job();
    env_state.cancel_at = 900;
    env_state.cancel_id = id;
    storage.fail_suffix = SKIFF_DOWNLOAD_STATE_SUFFIX;
    storage.remove_error = SKIFF_ERR_STORAGE_IO;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, job_with(id).error);
}

static void test_an_active_cancel_the_file_refuses_keeps_the_progress(void) {
    const uint32_t id = add_job();
    env_state.cancel_at = 900;
    env_state.cancel_id = id;
    storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
    /* The active state saves; from the cancel on, the queue file refuses. */
    env_state.refuse_saves_at_cancel = 1;
    run();
    report(id);
    TEST_ASSERT_TRUE(exists(part));
    TEST_ASSERT_TRUE(exists(state_file));
    storage.sync_error = SKIFF_OK;
    TEST_PRINTF("after a restart the job is queued again and resumes");
    skiff_jobs_destroy(jobs);
    create_jobs();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
}

static void test_a_retry_cannot_take_another_jobs_target(void) {
    const uint32_t first = add_job();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, first));
    skiff_job_request other = request_for("Another file.iso", target);
    uint32_t second = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &other, &second));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_retry(jobs, first));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(first).state);
}

static void test_a_queued_job_cancels_at_once(void) {
    const uint32_t id = add_job();
    char folder[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "ISO", folder, sizeof folder));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdir(posix, folder));
    write_text(part, "partial");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_FALSE(exists(part));
    int ran = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
}

static int folder_exists(const char *path) {
    skiff_storage_info info;
    return skiff_storage_stat(posix, path, &info) == SKIFF_OK && info.is_dir;
}

/* A job whose target is the EBOOT of a game folder, with a partial download in it. */
static uint32_t add_game_folder_job(int own_folder, char *folder, size_t folder_size) {
    char eboot[TEMP_DIR_PATH_MAX];
    char eboot_part[TEMP_DIR_PATH_MAX + sizeof SKIFF_DOWNLOAD_PART_SUFFIX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "PSP/GAME/Game", folder, folder_size));
    TEST_ASSERT_TRUE(temp_dir_path(dir, "PSP/GAME/Game/EBOOT.PBP", eboot, sizeof eboot));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(posix, folder));
    snprintf(eboot_part, sizeof eboot_part, "%s" SKIFF_DOWNLOAD_PART_SUFFIX, eboot);
    write_text(eboot_part, "partial");
    skiff_job_request request = request_for(FILE_NAME, eboot);
    request.own_folder = own_folder;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_ASSERT_EQUAL_INT(own_folder, job_with(id).own_folder);
    return id;
}

static void test_a_cancel_removes_the_game_folder_the_download_made(void) {
    char folder[TEMP_DIR_PATH_MAX];
    uint32_t id = add_game_folder_job(1, folder, sizeof folder);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_FALSE(folder_exists(folder));

    TEST_PRINTF("something else in the folder by then: it stays, and the cancel still counts");
    id = add_game_folder_job(1, folder, sizeof folder);
    char other[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "PSP/GAME/Game/KEYS.BIN", other, sizeof other));
    write_text(other, "the player's");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(id).state);
    TEST_ASSERT_TRUE(exists(other));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_remove(posix, other));

    TEST_PRINTF("a folder games share is never removed, even when the cancel empties it");
    id = add_game_folder_job(0, folder, sizeof folder);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, id));
    TEST_ASSERT_TRUE(folder_exists(folder));
}

static void test_a_queue_file_says_whether_the_folder_is_the_jobs_own(void) {
    static const char JOB[] =
        "{\"version\":2,\"next_id\":2,\"jobs\":[{\"id\":1,\"rom_id\":7,\"title\":\"\","
        "\"file_name\":\"Game.chd\",\"target\":\"ms0:/PSP/GAME/Game/EBOOT.PBP\",\"size\":10,"
        "\"crc32\":null,\"state\":\"queued\",\"error\":0,\"attempts\":0,\"format\":\"pbp\"%s}]}";
    static const struct {
        const char *field;
        size_t count;
        int own_folder;
    } CASES[] = {
        {"", 1, 0},
        {",\"own_folder\":true", 1, 1},
        {",\"own_folder\":false", 1, 0},
        {",\"own_folder\":1", 0, 0},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char text[TEXT_MAX];
        const int length = snprintf(text, sizeof text, JOB, CASES[i].field);
        skiff_job read[SKIFF_JOBS_MAX];
        size_t count = 0;
        uint32_t next_id = 0;
        size_t dropped = 0;
        TEST_PRINTF("'%s'", CASES[i].field);
        TEST_ASSERT_EQUAL_INT(
            SKIFF_OK, skiff_jobs_parse(text, (size_t)length, read, &count, &next_id, &dropped));
        TEST_ASSERT_EQUAL_size_t(CASES[i].count, count);
        if (count == 1) {
            TEST_ASSERT_EQUAL_INT(CASES[i].own_folder, read[0].own_folder);
            TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_PBP, read[0].format);
        }
    }
}

static void test_a_quit_leaves_the_job_queued_and_it_resumes(void) {
    const uint32_t id = add_job();
    env_state.stop_at = 1200;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_TRUE(exists(part));
    TEST_ASSERT_TRUE(exists(state_file));
    TEST_ASSERT_EQUAL_INT(0, handed_over.calls);
    TEST_PRINTF("as after a relaunch: the queue file is read again");
    skiff_jobs_destroy(jobs);
    create_jobs();
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_PRINTF("the download finished in the second launch hands its file over there");
    TEST_ASSERT_EQUAL_INT(1, handed_over.calls);
    TEST_ASSERT_TRUE(transport.log[transport.log_count - 1].has_range);
    assert_complete();
}

static void test_launch_pause_preserves_progress_and_is_reversible(void) {
    const uint32_t id = add_job();
    env_state.pause_at = 1200;
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_TRUE(exists(part));
    TEST_ASSERT_TRUE(exists(state_file));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_barrier(jobs));
    int ran = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_FALSE(ran);
    skiff_jobs_release(jobs);
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_TRUE(transport.log[transport.log_count - 1].has_range);
    assert_complete();
}

/* A launch pauses the download, whose checkpoint fails with error: the job ends as state, and the
 * launch must hear of it even though the stick, back by then, saves the queue. */
static uint32_t pause_with_a_failed_checkpoint(skiff_err error, skiff_job_state state) {
    const uint32_t id = add_job();
    env_state.pause_at = 1200;
    env_state.checkpoint_error = error;
    run();
    report(id);
    TEST_ASSERT_TRUE(exists(part));
    TEST_ASSERT_EQUAL_INT(state, job_with(id).state);
    storage.sync_error = SKIFF_OK;
    TEST_ASSERT_EQUAL_INT(error, skiff_jobs_barrier(jobs));
    skiff_jobs_release(jobs);
    return id;
}

static void test_a_failed_checkpoint_blocks_the_handoff(void) {
    TEST_PRINTF("the Memory Stick refuses the write: the job fails, and so does the launch");
    pause_with_a_failed_checkpoint(SKIFF_ERR_STORAGE_IO, SKIFF_JOB_FAILED);
}

static void test_a_checkpoint_lost_with_the_stick_blocks_the_handoff(void) {
    TEST_PRINTF("the stick is out: the job is queued for later, the launch still stops");
    const uint32_t id =
        pause_with_a_failed_checkpoint(SKIFF_ERR_STORAGE_NO_MEDIA, SKIFF_JOB_QUEUED);
    TEST_PRINTF("the next launch finds nothing wrong, and the download finishes after it");
    TEST_ASSERT_TRUE(skiff_jobs_hold(jobs, 1));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_barrier(jobs));
    skiff_jobs_release(jobs);
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    assert_complete();
}

static void test_a_checkpoint_cut_by_a_suspend_blocks_the_handoff(void) {
    TEST_PRINTF("the PSP slept under the checkpoint");
    env_state.suspend_at_pause = 1;
    pause_with_a_failed_checkpoint(SKIFF_ERR_STORAGE_IO, SKIFF_JOB_QUEUED);
}

static void test_a_stop_asked_for_between_jobs_starts_no_job(void) {
    const uint32_t id = add_job();
    skiff_jobs_request_stop(jobs);
    int ran = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
    TEST_PRINTF("still asked on the next call: the request stays until Skiff quits");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(0, env_state.opens);
}

static void test_a_transport_that_cannot_open_fails_the_job(void) {
    const uint32_t id = add_job();
    env_state.open_error = SKIFF_ERR_NET_NEEDS_ARK;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_NET_NEEDS_ARK, job_with(id).error);
}

static void test_a_folder_that_cannot_be_made_fails_the_job(void) {
    const uint32_t id = add_job();
    storage.mkdir_error = SKIFF_ERR_STORAGE_NO_SPACE;
    run();
    report(id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_FAILED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_NO_SPACE, job_with(id).error);
}

/* ---- Arguments and locking ---- */

static int is_queue_file(const char *path) {
    return strncmp(path, queue_path, strlen(queue_path)) == 0;
}

/* Every Memory Stick open and remove: the state lock must not be held, and a save of the queue
 * file must hold the commit lock. */
static void watch_io(void *ctx, const char *call, const char *path) {
    (void)ctx;
    locks.io_under_state += locks.state.held;
    if (strcmp(call, "open") == 0 && is_queue_file(path)) {
        locks.queue_opens++;
        locks.queue_opens_without_commit += !locks.commit.held;
    }
}

static void create_tracked_jobs(void) {
    skiff_jobs_destroy(jobs);
    memset(&locks, 0, sizeof locks);
    const skiff_jobs_config config = {.storage = &storage.base,
                                      .path = queue_path,
                                      .log = logger,
                                      .lock = tracked_lock_take,
                                      .unlock = tracked_lock_give,
                                      .lock_ctx = &locks.state,
                                      .save_lock_ctx = &locks.commit,
                                      .downloaded = on_downloaded,
                                      .downloaded_ctx = &handed_over};
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_create(&config, &jobs));
    storage.on_call = watch_io;
}

static void assert_locks_used_well(void) {
    TEST_PRINTF("state lock taken %d times, commit lock %d, queue file opened %d times",
                locks.state.takes, locks.commit.takes, locks.queue_opens);
    TEST_ASSERT_EQUAL_INT(0, locks.state.held);
    TEST_ASSERT_EQUAL_INT(0, locks.commit.held);
    TEST_ASSERT_EQUAL_INT(0, locks.state.nested);
    TEST_ASSERT_EQUAL_INT(0, locks.commit.nested);
    TEST_ASSERT_EQUAL_INT(0, locks.commit_under_state);
    TEST_ASSERT_EQUAL_INT(0, locks.forbidden_commits);
    TEST_ASSERT_EQUAL_INT(0, locks.io_under_state);
    TEST_ASSERT_EQUAL_INT(0, locks.queue_opens_without_commit);
}

static void test_a_finished_download_is_handed_over_before_it_shows_as_done(void) {
    create_tracked_jobs();
    const uint32_t id = add_job();
    run();
    report(id);
    TEST_PRINTF("hook ran %d time(s); the queue said %s then; locks held: state %d, commit %d",
                handed_over.calls, skiff_job_state_name(handed_over.listed_state),
                handed_over.state_held, handed_over.commit_held);
    TEST_ASSERT_EQUAL_INT(1, handed_over.calls);
    TEST_ASSERT_EQUAL_UINT32(id, handed_over.job.id);
    TEST_ASSERT_EQUAL_UINT64(ROM_ID, handed_over.job.rom_id);
    TEST_ASSERT_EQUAL_STRING(FILE_NAME, handed_over.job.file_name);
    TEST_ASSERT_EQUAL_STRING(target, handed_over.job.target);
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, handed_over.job.size);
    TEST_ASSERT_TRUE(handed_over.job.has_crc32);
    TEST_ASSERT_EQUAL_HEX32(body_crc, handed_over.job.crc32);
    TEST_PRINTF("the file in place is RomM's: the same size and CRC-32");
    TEST_ASSERT_EQUAL_UINT64(BODY_BYTES, handed_over.file.size);
    TEST_ASSERT_EQUAL_HEX32(body_crc, handed_over.file.crc32);
    TEST_PRINTF("the UI still saw it active: done comes only once the installer had its turn");
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_ACTIVE, handed_over.listed_state);
    TEST_ASSERT_EQUAL_INT(0, handed_over.state_held);
    TEST_ASSERT_EQUAL_INT(0, handed_over.commit_held);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    assert_complete();
    assert_locks_used_well();
}

static void test_saves_hold_the_commit_lock_and_never_the_state_lock(void) {
    create_tracked_jobs();
    const uint32_t id = add_job();
    env_state.script[0].fail_mid_body = SKIFF_ERR_NET_CONNECTION_LOST;
    env_state.script[0].fail_after_bytes = MIB;
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_clear_finished(jobs));
    const uint32_t again = add_job();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, again));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_retry(jobs, again));
    skiff_jobs_request_stop(jobs);
    int ran = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
    TEST_ASSERT_GREATER_THAN_INT(6, locks.queue_opens);
    TEST_ASSERT_GREATER_THAN_INT(10, locks.state.takes);
    assert_locks_used_well();
}

/* What the UI reads while a save is on the Memory Stick. */
static size_t jobs_seen_during_save;
static int events_seen_during_save;

static void read_during_save(void *ctx, const char *call, const char *path) {
    watch_io(ctx, call, path);
    if (strcmp(call, "open") == 0 && is_queue_file(path) && jobs_seen_during_save == 0) {
        jobs_seen_during_save = skiff_jobs_list(jobs, NULL, 0);
        skiff_jobs_event event;
        while (skiff_jobs_next_event(jobs, &event)) {
            events_seen_during_save++;
        }
    }
}

static void test_a_reader_during_a_save_sees_the_queue_as_it_was(void) {
    create_tracked_jobs();
    add_job();
    drain_events();
    event_count = 0;
    char other_target[TEMP_DIR_PATH_MAX];
    const skiff_job_request request = request_named("Other.iso", other_target, sizeof other_target);
    jobs_seen_during_save = 0;
    events_seen_during_save = 0;
    storage.on_call = read_during_save;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_PRINTF("during the save the UI saw %zu job(s) and %d event(s); after it, %zu",
                jobs_seen_during_save, events_seen_during_save, skiff_jobs_list(jobs, NULL, 0));
    TEST_ASSERT_EQUAL_size_t(1, jobs_seen_during_save);
    TEST_ASSERT_EQUAL_INT(0, events_seen_during_save);
    TEST_ASSERT_EQUAL_size_t(2, skiff_jobs_list(jobs, NULL, 0));
    drain_events();
    TEST_ASSERT_EQUAL_size_t(1, event_count);
    TEST_ASSERT_EQUAL_UINT32(id, events[0].job_id);
    assert_locks_used_well();
}

static void test_a_save_that_fails_leaves_no_trace_for_the_reader(void) {
    create_tracked_jobs();
    add_job();
    drain_events();
    event_count = 0;
    char other_target[TEMP_DIR_PATH_MAX];
    const skiff_job_request request = request_named("Other.iso", other_target, sizeof other_target);
    jobs_seen_during_save = 0;
    storage.on_call = read_during_save;
    storage.sync_error = SKIFF_ERR_STORAGE_IO;
    uint32_t id = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_jobs_add(jobs, &request, &id));
    storage.sync_error = SKIFF_OK;
    TEST_ASSERT_EQUAL_size_t(1, jobs_seen_during_save);
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, NULL, 0));
    drain_events();
    TEST_ASSERT_EQUAL_size_t(0, event_count);
    /* Nor did the failed add use up an id. */
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add(jobs, &request, &id));
    TEST_ASSERT_EQUAL_UINT32(2, id);
    assert_locks_used_well();
}

/* At the removal of a cancelled job's partial files: the locks held, and the job as the UI sees
 * it. */
static int discard_seen;
static int discard_without_commit;
static skiff_job_state discard_state_seen;
static uint32_t discard_job_id;

static void watch_discard(void *ctx, const char *call, const char *path) {
    watch_io(ctx, call, path);
    /* After the cancel: the engine's own removals at the start of a download do not count. */
    if (strcmp(call, "remove") == 0 && strcmp(path, part) == 0 &&
        env_state.checks >= env_state.cancel_at) {
        discard_seen++;
        discard_without_commit += !locks.commit.held;
        discard_state_seen = job_with(discard_job_id).state;
    }
}

static void test_a_cancelled_jobs_files_go_under_the_commit_lock_alone(void) {
    create_tracked_jobs();
    discard_job_id = add_job();
    discard_seen = 0;
    discard_without_commit = 0;
    storage.on_call = watch_discard;
    env_state.cancel_at = 900;
    env_state.cancel_id = discard_job_id;
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(discard_job_id).state);
    TEST_ASSERT_FALSE(exists(part));
    TEST_PRINTF("the .part file was removed %d time(s), %d without the commit lock; the UI saw "
                "the job %s",
                discard_seen, discard_without_commit, skiff_job_state_name(discard_state_seen));
    TEST_ASSERT_GREATER_THAN_INT(0, discard_seen);
    /* Held, so no other job can claim the target until the files are gone; the UI still reads. */
    TEST_ASSERT_EQUAL_INT(0, discard_without_commit);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, discard_state_seen);
    assert_locks_used_well();
}

static void stop_during_save(void *ctx, const char *call, const char *path) {
    watch_io(ctx, call, path);
    if (strcmp(call, "open") == 0 && is_queue_file(path)) {
        skiff_jobs_request_stop(jobs);
    }
}

static void test_a_stop_asked_for_during_the_start_save_starts_nothing(void) {
    create_tracked_jobs();
    const uint32_t id = add_job();
    storage.on_call = stop_during_save;
    int ran = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(jobs, &env, &ran));
    TEST_PRINTF("ran %d, job %s, %d transport(s) opened", ran,
                skiff_job_state_name(job_with(id).state), env_state.opens);
    TEST_ASSERT_EQUAL_INT(0, ran);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_EQUAL_INT(0, env_state.opens);
    assert_locks_used_well();
    /* The file may say active; a restart reads that as queued, and the job runs. */
    storage.on_call = NULL;
    skiff_jobs_destroy(jobs);
    create_jobs();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
}

static uint32_t late_cancel_id;

static void cancel_as_the_job_ends(void) {
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, late_cancel_id));
}

/* A cancel acknowledged after the attempt ended, just before the runner records how: it is not
 * lost, whatever the attempt's own outcome (here a quit, which leaves the job queued). */
static void test_a_cancel_as_the_job_ends_is_not_lost(void) {
    create_tracked_jobs();
    late_cancel_id = add_job();
    /* The run's commits: the start, then the end. */
    locks.commit_hook = cancel_as_the_job_ends;
    locks.commit_hook_at = locks.commit.takes + 2;
    env_state.stop_at = 900;
    run();
    TEST_PRINTF("job %s, .part %s", skiff_job_state_name(job_with(late_cancel_id).state),
                exists(part) ? "kept" : "deleted");
    TEST_ASSERT_NULL(locks.commit_hook);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_CANCELLED, job_with(late_cancel_id).state);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_CANCELLED, job_with(late_cancel_id).error);
    TEST_ASSERT_FALSE(exists(part));
    TEST_ASSERT_FALSE(exists(state_file));
    assert_locks_used_well();
}

/* ---- Queueing many with one save ---- */

/* More requests than the queue holds, so a batch can run into its limit. */
#define BATCH_MAX (SKIFF_JOBS_MAX + 8)
#define BATCH_NAME_MAX 32

static char batch_names[BATCH_MAX][BATCH_NAME_MAX];
static char batch_paths[BATCH_MAX][TEMP_DIR_PATH_MAX];
/* A target made from another request's (static: batch keeps pointing at it). */
static char batch_variant[TEMP_DIR_PATH_MAX + sizeof SKIFF_DOWNLOAD_PART_SUFFIX];
static skiff_job_request batch[BATCH_MAX];
static uint32_t batch_ids[BATCH_MAX];
static char queue_draft[TEMP_DIR_PATH_MAX + sizeof SKIFF_STORAGE_DRAFT_SUFFIX];
static int queue_saves;

/* watch_io(), and every write of the queue file (its draft, which each save writes once). */
static void count_saves(void *ctx, const char *call, const char *path) {
    watch_io(ctx, call, path);
    if (strcmp(call, "open") == 0 && strcmp(path, queue_draft) == 0) {
        queue_saves++;
    }
}

/* A tracked queue whose saves are counted. */
static void create_counted_jobs(void) {
    create_tracked_jobs();
    snprintf(queue_draft, sizeof queue_draft, "%s" SKIFF_STORAGE_DRAFT_SUFFIX, queue_path);
    queue_saves = 0;
    storage.on_call = count_saves;
}

/* Fills batch[0..count) with requests for distinct files of the ROM ("<prefix> NN.iso"), each to
 * its own path in the ISO folder. */
static void make_batch(const char *prefix, size_t count) {
    TEST_ASSERT_TRUE(count <= BATCH_MAX);
    for (size_t i = 0; i < count; i++) {
        snprintf(batch_names[i], sizeof batch_names[i], "%s %02zu.iso", prefix, i);
        batch[i] = request_named(batch_names[i], batch_paths[i], sizeof batch_paths[i]);
        batch_ids[i] = 0;
    }
}

static int queued_lines_in_log(void) {
    skiff_log_flush(logger);
    static char log_text[TEXT_MAX * 4];
    read_text(log_path, log_text, sizeof log_text);
    int lines = 0;
    for (const char *at = strstr(log_text, "queued job "); at != NULL;
         at = strstr(at + 1, "queued job ")) {
        lines++;
    }
    return lines;
}

static void test_a_batch_is_queued_with_one_save(void) {
    create_counted_jobs();
    enum { COUNT = 5 };
    make_batch("Batch", COUNT);
    size_t added = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, &added));
    drain_events();
    TEST_PRINTF("%zu of %d queued with %d save(s), %zu event(s), %d log line(s)", added, COUNT,
                queue_saves, event_count, queued_lines_in_log());
    TEST_ASSERT_EQUAL_size_t(COUNT, added);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, queue_saves, "the queue file must be written once per batch");
    TEST_ASSERT_EQUAL_size_t(COUNT, skiff_jobs_list(jobs, NULL, 0));
    TEST_ASSERT_EQUAL_size_t_MESSAGE(COUNT, event_count, "one state event per queued job");
    TEST_ASSERT_EQUAL_INT(COUNT, queued_lines_in_log());
    for (size_t i = 0; i < COUNT; i++) {
        TEST_ASSERT_EQUAL_UINT32(batch_ids[0] + i, batch_ids[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_JOBS_EVENT_STATE, events[i].kind);
        TEST_ASSERT_EQUAL_UINT32(batch_ids[i], events[i].job_id);
        TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, events[i].state);
        TEST_ASSERT_EQUAL_STRING(batch_names[i], job_with(batch_ids[i]).file_name);
        TEST_ASSERT_EQUAL_STRING(batch_paths[i], job_with(batch_ids[i]).target);
    }
    assert_locks_used_well();
    TEST_PRINTF("and the file holds them all after a restart");
    storage.on_call = NULL;
    skiff_jobs_destroy(jobs);
    create_jobs();
    TEST_ASSERT_EQUAL_size_t(COUNT, skiff_jobs_list(jobs, NULL, 0));
}

static void test_a_batch_the_file_cannot_hold_adds_nothing(void) {
    create_counted_jobs();
    const uint32_t first = add_job();
    drain_events();
    event_count = 0;
    skiff_job before[SKIFF_JOBS_MAX];
    const size_t before_count = skiff_jobs_list(jobs, before, SKIFF_JOBS_MAX);
    enum { COUNT = 3 };
    make_batch("Refused", COUNT);
    storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
    storage.sync_error = SKIFF_ERR_STORAGE_IO;
    size_t added = COUNT;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO,
                          skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, &added));
    storage.sync_error = SKIFF_OK;
    drain_events();
    skiff_job after[SKIFF_JOBS_MAX];
    const size_t after_count = skiff_jobs_list(jobs, after, SKIFF_JOBS_MAX);
    TEST_PRINTF("refused save: %zu added, %zu job(s) before and %zu after, %zu event(s)", added,
                before_count, after_count, event_count);
    TEST_ASSERT_EQUAL_size_t(0, added);
    TEST_ASSERT_EQUAL_size_t(before_count, after_count);
    for (size_t i = 0; i < after_count; i++) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(before[i].id, after[i].id,
                                         "a failed save must leave the table as it was");
        TEST_ASSERT_EQUAL_INT(before[i].state, after[i].state);
        TEST_ASSERT_EQUAL_STRING(before[i].target, after[i].target);
    }
    TEST_ASSERT_EQUAL_size_t(0, event_count);
    assert_locks_used_well();
    TEST_PRINTF("and the ids it would have used are still free");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(COUNT, added);
    TEST_ASSERT_EQUAL_UINT32(first + 1, batch_ids[0]);
}

static void test_a_full_queue_stops_the_batch_after_what_fits(void) {
    create_counted_jobs();
    enum { ALREADY = SKIFF_JOBS_MAX - 4, MORE = 8 };
    make_batch("Earlier", ALREADY);
    size_t added = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, ALREADY, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(ALREADY, added);
    drain_events();
    event_count = 0;
    queue_saves = 0;
    make_batch("Later", MORE);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, MORE, batch_ids, &added));
    drain_events();
    TEST_PRINTF("%zu of %d queued (room for %d), %d save(s), %zu event(s)", added, MORE,
                SKIFF_JOBS_MAX - ALREADY, queue_saves, event_count);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(SKIFF_JOBS_MAX - ALREADY, added,
                                     "the prefix that fits is queued, and only that");
    TEST_ASSERT_EQUAL_size_t(SKIFF_JOBS_MAX, skiff_jobs_list(jobs, NULL, 0));
    TEST_ASSERT_EQUAL_INT(1, queue_saves);
    TEST_ASSERT_EQUAL_size_t(added, event_count);
    for (size_t i = 0; i < added; i++) {
        TEST_ASSERT_EQUAL_STRING(batch_names[i], job_with(batch_ids[i]).file_name);
    }
    TEST_PRINTF("a full queue takes nothing more, and does not save");
    queue_saves = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, &batch[added], MORE - added,
                                                        &batch_ids[added], &added));
    TEST_ASSERT_EQUAL_size_t(0, added);
    TEST_ASSERT_EQUAL_INT(0, queue_saves);
    assert_locks_used_well();
}

static void test_finished_jobs_make_room_for_a_batch(void) {
    create_counted_jobs();
    make_batch("Full", SKIFF_JOBS_MAX);
    size_t added = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_jobs_add_many(jobs, batch, SKIFF_JOBS_MAX, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(SKIFF_JOBS_MAX, added);
    enum { CANCELLED = 3, MORE = 5 };
    uint32_t cancelled[CANCELLED];
    for (size_t i = 0; i < CANCELLED; i++) {
        cancelled[i] = batch_ids[i];
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_cancel(jobs, cancelled[i]));
    }
    make_batch("Room", MORE);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, MORE, batch_ids, &added));
    TEST_PRINTF("%d cancelled job(s) made room for %zu of %d", CANCELLED, added, MORE);
    TEST_ASSERT_EQUAL_size_t(CANCELLED, added);
    skiff_job list[SKIFF_JOBS_MAX];
    TEST_ASSERT_EQUAL_size_t(SKIFF_JOBS_MAX, skiff_jobs_list(jobs, list, SKIFF_JOBS_MAX));
    for (size_t i = 0; i < SKIFF_JOBS_MAX; i++) {
        for (size_t j = 0; j < CANCELLED; j++) {
            TEST_ASSERT_NOT_EQUAL_UINT32_MESSAGE(cancelled[j], list[i].id,
                                                 "the finished jobs went, oldest first");
        }
    }
    assert_locks_used_well();
}

static void test_a_batch_returns_the_jobs_already_queued(void) {
    create_counted_jobs();
    const uint32_t first = add_job();
    drain_events();
    event_count = 0;
    queue_saves = 0;
    make_batch("New", 1);
    batch[1] = request_for(FILE_NAME, target);
    batch[2] = batch[0];
    size_t added = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, 3, batch_ids, &added));
    drain_events();
    TEST_PRINTF("ids %u %u %u (queued earlier: %u), %d save(s), %zu event(s)",
                (unsigned)batch_ids[0], (unsigned)batch_ids[1], (unsigned)batch_ids[2],
                (unsigned)first, queue_saves, event_count);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(3, added, "a request with a job already counts as added");
    TEST_ASSERT_EQUAL_UINT32(first, batch_ids[1]);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(batch_ids[0], batch_ids[2],
                                     "the same file twice in one batch is one job");
    TEST_ASSERT_EQUAL_size_t(2, skiff_jobs_list(jobs, NULL, 0));
    TEST_ASSERT_EQUAL_INT(1, queue_saves);
    TEST_ASSERT_EQUAL_size_t(1, event_count);
    TEST_ASSERT_EQUAL_UINT32(batch_ids[0], events[0].job_id);
    TEST_PRINTF("a batch of jobs all queued already saves nothing");
    queue_saves = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, 3, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(3, added);
    TEST_ASSERT_EQUAL_INT(0, queue_saves);
    assert_locks_used_well();
}

static void test_a_batch_queues_a_finished_job_again(void) {
    const uint32_t id = add_job();
    run();
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, job_with(id).state);
    event_count = 0;
    make_batch("Next", 1);
    batch[1] = request_for(FILE_NAME, target);
    size_t added = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, 2, batch_ids, &added));
    drain_events();
    TEST_PRINTF("job %u is %s again; %zu event(s)", (unsigned)batch_ids[1],
                skiff_job_state_name(job_with(id).state), event_count);
    TEST_ASSERT_EQUAL_size_t(2, added);
    TEST_ASSERT_EQUAL_UINT32(id, batch_ids[1]);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, job_with(id).state);
    TEST_ASSERT_EQUAL_size_t(2, event_count);
    TEST_ASSERT_EQUAL_UINT32(id, events[1].job_id);
    TEST_ASSERT_EQUAL_INT(SKIFF_JOB_QUEUED, events[1].state);
}

static void test_two_requests_of_a_batch_never_share_a_target(void) {
    create_counted_jobs();
    make_batch("Clash", 2);
    snprintf(batch_variant, sizeof batch_variant, "%s", batch_paths[0]);
    char *name = strrchr(batch_variant, '/') + 1;
    name[0] = (char)(name[0] == 'C' ? 'c' : 'C');
    batch[1].target = batch_variant;
    size_t added = 1;
    TEST_PRINTF("two files of a batch on one path, in another case: %s and %s", batch[0].target,
                batch[1].target);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, 2, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(0, added);
    TEST_PRINTF("nor one whose target is another's .part file");
    snprintf(batch_variant, sizeof batch_variant, "%s" SKIFF_DOWNLOAD_PART_SUFFIX, batch_paths[0]);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, 2, batch_ids, &added));
    TEST_PRINTF("nor one on the path of a job already queued");
    const uint32_t first = add_job();
    queue_saves = 0;
    make_batch("Clash", 2);
    batch[1] = request_for("Another file.iso", target);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, 2, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(0, added);
    TEST_ASSERT_EQUAL_size_t(1, skiff_jobs_list(jobs, NULL, 0));
    TEST_ASSERT_EQUAL_STRING(FILE_NAME, job_with(first).file_name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, queue_saves, "a refused batch must not touch the file");
    TEST_PRINTF("a path that only starts with another's shares no file with it");
    make_batch("Prefix", 2);
    snprintf(batch_variant, sizeof batch_variant, "%s.bak", batch_paths[0]);
    batch[1].target = batch_variant;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, 2, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(2, added);
    assert_locks_used_well();
}

static void test_an_unusable_request_anywhere_adds_nothing(void) {
    create_counted_jobs();
    enum { COUNT = 3 };
    size_t added = COUNT;
    make_batch("Usable", COUNT);
    batch[COUNT - 1].size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(0, added);
    make_batch("Usable", COUNT);
    batch[1].file_name = "Bad\x01name.iso";
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, &added));
    make_batch("Usable", COUNT);
    batch[0].target = NULL;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, &added));
    TEST_PRINTF("after three refused batches: %zu job(s), %d save(s)",
                skiff_jobs_list(jobs, NULL, 0), queue_saves);
    TEST_ASSERT_EQUAL_size_t(0, skiff_jobs_list(jobs, NULL, 0));
    TEST_ASSERT_EQUAL_INT(0, queue_saves);
    TEST_PRINTF("NULL arguments are refused; an empty batch queues and saves nothing");
    make_batch("Usable", COUNT);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(NULL, batch, COUNT, batch_ids, &added));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, NULL, COUNT, batch_ids, &added));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, COUNT, NULL, &added));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_jobs_add_many(jobs, batch, COUNT, batch_ids, NULL));
    added = COUNT;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, batch, 0, batch_ids, &added));
    TEST_ASSERT_EQUAL_size_t(0, added);
    added = COUNT;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_add_many(jobs, NULL, 0, NULL, &added));
    TEST_ASSERT_EQUAL_size_t(0, added);
    TEST_ASSERT_EQUAL_INT(0, queue_saves);
    drain_events();
    TEST_ASSERT_EQUAL_size_t(0, event_count);
    assert_locks_used_well();
}

static void test_bad_arguments_are_refused(void) {
    skiff_jobs *other = NULL;
    skiff_jobs_config config = {
        .storage = &storage.base, .path = queue_path, .lock = tracked_lock_take};
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_create(&config, &other));
    TEST_ASSERT_NULL(other);
    /* Lock hooks need a commit lock, and one apart from the state lock. */
    config.unlock = tracked_lock_give;
    config.lock_ctx = &locks.state;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_create(&config, &other));
    config.save_lock_ctx = &locks.state;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_create(&config, &other));
    TEST_ASSERT_NULL(other);
    config.lock = NULL;
    config.unlock = NULL;
    config.path = "";
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_create(&config, &other));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_create(NULL, &other));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_create(&config, NULL));
    int ran = 1;
    skiff_jobs_env incomplete = env;
    incomplete.rejoin = NULL;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_run_one(jobs, &incomplete, &ran));
    TEST_ASSERT_EQUAL_INT(0, ran);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_run_one(jobs, &env, NULL));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_cancel(NULL, 1));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_retry(NULL, 1));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_jobs_clear_finished(NULL));
    TEST_ASSERT_EQUAL_size_t(0, skiff_jobs_list(NULL, NULL, 0));
    skiff_jobs_event event;
    TEST_ASSERT_EQUAL_INT(0, skiff_jobs_next_event(NULL, &event));
    skiff_jobs_request_stop(NULL);
    skiff_jobs_destroy(NULL);
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    TEST_ASSERT_EQUAL_STRING("unknown", skiff_job_state_name((skiff_job_state)99));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_zipped_game_is_unpacked_into_its_target);
    RUN_TEST(test_a_zip_repacked_since_romm_s_scan_still_installs_its_game);
    RUN_TEST(test_a_zip_holding_another_game_fails_and_leaves_nothing);
    RUN_TEST(test_a_cancel_while_unpacking_installs_nothing);
    RUN_TEST(test_a_quit_while_unpacking_keeps_the_archive_for_the_next_launch);
    RUN_TEST(test_an_unpack_list_survives_a_restart_and_bad_ones_are_refused);
    RUN_TEST(test_jobs_are_saved_and_survive_a_restart);
    RUN_TEST(test_the_same_file_is_not_queued_twice);
    RUN_TEST(test_a_full_queue_makes_room_from_finished_jobs_only);
    RUN_TEST(test_unusable_requests_are_refused);
    RUN_TEST(test_a_job_the_file_cannot_hold_is_not_added);
    RUN_TEST(test_a_damaged_queue_file_starts_an_empty_queue);
    RUN_TEST(test_an_unusable_job_is_dropped_and_the_rest_kept);
    RUN_TEST(test_the_queue_file_round_trips);
    RUN_TEST(test_a_queue_file_without_the_replace_flag_never_replaces);
    RUN_TEST(test_retry_and_clear_finished);
    RUN_TEST(test_events_coalesce_progress_and_drop_the_oldest);
    RUN_TEST(test_player_changes_the_file_cannot_hold_are_undone);
    RUN_TEST(test_a_cancel_whose_files_cannot_be_deleted_is_refused);
    RUN_TEST(test_a_target_too_long_for_its_partial_files_is_refused);
    RUN_TEST(test_a_refused_cancel_keeps_the_progress);
    RUN_TEST(test_two_jobs_never_write_to_one_target);
    RUN_TEST(test_a_job_downloads_into_a_folder_it_creates);
    RUN_TEST(test_a_finished_download_is_handed_over_before_it_shows_as_done);
    RUN_TEST(test_the_log_is_written_right_after_each_block);
    RUN_TEST(test_progress_reports_bytes_and_speed);
    RUN_TEST(test_an_error_a_retry_cannot_fix_fails_the_job);
    RUN_TEST(test_a_file_found_at_the_target_fails_the_job_and_keeps_it);
    RUN_TEST(test_skiffs_own_copy_is_replaced_when_the_job_says_so);
    RUN_TEST(test_a_connection_lost_with_progress_is_retried_at_once);
    RUN_TEST(test_attempts_that_get_nothing_back_off_then_fail);
    RUN_TEST(test_bytes_received_reset_the_count_of_idle_attempts);
    RUN_TEST(test_with_the_switch_off_the_runner_waits_without_failing);
    RUN_TEST(test_after_a_suspend_the_profile_is_rejoined);
    RUN_TEST(test_a_memory_stick_error_across_a_suspend_costs_only_the_attempt);
    RUN_TEST(test_batch_waits_for_the_stick_after_resume);
    RUN_TEST(test_a_queue_save_cut_by_the_suspend_does_not_fail_the_download);
    RUN_TEST(test_missing_media_does_not_consume_the_next_job);
    RUN_TEST(test_cancelling_a_job_during_the_resume_wait);
    RUN_TEST(test_a_cancel_the_stick_cannot_save_never_strands_the_partial_files);
    RUN_TEST(test_a_memory_stick_error_without_a_suspend_fails_the_job);
    RUN_TEST(test_when_rejoining_fails_the_modules_are_reloaded);
    RUN_TEST(test_a_network_that_never_comes_back_fails_the_job);
    RUN_TEST(test_a_cancel_mid_transfer_stops_and_deletes_the_progress);
    RUN_TEST(test_a_cancel_during_a_wait_ends_the_wait);
    RUN_TEST(test_a_converted_job_waits_for_romm_then_downloads);
    RUN_TEST(test_retry_after_is_kept_within_bounds);
    RUN_TEST(test_a_cancel_while_romm_converts_ends_the_wait);
    RUN_TEST(test_a_suspend_while_romm_converts_rejoins_before_asking_again);
    RUN_TEST(test_romm_converting_too_long_fails_the_job);
    RUN_TEST(test_romm_unable_to_convert_fails_at_once);
    RUN_TEST(test_a_damaged_conversion_fails_and_leaves_nothing);
    RUN_TEST(test_a_converted_job_survives_a_restart);
    RUN_TEST(test_queue_files_and_requests_with_formats);
    RUN_TEST(test_an_active_cancel_whose_files_stay_fails_the_job);
    RUN_TEST(test_an_active_cancel_the_file_refuses_keeps_the_progress);
    RUN_TEST(test_a_retry_cannot_take_another_jobs_target);
    RUN_TEST(test_a_queued_job_cancels_at_once);
    RUN_TEST(test_a_cancel_removes_the_game_folder_the_download_made);
    RUN_TEST(test_a_queue_file_says_whether_the_folder_is_the_jobs_own);
    RUN_TEST(test_a_file_of_several_is_asked_for_by_its_id);
    RUN_TEST(test_a_queue_file_keeps_the_id_of_a_file_of_several);
    RUN_TEST(test_a_quit_leaves_the_job_queued_and_it_resumes);
    RUN_TEST(test_launch_pause_preserves_progress_and_is_reversible);
    RUN_TEST(test_a_failed_checkpoint_blocks_the_handoff);
    RUN_TEST(test_a_checkpoint_lost_with_the_stick_blocks_the_handoff);
    RUN_TEST(test_a_checkpoint_cut_by_a_suspend_blocks_the_handoff);
    RUN_TEST(test_a_stop_asked_for_between_jobs_starts_no_job);
    RUN_TEST(test_a_transport_that_cannot_open_fails_the_job);
    RUN_TEST(test_a_folder_that_cannot_be_made_fails_the_job);
    RUN_TEST(test_saves_hold_the_commit_lock_and_never_the_state_lock);
    RUN_TEST(test_a_reader_during_a_save_sees_the_queue_as_it_was);
    RUN_TEST(test_a_save_that_fails_leaves_no_trace_for_the_reader);
    RUN_TEST(test_a_cancelled_jobs_files_go_under_the_commit_lock_alone);
    RUN_TEST(test_a_stop_asked_for_during_the_start_save_starts_nothing);
    RUN_TEST(test_a_cancel_as_the_job_ends_is_not_lost);
    RUN_TEST(test_a_batch_is_queued_with_one_save);
    RUN_TEST(test_a_batch_the_file_cannot_hold_adds_nothing);
    RUN_TEST(test_a_full_queue_stops_the_batch_after_what_fits);
    RUN_TEST(test_finished_jobs_make_room_for_a_batch);
    RUN_TEST(test_a_batch_returns_the_jobs_already_queued);
    RUN_TEST(test_a_batch_queues_a_finished_job_again);
    RUN_TEST(test_two_requests_of_a_batch_never_share_a_target);
    RUN_TEST(test_an_unusable_request_anywhere_adds_nothing);
    RUN_TEST(test_bad_arguments_are_refused);
    return UNITY_END();
}
