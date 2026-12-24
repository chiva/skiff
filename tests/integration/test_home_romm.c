/*
 * Drive the default controller against the disposable RomM using only public app and worker
 * interfaces. Calls and downloads run serially here. PPSSPP exercises the PSP thread scheduler.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "skiff/app.h"
#include "skiff/curl_transport.h"

#include "storage_posix.h"
#include "temp_dir.h"
#include "unity.h"

enum { SYSTEMS = 7, FRAME_MS = 16, SETTLE_FRAMES = 40, SHELF_GAMES = 34 };
static const char *const labels[SYSTEMS] = {"PSP", "PS1", "NES", "SNES", "GB", "GBC", "GBA"};
static char dir[TEMP_DIR_PATH_MAX];
static skiff_app_config config;
static skiff_app *app;
static skiff_app_worker_spec worker;
static int64_t elapsed;

static int64_t now(void *ctx) {
    (void)ctx;
    return elapsed;
}
static void advance(void *ctx, uint32_t ms) {
    (void)ctx;
    elapsed += ms;
}
static int utc(void *ctx, int64_t *ms) {
    *ms = 1790000000000LL + now(ctx);
    return 1;
}
static int yes(void *ctx) {
    (void)ctx;
    return 1;
}
static void idle(void *ctx) { (void)ctx; }
static uint32_t suspends(void *ctx) {
    (void)ctx;
    return 0;
}
static skiff_err ok(void *ctx) {
    (void)ctx;
    return SKIFF_OK;
}
static skiff_err join(void *ctx, int profile) {
    (void)profile;
    return ok(ctx);
}
static skiff_err online(void *ctx, int *out) {
    *out = 1;
    return ok(ctx);
}
static skiff_err profile_name(void *ctx, int profile, char *out, size_t size) {
    snprintf(out, size, "Test %d", profile);
    return ok(ctx);
}
static float measure(void *ctx, const char *text) {
    (void)ctx;
    return 6.0f * (float)strlen(text);
}
static skiff_err no_pairing(void *ctx, unsigned char *out, size_t size) {
    (void)ctx;
    memset(out, 0, size);
    return SKIFF_ERR_NET_ENTROPY;
}
static skiff_err call(void *ctx, skiff_app_call_fn fn, void *arg) {
    fn(arg);
    return ok(ctx);
}
static skiff_err start(void *ctx, const skiff_app_worker_spec *spec) {
    worker = *spec;
    return ok(ctx);
}
static skiff_err open_transport(void *ctx, const skiff_app_transport_settings *settings,
                                skiff_transport **out) {
    (void)ctx;
    const skiff_curl_config options = {.ca_file = settings->ca_file,
                                       .connect_timeout_s = 5,
                                       .stall_timeout_s = 10,
                                       .total_timeout_s = 30};
    return skiff_curl_transport_create(&options, out);
}
static skiff_err worker_open(void *ctx, skiff_transport **out) {
    return open_transport(ctx, worker.transport, out);
}
static const skiff_app_env platform = {.now_ms = now,
                                       .measure = measure,
                                       .switch_on = yes,
                                       .net_start = join,
                                       .net_poll = online,
                                       .net_online = yes,
                                       .net_failed = idle,
                                       .net_profile = online,
                                       .net_profile_name = profile_name,
                                       .tls_start = ok,
                                       .open_transport = open_transport,
                                       .random = no_pairing,
                                       .start_worker = start,
                                       .stop_worker = ok,
                                       .call_start = call,
                                       .call_done = yes,
                                       .call_cancel = idle,
                                       .suspends = suspends};

static const skiff_app_view *view(void) { return skiff_app_view_now(app); }

/* Advance through the artwork idle delay as well as the requests' completion frames. */
static void press(unsigned action) {
    for (int i = 0; i < SETTLE_FRAMES; i++) {
        skiff_app_update(app, i == 0 ? action : 0);
        elapsed += FRAME_MS;
        if (view()->screen == SKIFF_APP_SCREEN_MESSAGE) {
            TEST_FAIL_MESSAGE(view()->lines[0]);
        }
    }
}

static const skiff_app_row *focused(void) {
    const size_t row = view()->list.selected - view()->list.first;
    TEST_ASSERT_TRUE(row < view()->row_count);
    return &view()->rows[row];
}

static void boot(void) {
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_app_create(&config, &platform, &app));
    press(0);
    TEST_ASSERT_EQUAL_INT(SKIFF_LAYOUT_HOME, view()->layout);
    TEST_ASSERT_NOT_NULL(worker.jobs);
}

void setUp(void) {
    char folder[TEMP_DIR_PATH_MAX], path[TEMP_DIR_PATH_MAX];
    const char *certs = getenv("SKIFF_IT_CERTS");
    const char *token = getenv("SKIFF_IT_COLLECTIONS_TOKEN");
    TEST_ASSERT_NOT_NULL(certs);
    TEST_ASSERT_NOT_NULL(token);
    elapsed = 0;
    TEST_ASSERT_EQUAL_INT(0, temp_dir_create(dir, sizeof dir));
    TEST_ASSERT_TRUE(temp_dir_path(dir, "PSP/GAME/Skiff", folder, sizeof folder));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_roots_init(dir, folder, &config.roots));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_posix_storage_create(&config.storage));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(config.storage, folder));
    config.clock = utc;
    TEST_ASSERT_TRUE(temp_dir_path(folder, SKIFF_CONFIG_FILE_NAME, path, sizeof path));
    FILE *file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL(file);
    fprintf(file,
            "[server]\nurl = https://proxy:8443\n[auth]\ntoken = %s\n"
            "scopes = platforms.read,roms.read,collections.read\n[network]\nprofile = 1\n",
            token);
    const int config_closed = fclose(file);
    TEST_ASSERT_EQUAL_INT(0, config_closed);
    TEST_ASSERT_TRUE(temp_dir_path(folder, SKIFF_APP_DEFAULT_CA_FILE, path, sizeof path));
    char ca[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(certs, "ca.crt", ca, sizeof ca));
    FILE *source = fopen(ca, "rb");
    TEST_ASSERT_NOT_NULL(source);
    unsigned char pem[8192];
    const size_t length = fread(pem, 1, sizeof pem, source);
    TEST_ASSERT_TRUE(feof(source) && length > 0);
    const int ca_closed = fclose(source);
    TEST_ASSERT_EQUAL_INT(0, ca_closed);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_replace_whole(config.storage, path, pem, length));
    boot();
}

static void shutdown_app(void) {
    skiff_app_destroy(app);
    app = NULL;
    worker = (skiff_app_worker_spec){0};
}

void tearDown(void) {
    shutdown_app();
    skiff_storage_destroy(config.storage);
    config.storage = NULL;
    temp_dir_remove(dir);
}

static void option(size_t index) {
    press(SKIFF_UI_ACTION_MENU);
    TEST_ASSERT_TRUE(index < view()->menu_count);
    for (size_t i = 0; i < index; i++) {
        press(SKIFF_UI_ACTION_DOWN);
    }
    press(SKIFF_UI_ACTION_CONFIRM);
}

static void test_systems_and_paging(void) {
    const size_t counts[SYSTEMS] = {5, 1, 27, 1, 1, 1, 1};
    TEST_ASSERT_EQUAL_STRING("Systems", view()->shelf);
    TEST_ASSERT_EQUAL_size_t(SYSTEMS, view()->list.count);
    for (size_t i = 0; i < SYSTEMS; i++) {
        TEST_ASSERT_EQUAL_STRING(labels[i], focused()->badge);
        press(SKIFF_UI_ACTION_CONFIRM);
        TEST_ASSERT_EQUAL_INT(SKIFF_LAYOUT_CARDS, view()->layout);
        TEST_ASSERT_EQUAL_size_t(counts[i], view()->list.count);
        TEST_ASSERT_EQUAL_STRING(labels[i], focused()->badge);
        if (counts[i] > SKIFF_ROMM_PAGE_SIZE) {
            press(SKIFF_UI_ACTION_LEFT);
            TEST_ASSERT_EQUAL_STRING("Voyage NES 27", view()->selection);
            option(0);
            TEST_ASSERT_EQUAL_INT(SKIFF_LAYOUT_LIST, view()->layout);
            option(0);
            TEST_ASSERT_EQUAL_INT(SKIFF_LAYOUT_DETAILED, view()->layout);
            TEST_ASSERT_EQUAL_STRING("Voyage NES 27", view()->selection);
            option(0);
            press(SKIFF_UI_ACTION_BACK);
            press(SKIFF_UI_ACTION_CONFIRM);
            TEST_ASSERT_EQUAL_STRING("Voyage NES 27", view()->selection);
        }
        press(SKIFF_UI_ACTION_BACK);
        TEST_ASSERT_EQUAL_size_t(i, view()->list.selected);
        press(SKIFF_UI_ACTION_RIGHT);
    }
}

static void test_collections_and_filter(void) {
    press(SKIFF_UI_ACTION_DOWN);
    press(SKIFF_UI_ACTION_DOWN);
    TEST_ASSERT_EQUAL_STRING("Collections", view()->shelf);
    TEST_ASSERT_EQUAL_size_t(4, view()->list.count);
    for (size_t i = 0; i < 4; i++) {
        if (strcmp(view()->selection, "Skiff Shelf") == 0) {
            TEST_ASSERT_EQUAL_STRING("35", focused()->detail);
            press(SKIFF_UI_ACTION_CONFIRM);
            TEST_ASSERT_EQUAL_size_t(SHELF_GAMES, view()->list.count);
            press(SKIFF_UI_ACTION_LEFT);
            TEST_ASSERT_EQUAL_size_t(SHELF_GAMES - 1, view()->list.selected);
            TEST_ASSERT_EQUAL_STRING("SNES", focused()->badge);
            option(2);
            TEST_ASSERT_EQUAL_size_t(2, view()->list.count);
            TEST_ASSERT_EQUAL_STRING("PSP", focused()->badge);
            press(SKIFF_UI_ACTION_BACK);
            TEST_ASSERT_EQUAL_STRING("Skiff Shelf", view()->selection);
            return;
        }
        press(SKIFF_UI_ACTION_RIGHT);
    }
    TEST_FAIL_MESSAGE("mixed collection missing");
}

static void test_mixed_downloads_and_restart(void) {
    press(SKIFF_UI_ACTION_DOWN);
    TEST_ASSERT_EQUAL_STRING("Favourites", view()->shelf);
    TEST_ASSERT_EQUAL_size_t(SYSTEMS, view()->list.count);
    TEST_ASSERT_EQUAL_STRING("PSP", focused()->badge);
    const skiff_cover *cover = focused()->art;
    TEST_ASSERT_NOT_NULL(cover);
    press(SKIFF_UI_ACTION_CONFIRM);
    TEST_ASSERT_EQUAL_INT(SKIFF_APP_SCREEN_DETAILS, view()->screen);
    TEST_ASSERT_EQUAL_PTR(cover, view()->cover);
    press(SKIFF_UI_ACTION_BACK);
    press(SKIFF_UI_ACTION_MENU);
    press(SKIFF_UI_ACTION_START);
    TEST_ASSERT_EQUAL_INT(SKIFF_APP_SCREEN_CONFIRM, view()->screen);
    press(SKIFF_UI_ACTION_CONFIRM);
    press(SKIFF_UI_ACTION_EXTRA);
    TEST_ASSERT_EQUAL_INT(SKIFF_APP_SCREEN_QUEUE, view()->screen);
    const skiff_jobs_env env = {worker_open, yes, yes,     ok,   ok,          suspends,
                                idle,        now, advance, NULL, worker.romm, NULL};
    skiff_job jobs[SKIFF_JOBS_MAX];
    TEST_ASSERT_EQUAL_size_t(SYSTEMS, skiff_jobs_list(worker.jobs, jobs, SKIFF_JOBS_MAX));
    for (size_t i = 0; i < SYSTEMS; i++) {
        int ran = 0;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_jobs_run_one(worker.jobs, &env, &ran));
        TEST_ASSERT_EQUAL_INT(1, ran);
        press(0);
    }
    TEST_ASSERT_EQUAL_size_t(SYSTEMS, skiff_jobs_list(worker.jobs, jobs, SKIFF_JOBS_MAX));
    for (size_t i = 0; i < SYSTEMS; i++) {
        TEST_ASSERT_EQUAL_INT(SKIFF_JOB_DONE, jobs[i].state);
    }
    const char *payload_size = getenv("SKIFF_IT_SIZE");
    TEST_ASSERT_NOT_NULL(payload_size);
    const int64_t psp_bytes = strtoll(payload_size, NULL, 10);
    const char *const paths[SYSTEMS] = {
        "ISO/Skiff Test Payload.iso", "PSP/GAME/Voyage PSX 01/EBOOT.PBP",
        "ROMS/nes/Voyage NES 01.nes", "ROMS/snes/Voyage SNES 01.sfc",
        "ROMS/gb/Voyage GB 01.gb",    "ROMS/gbc/Voyage GBC 01.gbc",
        "ROMS/gba/Voyage GBA 01.gba"};
    for (size_t i = 0; i < SYSTEMS; i++) {
        char path[TEMP_DIR_PATH_MAX];
        struct stat info;
        TEST_ASSERT_TRUE(temp_dir_path(dir, paths[i], path, sizeof path));
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, stat(path, &info), paths[i]);
        TEST_ASSERT_EQUAL_INT64(i ? 2048 : psp_bytes, info.st_size);
    }
    press(SKIFF_UI_ACTION_BACK);
    press(SKIFF_UI_ACTION_SELECT);
    press(SKIFF_UI_ACTION_CONFIRM);
    TEST_ASSERT_EQUAL_STRING("Recently installed", view()->shelf);
    TEST_ASSERT_EQUAL_size_t(SYSTEMS, view()->list.count);
    shutdown_app();
    boot();
    TEST_ASSERT_EQUAL_STRING("Recently installed", view()->shelf);
    TEST_ASSERT_EQUAL_size_t(SYSTEMS, view()->list.count);
    TEST_ASSERT_TRUE(focused()->installed);
    shutdown_app();

    /* Simulate deleting the GBA file in the emulator between sessions. */
    char deleted[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, paths[SYSTEMS - 1], deleted, sizeof deleted));
    TEST_ASSERT_EQUAL_INT(0, remove(deleted));
    boot();
    TEST_ASSERT_EQUAL_size_t(SYSTEMS - 1, view()->list.count);
    for (size_t i = 0; i < SYSTEMS - 1; i++) {
        TEST_ASSERT_TRUE(focused()->installed);
        TEST_ASSERT_NOT_EQUAL(0, strcmp(focused()->badge, "GBA"));
        press(SKIFF_UI_ACTION_RIGHT);
    }
}

int main(void) {
    if (skiff_net_global_init() != SKIFF_OK) {
        return EXIT_FAILURE;
    }
    UNITY_BEGIN();
    RUN_TEST(test_systems_and_paging);
    RUN_TEST(test_collections_and_filter);
    RUN_TEST(test_mixed_downloads_and_restart);
    const int result = UNITY_END();
    skiff_net_global_cleanup();
    return result;
}
