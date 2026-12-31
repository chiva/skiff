/*
 * Offline PSP exercise. Only this test executable links the fixture transport.
 * All roots (including saves, game destinations and the queue) live inside this
 * test's directory. Nothing sent to the transport can become a network request.
 */
#include <malloc.h>
#include <pspctrl.h>
#include <pspkernel.h>
#include <psppower.h>
#include <pspsysmem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "app_internal.h"
#include "app_psp.h"
#include "lifecycle.h"
#include "report.h"

#define ROOT "ms0:/PSP/GAME/SkiffOffline"
#define PROGRAM ROOT "/EBOOT.PBP"
#define SERVER "https://offline.invalid"
#define ART SKIFF_ROMM_COVER_PREFIX "offline/"
enum { SYSTEM_COUNT = 7, LIBRARY = 10000, PAYLOAD = 256 * 1024, CHUNK = 4096 };
static skiff_psp_app psp;
static skiff_psp_report report;
static char json[16384]; /* The one browsing thread owns both buffers. */
static unsigned char png[16384];
static const unsigned char block[CHUNK] = "Skiff offline test data. Not a game.";
static unsigned checksum;
static const char *const titles[] = {"Daybreak",
                                     "Echo Harbour",
                                     "Paper Mountains",
                                     "Solar Regatta",
                                     "Blue Meridian",
                                     "Tidal Drift",
                                     "The Last Lighthouse on the Far Side of the Moon",
                                     "Cobalt Sound",
                                     "Sunset Runners",
                                     "Starboard",
                                     "Neon Skies",
                                     "Islands of Mist"};
static const char *const extensions[] = {"iso", "pbp", "nes", "sfc", "gb", "gbc", "gba"};

static skiff_err send_body(const skiff_http_request *r, skiff_http_response *s, const void *bytes,
                           size_t size) {
    s->status = 200;
    s->has_content_length = 1;
    s->content_length = size;
    s->body_bytes = size;
    return r->on_body ? r->on_body(r->body_ctx, bytes, size) : SKIFF_OK;
}

static skiff_err send_json(const skiff_http_request *r, skiff_http_response *s, const char *data) {
    return send_body(r, s, data, strlen(data));
}

static skiff_err artwork(unsigned id, const skiff_http_request *r, skiff_http_response *s) {
    /* Realistic source dimensions, a short delay, and occasional broken art. */
    sceKernelDelayThread(120000);
    if (skiff_psp_caller_cancelled(&psp.caller)) {
        return SKIFF_ERR_CANCELLED;
    }
    if (id % 37 == 0) {
        return send_body(r, s, "broken", 6);
    }
    char path[96];
    snprintf(path, sizeof path, ROOT "/art/%u.png", (id - 1) % 12);
    FILE *file = fopen(path, "rb");
    if (!file) {
        return SKIFF_ERR_STORAGE_NOT_FOUND;
    }
    const size_t size = fread(png, 1, sizeof png, file);
    const int ok = feof(file) && !ferror(file);
    fclose(file);
    return ok ? send_body(r, s, png, size) : SKIFF_ERR_STORAGE_IO;
}

/* Stream a small, resumable, CRC-checked fixture on the download worker. */
static skiff_err payload(const skiff_http_request *r, skiff_http_response *s) {
    uint64_t at = r->has_range ? r->range_start : 0;
    if (at >= PAYLOAD || !r->on_body) {
        return SKIFF_ERR_INVALID_ARG;
    }
    s->status = at ? 206 : 200;
    s->has_content_length = 1;
    s->content_length = PAYLOAD - at;
    s->has_content_range = at != 0;
    s->range_start = at;
    s->range_end = PAYLOAD - 1;
    s->range_total = PAYLOAD;
    strcpy(s->etag, "\"offline-1\"");
    while (at < PAYLOAD) {
        sceKernelDelayThread(50000);
        const skiff_err stop = r->should_stop ? r->should_stop(r->stop_ctx) : SKIFF_OK;
        if (stop != SKIFF_OK) {
            return stop;
        }
        size_t offset = (size_t)(at % CHUNK);
        size_t count = CHUNK - offset;
        skiff_err err = r->on_body(r->body_ctx, block + offset, count);
        if (err != SKIFF_OK) {
            return err;
        }
        at += count;
        s->body_bytes += count;
    }
    return SKIFF_OK;
}

static int game(char *out, size_t capacity, unsigned id, int detail) {
    const unsigned system = (id - 1) % SYSTEM_COUNT;
    const unsigned print = (id - 1) % 12;
    char file[48], cover[128] = "";
    snprintf(file, sizeof file, "Offline %05u.%s", id, extensions[system]);
    if (id % 19) {
        snprintf(cover, sizeof cover, ART "%u.png?v=1", id);
    }
    return snprintf(
        out, capacity,
        "{\"id\":%u,\"platform_id\":%u,\"name\":\"%s %03u\",\"fs_name\":\"%s\","
        "\"fs_size_bytes\":%u,\"crc_hash\":\"%08x\",\"path_cover_small\":\"%s\","
        "\"files\":[{\"rom_id\":%u,\"file_name\":\"%s\",\"file_size_bytes\":%u,"
        "\"crc_hash\":\"%08x\"}]%s}",
        id, system + 1, titles[print], (id - 1) / SYSTEM_COUNT + 1, file, PAYLOAD, checksum, cover,
        id, file, PAYLOAD, checksum,
        detail
            ? ",\"summary\":\"Skiff Offline  /  Synthetic library.\\n\\n"
              "Sail past the breakwater and follow the lights along the coast. At dusk, the "
              "islands "
              "move and the old charts become unreliable. Take the long route through the bay to "
              "find the last beacon before nightfall.\\n\\nDownload writes only 256 KiB of test "
              "data "
              "inside SkiffOffline. This is not a playable game.\""
            : "");
}

static unsigned query(const char *url, const char *field) {
    const char *p = strstr(url, field);
    return p ? (unsigned)strtoul(p + strlen(field), NULL, 10) : 0;
}

static skiff_err list_games(const skiff_http_request *r, skiff_http_response *s) {
    unsigned systems[SYSTEM_COUNT];
    unsigned count = 0;
    const char *p = r->url;
    while ((p = strstr(p, "platform_ids=")) != NULL) {
        p += strlen("platform_ids=");
        unsigned id = (unsigned)strtoul(p, NULL, 10);
        if (id < 1 || id > SYSTEM_COUNT || count == SYSTEM_COUNT) {
            return SKIFF_ERR_INVALID_ARG;
        }
        systems[count++] = id;
    }
    if (!count) {
        return SKIFF_ERR_INVALID_ARG;
    }
    unsigned per_system = LIBRARY;
    unsigned base = 0;
    if (strstr(r->url, "favorite=true")) {
        per_system = 2;
    } else if (strstr(r->url, "smart_collection_id=")) {
        base = 200;
        per_system = 6;
    } else if (strstr(r->url, "collection_id=")) {
        unsigned collection = query(r->url, "collection_id=");
        base = collection * 32;
        per_system = collection == 1 ? 5 : collection == 2 ? 1 : 0;
    }
    const unsigned total = count * per_system;
    const unsigned start = query(r->url, "offset=");
    const unsigned limit = query(r->url, "limit=");
    size_t used = (size_t)snprintf(json, sizeof json, "{\"total\":%u,\"offset\":%u,\"items\":[",
                                   total, start);
    for (unsigned i = start; i < total && i - start < limit; i++) {
        if (i != start) {
            json[used++] = ',';
        }
        unsigned id = (base + i / count) * SYSTEM_COUNT + systems[i % count];
        int n = game(json + used, sizeof json - used, id, 0);
        if (n < 0 || (size_t)n + 4 >= sizeof json - used) {
            return SKIFF_ERR_BUFFER_TOO_SMALL;
        }
        used += (size_t)n;
    }
    memcpy(json + used, "]}", 3);
    return send_json(r, s, json);
}

static skiff_err fixture(skiff_transport *self, const skiff_http_request *r,
                         skiff_http_response *s) {
    (void)self;
    if (r->method != SKIFF_HTTP_GET || strncmp(r->url, SERVER "/", sizeof SERVER) != 0) {
        return SKIFF_ERR_INVALID_ARG;
    }
    const char *path = r->url + strlen(SERVER);
    if (!strncmp(path, ART, strlen(ART))) {
        return artwork(query(path, ART), r, s);
    }
    if (strstr(path, "/content/")) {
        return payload(r, s);
    }
    sceKernelDelayThread(40000);
    if (!strcmp(path, "/api/heartbeat")) {
        return send_json(r, s, "{\"SYSTEM\":{\"VERSION\":\"5.4.0\"}}");
    }
    if (!strcmp(path, "/api/platforms")) {
        size_t used = 1;
        json[0] = '[';
        for (int i = 0; i < SYSTEM_COUNT; i++) {
            int n =
                snprintf(json + used, sizeof json - used,
                         "%s{\"id\":%d,\"slug\":\"%s\",\"display_name\":\"%s\",\"rom_count\":%d}",
                         i ? "," : "", i + 1, app_platform_slug(i), app_platform_label(i), LIBRARY);
            if (n < 0 || (size_t)n + 2 >= sizeof json - used) {
                return SKIFF_ERR_BUFFER_TOO_SMALL;
            }
            used += (size_t)n;
        }
        strcpy(json + used, "]");
        return send_json(r, s, json);
    }
    if (!strcmp(path, "/api/collections")) {
        return send_json(
            r, s,
            "[{\"id\":1,\"is_smart\":false,\"name\":\"Ocean crossings\",\"rom_count\":35},"
            "{\"id\":2,\"is_smart\":false,\"name\":\"One of each\",\"rom_count\":7},"
            "{\"id\":3,\"is_smart\":false,\"name\":\"Empty shelf\",\"rom_count\":0}]");
    }
    if (!strcmp(path, "/api/collections/smart")) {
        return send_json(
            r, s, "[{\"id\":4,\"is_smart\":true,\"name\":\"Night voyages\",\"rom_count\":42}]");
    }
    if (strstr(path, "/api/roms?")) {
        return list_games(r, s);
    }
    unsigned id = query(path, "/api/roms/");
    if (id && id <= SYSTEM_COUNT * LIBRARY) {
        int n = game(json, sizeof json, id, 1);
        if (n > 0 && (size_t)n < sizeof json) {
            return send_json(r, s, json);
        }
    }
    s->status = 404;
    return SKIFF_OK;
}

static void release(skiff_transport *self) { (void)self; }
static const skiff_transport_ops ops = {fixture, release};
static skiff_err open_browser(void *ctx, const skiff_app_transport_settings *settings,
                              skiff_transport **out) {
    (void)ctx;
    (void)settings;
    static skiff_transport transport = {&ops};
    *out = &transport;
    return SKIFF_OK;
}
static skiff_err open_download(void *ctx, skiff_transport **out) {
    (void)ctx;
    static skiff_transport transport = {&ops};
    *out = &transport;
    return SKIFF_OK;
}
static int online(void *ctx) {
    (void)ctx;
    return 1;
}
static skiff_err ready(void *ctx) {
    (void)ctx;
    return SKIFF_OK;
}
static skiff_err join(void *ctx, int profile) {
    (void)profile;
    return ready(ctx);
}
static skiff_err joined(void *ctx, int *out) {
    *out = 1;
    return ready(ctx);
}
static skiff_err name(void *ctx, int profile, char *out, size_t size) {
    (void)profile;
    snprintf(out, size, "Skiff Offline");
    return ready(ctx);
}
static void awake(void *ctx) {
    (void)ctx;
    skiff_psp_keep_awake();
}
static void sleep_ms(void *ctx, uint32_t ms) {
    (void)ctx;
    sceKernelDelayThread(ms * 1000U);
}

/* Same queue runner, stack budget and priority as the live worker. No Wi-Fi
 * lifecycle on either thread. The normal worker stop path joins this thread. */
static int downloads(SceSize size, void *arg) {
    (void)size;
    (void)arg;
    skiff_psp_worker *w = &psp.worker;
    while (!w->stop) {
        int ran = 0;
        if (skiff_jobs_run_one(w->config.jobs, &w->env, &ran) != SKIFF_OK) {
            break;
        }
        if (!ran) {
            sceKernelDelayThread(SKIFF_PSP_WORKER_IDLE_US);
        }
    }
    w->running = 0;
    return 0;
}
static skiff_err start_worker(void *ctx, const skiff_app_worker_spec *spec) {
    skiff_psp_worker *w = &psp.worker;
    if (w->started) {
        return SKIFF_ERR_INVALID_ARG;
    }
    const skiff_app_env hooks = skiff_psp_app_env(&psp);
    w->config.jobs = spec->jobs;
    w->config.log = spec->log;
    w->env = (skiff_jobs_env){
        open_download, online,       online,   ready, ready,      hooks.suspends,
        awake,         hooks.now_ms, sleep_ms, ctx,   spec->romm, skiff_psp_resume_pending};
    w->stack_free_min = -1;
    w->thread = sceKernelCreateThread("skiff_fixture", downloads, SKIFF_PSP_WORKER_PRIORITY,
                                      SKIFF_PSP_WORKER_STACK_BYTES, 0, NULL);
    if (w->thread < 0) {
        return SKIFF_ERR_NO_MEMORY;
    }
    w->stop = 0;
    w->running = 1;
    if (sceKernelStartThread(w->thread, 0, NULL) < 0) {
        sceKernelDeleteThread(w->thread);
        w->running = 0;
        return SKIFF_ERR_NO_MEMORY;
    }
    w->started = 1;
    return SKIFF_OK;
}

static void note(const char *text) { skiff_psp_report_line_offscreen(&report, text); }

static skiff_err start(void) {
    static skiff_psp_dialog dialog;
    skiff_err err = skiff_psp_app_start(&psp, PROGRAM, &dialog);
    if (err != SKIFF_OK) {
        return err;
    }
    err = skiff_storage_roots_init(ROOT "/stick", ROOT, &psp.roots);
    if (err != SKIFF_OK) {
        return err;
    }
    uint64_t bytes = 0;
    err = skiff_storage_size(psp.storage, ROOT "/config.ini", &bytes);
    if (err == SKIFF_ERR_STORAGE_NOT_FOUND) {
        static const char defaults[] =
            "[server]\nurl = " SERVER "\n[network]\nprofile = 1\n"
            "[auth]\ntoken = offline-fixture\nscopes = platforms.read,roms.read,collections.read\n";
        err = skiff_storage_replace_whole(psp.storage, ROOT "/config.ini", defaults,
                                          sizeof defaults - 1);
    }
    if (err != SKIFF_OK) {
        return err;
    }
    for (unsigned i = 0; i < PAYLOAD / CHUNK; i++) {
        checksum = (unsigned)crc32(checksum, block, sizeof block);
    }
    skiff_app_config config = skiff_psp_app_config(&psp);
    config.diagnostics = 1;
    skiff_app_env env = skiff_psp_app_env(&psp);
    env.switch_on = online;
    env.net_start = join;
    env.net_poll = joined;
    env.net_online = online;
    env.net_profile_name = name;
    env.tls_start = ready; /* No TLS context. The fixture never opens a socket. */
    env.open_transport = open_browser;
    env.start_worker = start_worker;
    return skiff_app_create(&config, &env, &psp.app);
}

typedef struct timing {
    unsigned frames, draws, slow, peak_heap;
    uint64_t total, worst, update, draw;
} timing;
static timing stats;

/* Cards includes a visit to Details. Keep their rendering costs separate.
 * Write only after the sequence so diagnostics cannot delay measured frames. */
typedef struct draw_sample {
    unsigned draws, slow;
    uint64_t peak;
} draw_sample;
static draw_sample shelf_draw, details_draw;
static int sample_cards;

/* Keep step timings in memory. Printing between steps would change both
 * Memory Stick contention and the point where the diagnostics buffer fills. */
typedef struct filter_profile {
    uint64_t shelf, open, page, options, apply, back, favourites;
} filter_profile;

static filter_profile profile;
static uint64_t *filter_step;
static int automatic = 1;
static const char *banner;
static unsigned banner_frames;
static int batch;
static int skip;
static const char *phase = "Startup";

static void summary(void) {
    char line[320];
    const app_browser *b = &psp.app->browser;
    const skiff_psp_power_events power = skiff_psp_power_events_now();
    snprintf(
        line, sizeof line,
        "%s: frames=%u mean_us=%llu max_us=%llu over33ms=%u update_max_us=%llu draw_max_us=%llu "
        "suspends=%d resumes=%d power_slot=%d",
        phase, stats.frames, (unsigned long long)(stats.total / (stats.frames ? stats.frames : 1)),
        (unsigned long long)stats.worst, stats.slow, (unsigned long long)stats.update,
        (unsigned long long)stats.draw, power.suspends, power.resumes, power.registration);
    note(line);
    skiff_log_write(skiff_app_log(psp.app), SKIFF_LOG_INFO, "offline", "%s", line);
    snprintf(
        line, sizeof line,
        "%s: heap_peak_KiB=%u free_KiB=%u largest_KiB=%u stack_free=%d/%d loads=%u disk_hits=%u "
        "evictions=%u draws=%u",
        phase, stats.peak_heap, (unsigned)sceKernelTotalFreeMemSize() / 1024,
        (unsigned)sceKernelMaxFreeMemSize() / 1024, skiff_psp_caller_stack_free(&psp.caller),
        skiff_psp_worker_stack_free(&psp.worker), b->loads, b->disk_hits, b->evictions,
        stats.draws);
    note(line);
    skiff_log_write(skiff_app_log(psp.app), SKIFF_LOG_INFO, "offline", "%s", line);
    memset(&stats, 0, sizeof stats);
}

static uint64_t ticks(void) { return (uint64_t)sceKernelGetSystemTimeWide(); }

static void frame(unsigned action) {
    skiff_app *app = psp.app;
    const uint64_t started = ticks();
    SceCtrlData pad = {0};
    sceCtrlPeekBufferPositive(&pad, 1);
    unsigned buttons = skiff_ui_input_update(&psp.input, pad.Buttons);
    if (automatic) {
        if (buttons & SKIFF_UI_ACTION_START) {
            skip = 1;
        }
    } else {
        action = buttons;
        /* Never prompt for an address, credentials or a network profile. */
        if (app->screen == SKIFF_APP_SCREEN_SETTINGS && app->browser.panel == PANEL_NONE &&
            app->settings_list.selected < 4 && app->settings_list.selected != 2 &&
            (action & SKIFF_UI_ACTION_CONFIRM)) {
            app_note(app, app_words(app, "Offline test only", "Prueba sin conexion"));
            action = 0;
        }
    }
    skiff_app_update(app, action);
    const skiff_app_view *v = skiff_app_view_now(app);
    if (v->dialog != SKIFF_APP_DIALOG_NONE) {
        skiff_app_dialog_done(app, SKIFF_APP_DIALOG_CANCELLED, NULL);
    }
    const uint64_t updated = ticks();
    static int banner_visible;
    const int show = !automatic && banner_frames != 0;
    const int redraw = skiff_psp_redraw(&psp, v) || stats.frames == 0 || show != banner_visible;
    banner_visible = show;
    if (show) {
        banner_frames--;
    }
    if (redraw) {
        stats.draws++;
        skiff_psp_ui_begin_frame(&psp.ui);
        skiff_psp_draw_view(&psp, v);
        if (automatic) {
            char label[80];
            snprintf(label, sizeof label, "SKIFF OFFLINE    /    %s", phase);
            skiff_psp_ui_rect(&psp.ui, 0, 247, 480, 25, SKIFF_PSP_UI_COLOUR_BACKGROUND);
            skiff_psp_ui_text(&psp.ui, 12, 264, 0.6f, SKIFF_PSP_UI_COLOUR_TEXT, label);
            skiff_psp_ui_text(&psp.ui, 363, 264, 0.6f, SKIFF_PSP_UI_COLOUR_ATTENTION,
                              app_words(app, "START   Skip", "START   Saltar"));
        } else if (show) {
            skiff_psp_ui_rect(&psp.ui, 0, 247, 480, 25, SKIFF_PSP_UI_COLOUR_BACKGROUND);
            skiff_psp_ui_text(&psp.ui, 12, 264, 0.6f, SKIFF_PSP_UI_COLOUR_ATTENTION, banner);
        }
        skiff_psp_ui_end_frame(&psp.ui);
    }
    const uint64_t drawn = ticks();
    if (redraw) {
        skiff_psp_ui_present(&psp.ui);
    } else {
        skiff_psp_ui_wait();
    }
    uint64_t elapsed = ticks() - started;
    if (sample_cards && redraw) {
        draw_sample *sample = v->screen == SKIFF_APP_SCREEN_DETAILS ? &details_draw : &shelf_draw;
        sample->draws++;
        sample->slow += elapsed > 33000;
        if (sample->peak < drawn - updated) {
            sample->peak = drawn - updated;
        }
    }
    stats.total += elapsed;
    stats.frames++;
    stats.slow += elapsed > 33000;
    if (stats.worst < elapsed) {
        stats.worst = elapsed;
    }
    if (stats.update < updated - started) {
        stats.update = updated - started;
    }
    if (filter_step && *filter_step < updated - started) {
        *filter_step = updated - started;
    }
    if (stats.draw < drawn - updated) {
        stats.draw = drawn - updated;
    }
    if (stats.frames % 30 == 1) {
        unsigned heap = (unsigned)mallinfo().uordblks / 1024;
        if (heap > stats.peak_heap) {
            stats.peak_heap = heap;
        }
    }
    if (automatic || skiff_app_downloading(app)) {
        skiff_psp_keep_awake();
    }
}

static int stopped(void) {
    return skip || skiff_psp_exit_requested() || skiff_app_quit_requested(psp.app);
}

static int pause_frames(unsigned n) {
    for (unsigned i = 0; i < n && !stopped(); i++) {
        frame(0);
    }
    return !stopped();
}

static int settle(skiff_app_screen screen) {
    const uint64_t deadline = ticks() + 20000000ULL;
    unsigned quiet = 0;
    while (!stopped() && ticks() < deadline) {
        frame(0);
        skiff_app *app = psp.app;
        if (app->screen == SKIFF_APP_SCREEN_MESSAGE) {
            note(app->view.lines[0]);
            return 0;
        }
        if (app->screen == screen && app->request == REQUEST_NONE && !app_call_busy(app)) {
            if (++quiet >= 14) {
                return 1;
            }
        } else {
            quiet = 0;
        }
    }
    return 0;
}

static int focus_ready(unsigned number) {
    skiff_app *app = psp.app;
    const unsigned id = number * SYSTEM_COUNT + 1;
    char path[96];
    snprintf(path, sizeof path, ART "%u.png?v=1", id);
    const app_art *art = app_art_find(app, id, path);
    const skiff_app_view *v = &app->view;
    size_t i = v->list.selected - v->list.first;
    return v->list.selected == number && i < v->row_count && art && art->image == v->rows[i].art;
}

/* Filter a mixed collection while its second page is visible. The first
 * page of the new filter must replace the old page, including its cursor. */
static int check_filter(void) {
    skiff_app *app = psp.app;
    filter_step = &profile.shelf;
    frame(SKIFF_UI_ACTION_DOWN);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->view.list.count != 4) {
        return 0;
    }
    filter_step = &profile.open;
    frame(SKIFF_UI_ACTION_CONFIRM);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->library.count != 35) {
        return 0;
    }
    filter_step = &profile.page;
    frame(SKIFF_UI_ACTION_LEFT);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->library.selected != 34) {
        return 0;
    }
    filter_step = &profile.options;
    frame(SKIFF_UI_ACTION_MENU);
    frame(SKIFF_UI_ACTION_DOWN);
    frame(SKIFF_UI_ACTION_DOWN);
    filter_step = &profile.apply;
    frame(SKIFF_UI_ACTION_CONFIRM);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->library.count != 5 ||
        app->library.selected != 0) {
        return 0;
    }
    filter_step = &profile.back;
    frame(SKIFF_UI_ACTION_BACK);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->browser.shelf != COLLECTIONS) {
        return 0;
    }
    filter_step = &profile.favourites;
    frame(SKIFF_UI_ACTION_UP);
    return settle(SKIFF_APP_SCREEN_LIBRARY) && app->library.count == 14;
}

static int exercise(void) {
    skiff_app *app = psp.app;
    if (!settle(SKIFF_APP_SCREEN_LIBRARY)) {
        return 0;
    }
    frame(SKIFF_UI_ACTION_START);
    if (!pause_frames(35) || app->view.list.count != SYSTEM_COUNT) {
        return 0;
    }
    summary();
    phase = "1/4   Cards";
    sample_cards = 1;
    frame(SKIFF_UI_ACTION_CONFIRM);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->library.count != LIBRARY || !focus_ready(0)) {
        return 0;
    }
    const skiff_cover *first = app->view.rows[0].art;
    frame(SKIFF_UI_ACTION_CONFIRM);
    if (!settle(SKIFF_APP_SCREEN_DETAILS) || app->view.cover != first || !pause_frames(25)) {
        return 0;
    }
    frame(SKIFF_UI_ACTION_BACK);
    summary();
    sample_cards = 0;
    char card_report[160];
    snprintf(card_report, sizeof card_report,
             "Cards draw (us): shelf=%llu details=%llu draws=%u/%u over33ms=%u/%u",
             (unsigned long long)shelf_draw.peak, (unsigned long long)details_draw.peak,
             shelf_draw.draws, details_draw.draws, shelf_draw.slow, details_draw.slow);
    note(card_report);
    phase = "2/4   Cache";
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < 12; i++) {
            frame(pass ? SKIFF_UI_ACTION_LEFT : SKIFF_UI_ACTION_RIGHT);
            if (!pause_frames(i % 4 == 0 ? 13 : 4)) {
                return 0;
            }
        }
        if (!settle(SKIFF_APP_SCREEN_LIBRARY) || !focus_ready(pass ? 0 : 12)) {
            return 0;
        }
    }
    if (app->browser.evictions == 0 || app->browser.disk_hits == 0) {
        return 0;
    }
    summary();
    phase = "3/4   10 000";
    frame(SKIFF_UI_ACTION_LEFT);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->library.selected != LIBRARY - 1) {
        return 0;
    }
    for (unsigned j = 0; j < 3; j++) {
        app->settings.library_view = j == 0 ? SKIFF_LIST : j == 1 ? SKIFF_DETAILED : SKIFF_CARDS;
        app_browser_lists(app);
        app->dirty = 1;
        if (!pause_frames(38) || app->view.list.selected != LIBRARY - 1) {
            return 0;
        }
    }
    frame(SKIFF_UI_ACTION_RIGHT);
    frame(SKIFF_UI_ACTION_BACK);
    frame(SKIFF_UI_ACTION_DOWN);
    if (!settle(SKIFF_APP_SCREEN_LIBRARY) || app->library.count != 14 ||
        app->browser.shelf != FAVOURITES) {
        return 0;
    }
    summary();
    phase = "3/4   Filter";
    int ok = check_filter();
    filter_step = NULL;
    char line[192];
    snprintf(line, sizeof line,
             "Mixed update peaks (us): shelf=%llu open=%llu page=%llu options=%llu "
             "apply=%llu back=%llu favourites=%llu",
             (unsigned long long)profile.shelf, (unsigned long long)profile.open,
             (unsigned long long)profile.page, (unsigned long long)profile.options,
             (unsigned long long)profile.apply, (unsigned long long)profile.back,
             (unsigned long long)profile.favourites);
    note(line);
    if (!ok) {
        return 0;
    }
    summary();
    phase = "4/4   256 KiB";
    note(app->view.rows[0].installed ? "Install record found" : "Install record missing");
    if (!app->view.rows[0].installed && !app_queue_job_for(app, 1)) {
        frame(SKIFF_UI_ACTION_CONFIRM);
        if (!settle(SKIFF_APP_SCREEN_DETAILS)) {
            return 0;
        }
        frame(SKIFF_UI_ACTION_CONFIRM);
        if (!settle(SKIFF_APP_SCREEN_LIBRARY)) {
            return 0;
        }
    }
    frame(SKIFF_UI_ACTION_EXTRA);
    /* Recover interrupted synthetic batches from earlier builds, exercising the same
     * per-job Retry action as the player. Leave other errors and cancellations alone. */
    unsigned retries = 0;
    for (size_t i = 0; i < app->queue.count && !stopped(); i++) {
        const skiff_job *job = &app->queue.jobs[i];
        if (job->state != SKIFF_JOB_FAILED || job->error != SKIFF_ERR_STORAGE_NO_MEDIA ||
            strncmp(job->target, ROOT "/stick/", sizeof(ROOT "/stick/") - 1) != 0) {
            continue;
        }
        phase = "4/4   Retry";
        skiff_ui_list_select(&app->queue_list, i);
        frame(SKIFF_UI_ACTION_CONFIRM);
        while (!stopped() && app->edit != EDIT_NONE) {
            frame(0);
        }
        if (app->screen != SKIFF_APP_SCREEN_QUEUE) {
            return 0;
        }
        retries++;
    }
    uint64_t deadline = ticks() + 15000000ULL + 10000000ULL * retries;
    while (!stopped() && skiff_app_downloading(app) && ticks() < deadline) {
        frame(0);
    }
    if (!pause_frames(24)) {
        return 0;
    }
    if (retries) {
        for (size_t i = 0; i < app->queue.count; i++) {
            if (app_job_unfinished(&app->queue.jobs[i])) {
                return 0;
            }
        }
        note("Offline batch recovered");
    }
    uint64_t size = 0;
    if (skiff_storage_size(psp.storage, ROOT "/stick/ISO/Offline 00001.iso", &size) != SKIFF_OK ||
        size != PAYLOAD) {
        return 0;
    }
    frame(SKIFF_UI_ACTION_BACK);
    frame(SKIFF_UI_ACTION_START);
    frame(SKIFF_UI_ACTION_UP);
    return settle(SKIFF_APP_SCREEN_LIBRARY) && app->browser.shelf == RECENT && app->view.row_count;
}

int main(void) {
    skiff_psp_install_callbacks();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    skiff_psp_report_open(&report, PROGRAM);
    note("Skiff Offline / synthetic data / no network");
    skiff_err err = start();
    if (err != SKIFF_OK) {
        note(skiff_err_name(err));
        skiff_psp_report_close(&report);
        sceKernelExitGame();
        return 1;
    }
    uint64_t ignored = 0;
    batch = skiff_storage_size(psp.storage, ROOT "/automated.txt", &ignored) == SKIFF_OK;
    char info[128];
    snprintf(info, sizeof info, "CPU %d MHz, %u slots, stack order browse/download",
             scePowerGetCpuClockFrequency(), (unsigned)psp.app->browser.slots);
    note(info);
    /* Respect saved preferences during free browsing. Test the default cache first. */
    while (psp.app->screen == SKIFF_APP_SCREEN_STARTING && !skiff_psp_exit_requested() &&
           !skiff_app_quit_requested(psp.app)) {
        frame(0);
    }
    if (psp.app->screen == SKIFF_APP_SCREEN_STARTING) {
        (void)skiff_psp_app_finish(&psp);
        skiff_psp_report_close(&report);
        sceKernelExitGame();
        return 0;
    }
    skiff_library_view saved = psp.app->settings.library_view;
    int prefetch = psp.app->settings.artwork_prefetch;
    psp.app->settings.library_view = SKIFF_CARDS;
    psp.app->settings.artwork_prefetch = 1;
    int ok = exercise();
    summary();
    if (!ok && !skip) {
        snprintf(info, sizeof info, "screen=%d shelf=%d count=%u selected=%u request=%d",
                 psp.app->screen, psp.app->browser.shelf, (unsigned)psp.app->library.count,
                 (unsigned)psp.app->library.selected, psp.app->request);
        note(info);
    }
    const char *result = skip ? "SKIFF OFFLINE SKIPPED"
                         : ok ? "SKIFF OFFLINE OK"
                              : "SKIFF OFFLINE FAIL";
    note(result);
    skiff_log_write(skiff_app_log(psp.app), SKIFF_LOG_INFO, "offline", "%s", result);
    psp.app->settings.library_view = saved;
    psp.app->settings.artwork_prefetch = prefetch;
    automatic = 0;
    if (!skiff_psp_exit_requested()) {
        if (psp.app->connect == CONNECT_DONE && psp.app->screen != SKIFF_APP_SCREEN_MESSAGE) {
            app_home(psp.app, RECENT);
        }
        banner = skip ? app_words(psp.app, "Test skipped", "Prueba omitida")
                 : ok ? app_words(psp.app, "Offline test OK   /   Explore the library",
                                  "Prueba OK   /   Explora la biblioteca")
                      : app_words(psp.app, "Test failed   /   Check result.txt",
                                  "Prueba fallida   /   Consulta result.txt");
        banner_frames = 150;
        phase = "Interactive";
        skip = 0;
        while (!stopped() && (!batch || stats.frames < 180)) {
            frame(0);
            if (stats.frames >= 900) {
                summary();
            }
        }
        if (batch && psp.app->view.layout == SKIFF_LAYOUT_HOME) {
            note("Interactive Home OK");
        }
        summary();
    }
    const int released = skiff_psp_app_finish(&psp);
    note(released ? "Teardown OK" : "Teardown incomplete");
    skiff_psp_report_close(&report);
    sceKernelExitGame();
    return ok && released ? 0 : 1;
}
