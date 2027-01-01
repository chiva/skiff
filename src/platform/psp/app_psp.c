#include "app_psp.h"

#include <malloc.h>
#include <psa/crypto.h>
#include <pspctrl.h>
#include <pspkernel.h>
#include <pspsysmem.h>
#include <pspwlan.h>
#include <stdlib.h>
#include <string.h>

#include "skiff/curl_transport.h"

#include "kirk_entropy.h"
#include "lifecycle.h"
#include "storage_psp.h"

#define US_PER_MS 1000LL
#define MS_PER_S 1000U
#define BYTES_PER_KB 1024U
/* sceWlanGetSwitchState() with the switch off (pspwlan.h names no value). */
#define WLAN_SWITCH_OFF 0
/* A name lookup waits this long per try, with this many more tries (about 15 s in all), against the
 * minutes curl's unbounded lookup took on a PSP whose DNS server did not answer (0.2.0,
 * 2026-10-09).
 */
#define RESOLVE_TIMEOUT_S 5U
#define RESOLVE_RETRIES 2
/* The most one of the screen's requests may take, the lookup aside: a page of the library or a
 * game's details is tens of KB, seconds even on poor Wi-Fi. A request that still trickles after
 * this ends as a timeout the player can retry, instead of holding the screen. */
#define BROWSE_TIMEOUT_S 60L

enum {
    LINE_HEIGHT = SKIFF_APP_LINE_HEIGHT,
    LINE_BASELINE = 10,
    /* A heading's glyphs, 1.25 times body text's, keep its proportions on the taller line. */
    HEADING_BASELINE = 12,
    BLOCK_GAP = SKIFF_APP_BLOCK_GAP,
    PROGRESS_HEIGHT = SKIFF_APP_PROGRESS_HEIGHT,
};

/* A heading line's text size (skiff/app.h sizes its wrapping by the scale). */
#define HEADING_SIZE (SKIFF_PSP_UI_TEXT_SIZE * SKIFF_APP_HEADING_SCALE)

/* The app sizes its lists by its body geometry: it must be the body this renderer draws. */
_Static_assert(SKIFF_APP_BODY_HEIGHT == SKIFF_PSP_UI_CONTENT_BOTTOM - SKIFF_PSP_UI_CONTENT_TOP,
               "skiff/app.h's body height must be the area between header and footer");
_Static_assert(SKIFF_APP_BLOCK_GAP + SKIFF_COVER_HEIGHT <= SKIFF_APP_BODY_HEIGHT,
               "the cover box must fit the body");
_Static_assert(SKIFF_APP_LINE_HEIGHT == SKIFF_PSP_UI_ROW_HEIGHT,
               "skiff/app.h's line height must be a list row's");
_Static_assert(SKIFF_APP_SYMBOL_WIDTH == SKIFF_PSP_UI_SYMBOL_WIDTH,
               "skiff/app.h's tables leave a button symbol the room the renderer draws it in");
_Static_assert(SKIFF_UI_SYMBOL_SIZE <= SKIFF_APP_SYMBOL_WIDTH,
               "a scrolling text leaves its arrows the room they are drawn in");
_Static_assert(SKIFF_APP_HEADING_LINE_HEIGHT - HEADING_BASELINE >= LINE_HEIGHT - LINE_BASELINE,
               "a heading line leaves its descenders at least body text's room");

/* ---- Measurements (hardware row A1, debug level) ---- */

static unsigned heap_used_kb(void) {
    const struct mallinfo heap = mallinfo();
    return (unsigned)((size_t)heap.uordblks / BYTES_PER_KB);
}

/* One line per request on the UI thread: the first one on a new connection carries the TLS
 * handshake and the parsing of the trusted CAs, and the heap after it what they keep. */
static void log_request(skiff_psp_app *platform, long long started_us,
                        const skiff_http_response *response, skiff_err err) {
    skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                    "request: %lld ms, HTTP %ld, %llu body bytes, %ld new connection(s), %s %s, "
                    "heap %u KB: %s (%d)",
                    (sceKernelGetSystemTimeWide() - started_us) / US_PER_MS, response->status,
                    (unsigned long long)response->body_bytes, response->new_connections,
                    response->tls_version, response->tls_cipher, heap_used_kb(),
                    skiff_err_name(err), (int)err);
}

static void count_frame(skiff_psp_app *platform, skiff_app_screen screen, unsigned actions) {
    skiff_psp_app_stats *stats = &platform->stats;
    const long long now = sceKernelGetSystemTimeWide();
    if (stats->last_frame_us != 0) {
        const long long gap = now - stats->last_frame_us;
        stats->gap_total_us += gap;
        stats->gap_max_us = gap > stats->gap_max_us ? gap : stats->gap_max_us;
        stats->frames++;
        if (gap >= SKIFF_PSP_APP_SLOW_FRAME_US) {
            /* The rest is the time between two steps (the main loop) or a suspend. */
            skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                            "slow frame: %lld ms: buttons %lld, update %lld, draw %lld, present "
                            "%lld ms, screen %d, actions 0x%X",
                            gap / US_PER_MS, stats->input_us / US_PER_MS,
                            stats->update_us / US_PER_MS, stats->draw_us / US_PER_MS,
                            stats->present_us / US_PER_MS, (int)screen, actions);
        }
    } else {
        stats->period_start_us = now;
    }
    stats->last_frame_us = now;
    if (now - stats->period_start_us < SKIFF_PSP_APP_STATS_PERIOD_US || stats->frames == 0) {
        return;
    }
    unsigned heap = heap_used_kb();
    if (heap > stats->peak_heap_kb) {
        stats->peak_heap_kb = heap;
    }
    skiff_log_write(
        skiff_app_log(platform->app), SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
        "stats: %d frames, mean %lld ms, longest %lld ms; heap %u KB peak %u KB; system free %u KB "
        "(largest %u KB); worker stack lowest free %d bytes, browse %d",
        stats->frames, stats->gap_total_us / stats->frames / US_PER_MS,
        stats->gap_max_us / US_PER_MS, heap, stats->peak_heap_kb,
        (unsigned)(sceKernelTotalFreeMemSize() / BYTES_PER_KB),
        (unsigned)(sceKernelMaxFreeMemSize() / BYTES_PER_KB),
        skiff_psp_worker_stack_free(&platform->worker),
        skiff_psp_caller_stack_free(&platform->caller));
    stats->period_start_us = now;
    stats->gap_total_us = 0;
    stats->gap_max_us = 0;
    stats->frames = 0;
}

/* ---- skiff_app_env ---- */

static int64_t now_ms(void *ctx) {
    (void)ctx;
    return (int64_t)(sceKernelGetSystemTimeWide() / US_PER_MS);
}

static float measure(void *ctx, const char *text) {
    skiff_psp_app *platform = ctx;
    return skiff_psp_ui_measure(&platform->style, text);
}

static int switch_on(void *ctx) {
    (void)ctx;
    return sceWlanGetSwitchState() != WLAN_SWITCH_OFF;
}

/* Loads the network modules unless they all are, with net_lock held: the worker's reload may have
 * left them unloaded or half loaded. */
static skiff_err load_network(skiff_psp_app *platform) {
    if (platform->net.stage == SKIFF_PSP_NET_APCTL) {
        return SKIFF_OK;
    }
    /* Whatever is up from a failed load goes down first, so this one starts clean. A layer that
     * will not come down keeps its stage: loading over it would lose track of it, so the error is
     * returned instead (the next try unloads again). */
    if (platform->net.stage != SKIFF_PSP_NET_NONE) {
        const skiff_err err = skiff_psp_net_unload(&platform->net);
        if (err != SKIFF_OK) {
            return err;
        }
    }
    const skiff_err err = skiff_psp_net_load(&platform->net, SKIFF_PSP_NET_CPU_MHZ);
    if (err != SKIFF_OK) {
        (void)skiff_psp_net_unload(&platform->net);
    }
    return err;
}

/* The network lock without waiting: the worker may hold it for a whole rejoin (up to 30 s), and the
 * UI keeps drawing meanwhile and tries again on the next frame. */
static int try_take_network(skiff_psp_app *platform) {
    if (!platform->holds_net) {
        platform->holds_net = skiff_psp_mutex_try_lock(&platform->net_lock);
    }
    return platform->holds_net;
}

static void give_network(skiff_psp_app *platform) {
    if (platform->holds_net) {
        platform->holds_net = 0;
        skiff_psp_mutex_unlock(&platform->net_lock);
    }
}

/* The join net_start asked for begins once the UI has the network lock: whether the access point is
 * still joined is read under it too, since the worker may be tearing the connection down. */
static skiff_err begin_join(skiff_psp_app *platform, int *joined) {
    platform->join_wanted = 0;
    skiff_err err = load_network(platform);
    if (err != SKIFF_OK) {
        give_network(platform);
        return err;
    }
    const int suspend_count = skiff_psp_power_events_now().suspends;
    const int standing = !platform->net_failed && platform->net.joined_suspends == suspend_count &&
                         skiff_psp_net_online(&platform->net) == SKIFF_OK;
    /* What the join saw: whether a connection was kept is not visible otherwise, and a stale one
     * fails only on the next request. */
    skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                    "join: %s, suspends %d (joined at %d), request failed %d, access point %d",
                    standing ? "kept the connection" : "joining afresh", suspend_count,
                    platform->net.joined_suspends, platform->net_failed, platform->net.apctl_state);
    if (standing) {
        give_network(platform);
        *joined = 1;
        return SKIFF_OK;
    }
    /* A connection half gone (out of range, one a suspend took, or one a request just failed over,
     * although the access point still reads as joined) is dropped before joining again. */
    platform->join_suspends = suspend_count;
    (void)skiff_psp_net_disconnect(&platform->net, SKIFF_PSP_APP_DROP_TIMEOUT_US);
    err = skiff_psp_net_connect_start(&platform->net, platform->join_profile,
                                      SKIFF_PSP_APP_JOIN_TIMEOUT_US);
    if (err != SKIFF_OK) {
        give_network(platform);
    }
    return err;
}

/* Read under the network lock without waiting for it: while the worker holds it (a rejoin under
 * way) or the app's own join does, the answer is "not yet". A join from before the last suspend
 * never counts, though the access point may still read as joined. */
static int net_online(void *ctx) {
    skiff_psp_app *platform = ctx;
    if (platform->join_wanted || platform->holds_net ||
        !skiff_psp_mutex_try_lock(&platform->net_lock)) {
        return 0;
    }
    const int online = platform->net.joined_suspends == skiff_psp_power_events_now().suspends &&
                       skiff_psp_net_online(&platform->net) == SKIFF_OK;
    skiff_psp_mutex_unlock(&platform->net_lock);
    return online;
}

static void net_failed(void *ctx) { ((skiff_psp_app *)ctx)->net_failed = 1; }

static void leave_network(void *ctx) {
    skiff_psp_app *platform = ctx;
    platform->join_wanted = 0;
    platform->net_failed = 1;
    if (platform->net.stage != SKIFF_PSP_NET_NONE && try_take_network(platform)) {
        (void)skiff_psp_net_disconnect(&platform->net, SKIFF_PSP_APP_DROP_TIMEOUT_US);
        give_network(platform);
    }
}

static skiff_err net_start(void *ctx, int profile) {
    skiff_psp_app *platform = ctx;
    platform->join_profile = profile;
    platform->join_wanted = 1;
    return SKIFF_OK;
}

static skiff_err net_poll(void *ctx, int *joined) {
    skiff_psp_app *platform = ctx;
    *joined = 0;
    if (platform->join_wanted) {
        return try_take_network(platform) ? begin_join(platform, joined) : SKIFF_OK;
    }
    skiff_err result = SKIFF_OK;
    if (!skiff_psp_net_connect_poll(&platform->net, &result)) {
        return SKIFF_OK;
    }
    /* Read before the lock goes: the worker's rejoin may overwrite them right after. */
    const char *failed_call = platform->net.failed_call != NULL ? platform->net.failed_call : "-";
    const int sce_result = platform->net.sce_result;
    if (result == SKIFF_OK) {
        platform->net.joined_suspends = platform->join_suspends;
        platform->net_failed = 0;
    }
    /* A join that spans a suspend may report the address it had before it: not joined, so the
     * app's retry joins again from scratch (begin_join() drops it first). */
    if (result == SKIFF_OK && platform->join_suspends != skiff_psp_power_events_now().suspends) {
        failed_call = "join spanned a suspend";
        result = SKIFF_ERR_NET_WIFI_JOIN;
    }
    give_network(platform);
    *joined = result == SKIFF_OK;
    if (result != SKIFF_OK) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_WARN, SKIFF_APP_LOG_TAG,
                        "join: %s 0x%08X", failed_call, (unsigned)sce_result);
    }
    return result;
}

static skiff_err net_profile(void *ctx, int *profile) {
    const skiff_psp_app *platform = ctx;
    if (platform->picked_error == SKIFF_OK) {
        *profile = platform->picked_profile;
    }
    return platform->picked_error;
}

static skiff_err net_profile_name(void *ctx, int profile, char *out, size_t size) {
    (void)ctx;
    return skiff_psp_net_profile_name(profile, out, size);
}

static skiff_err tls_start(void *ctx) {
    skiff_psp_app *platform = ctx;
    if (platform->tls_started) {
        return SKIFF_OK;
    }
    const skiff_err init = skiff_net_global_init();
    if (init == SKIFF_OK) {
        platform->tls_started = 1;
        return SKIFF_OK;
    }
    /* Without ARK, or with a generator that failed its health test: say which. */
    const skiff_err status = skiff_psp_entropy_status();
    return status != SKIFF_OK ? status : init;
}

/* curl's lookups cannot time out on the PSP (skiff/curl_transport.h): every transport looks names
 * up here instead, within RESOLVE_TIMEOUT_S per try and RESOLVE_RETRIES more tries. Called from the
 * UI thread and the worker alike; the log is thread-safe. */
static skiff_err resolve(void *ctx, const char *host, char *address, size_t address_size) {
    skiff_psp_app *platform = ctx;
    const long long started_us = sceKernelGetSystemTimeWide();
    const skiff_err err =
        skiff_psp_net_resolve(host, RESOLVE_TIMEOUT_S, RESOLVE_RETRIES, address, address_size);
    skiff_log_write(
        skiff_app_log(platform->app), err == SKIFF_OK ? SKIFF_LOG_DEBUG : SKIFF_LOG_WARN,
        SKIFF_APP_LOG_TAG, "resolve %s: %lld ms: %s (%d)", host,
        (sceKernelGetSystemTimeWide() - started_us) / US_PER_MS, skiff_err_name(err), (int)err);
    return err;
}

/* total_timeout_s: BROWSE_TIMEOUT_S for the screen's requests, 0 (none) for downloads. */
static skiff_curl_config curl_config(skiff_psp_app *platform,
                                     const skiff_app_transport_settings *settings,
                                     long total_timeout_s) {
    const skiff_curl_config curl = {
        .ca_file = settings->ca_file[0] != '\0' ? settings->ca_file : NULL,
        .client_cert = settings->client_cert[0] != '\0' ? settings->client_cert : NULL,
        .client_key = settings->client_key[0] != '\0' ? settings->client_key : NULL,
        .default_headers = settings->headers,
        .default_header_count = settings->header_count,
        .total_timeout_s = total_timeout_s,
        .resolve = resolve,
        .resolve_ctx = platform,
    };
    return curl;
}

/* The browse transport, used on the browsing thread (call_psp.h): each request holds net_lock, so
 * the worker cannot disconnect or unload the network under it. The lock is taken without waiting:
 * while the worker recovers the network (or the UI joins), the request fails as a lost connection,
 * and the player's retry joins again once it is free. A cancelled call stops its transfer. */
typedef struct guarded_transport {
    skiff_transport base;
    skiff_transport *inner;
    skiff_psp_app *platform;
} guarded_transport;

/* The request's own stop hook, and the call's cancel before it. */
typedef struct guarded_stop {
    skiff_http_stop_fn inner;
    void *inner_ctx;
    const skiff_psp_caller *caller;
} guarded_stop;

static skiff_err guarded_should_stop(void *ctx) {
    const guarded_stop *stop = ctx;
    if (skiff_psp_caller_cancelled(stop->caller)) {
        return SKIFF_ERR_CANCELLED;
    }
    return stop->inner != NULL ? stop->inner(stop->inner_ctx) : SKIFF_OK;
}

static skiff_err guarded_perform(skiff_transport *transport, const skiff_http_request *request,
                                 skiff_http_response *response) {
    guarded_transport *guarded = (guarded_transport *)transport;
    skiff_psp_app *platform = guarded->platform;
    if (!skiff_psp_mutex_try_lock(&platform->net_lock)) {
        return SKIFF_ERR_NET_CONNECTION_LOST;
    }
    guarded_stop stop = {request->should_stop, request->stop_ctx, &platform->caller};
    skiff_http_request stoppable = *request;
    stoppable.should_stop = guarded_should_stop;
    stoppable.stop_ctx = &stop;
    const long long started_us = sceKernelGetSystemTimeWide();
    const skiff_err err = guarded->inner->ops->perform(guarded->inner, &stoppable, response);
    skiff_psp_mutex_unlock(&platform->net_lock);
    log_request(platform, started_us, response, err);
    return err;
}

static void guarded_destroy(skiff_transport *transport) {
    guarded_transport *guarded = (guarded_transport *)transport;
    skiff_transport_destroy(guarded->inner);
    free(guarded);
}

static const skiff_transport_ops GUARDED_OPS = {guarded_perform, guarded_destroy};

static skiff_err open_transport(void *ctx, const skiff_app_transport_settings *settings,
                                skiff_transport **out) {
    skiff_psp_app *platform = ctx;
    *out = NULL;
    guarded_transport *guarded = calloc(1, sizeof *guarded);
    if (guarded == NULL) {
        return SKIFF_ERR_NO_MEMORY;
    }
    const skiff_curl_config curl = curl_config(platform, settings, BROWSE_TIMEOUT_S);
    const skiff_err err = skiff_curl_transport_create(&curl, &guarded->inner);
    if (err != SKIFF_OK) {
        free(guarded);
        return err;
    }
    guarded->base.ops = &GUARDED_OPS;
    guarded->platform = platform;
    *out = &guarded->base;
    return SKIFF_OK;
}

/* The browsing thread starts with the first call: the free-space count at startup (app.c), which
 * then runs while the Wi-Fi joins instead of holding the starting screen for 3 s (S1). */
static skiff_err call_start(void *ctx, skiff_app_call_fn fn, void *arg) {
    skiff_psp_app *platform = ctx;
    if (!platform->caller.started) {
        const skiff_err err =
            skiff_psp_caller_start(&platform->caller, skiff_app_log(platform->app));
        if (err != SKIFF_OK) {
            return err;
        }
    }
    /* Startup creates the logger on this caller's first task. */
    platform->caller.log = skiff_app_log(platform->app);
    return skiff_psp_caller_call(&platform->caller, fn, arg);
}

static int call_done(void *ctx) {
    skiff_psp_app *platform = ctx;
    return skiff_psp_caller_done(&platform->caller);
}

static void call_cancel(void *ctx) {
    skiff_psp_app *platform = ctx;
    skiff_psp_caller_cancel(&platform->caller);
}

static uint32_t suspends(void *ctx) {
    (void)ctx;
    return (uint32_t)skiff_psp_power_events_now().suspends;
}

static skiff_err random_bytes(void *ctx, unsigned char *out, size_t size) {
    (void)ctx;
    /* TLS's generator, seeded from KIRK (kirk_entropy.c); started by tls_start. */
    return psa_generate_random(out, size) == PSA_SUCCESS ? SKIFF_OK : SKIFF_ERR_NET_ENTROPY;
}

static skiff_err start_worker(void *ctx, const skiff_app_worker_spec *spec) {
    skiff_psp_app *platform = ctx;
    const skiff_psp_worker_config config = {
        .jobs = spec->jobs,
        .romm = spec->romm,
        .net = &platform->net,
        .profile = spec->profile,
        .curl = curl_config(platform, spec->transport, 0),
        .transport_status = platform->tls_started ? SKIFF_OK : SKIFF_ERR_NET_ENTROPY,
        .net_lock = &platform->net_lock,
        .log = spec->log,
    };
    return skiff_psp_worker_start(&platform->worker, &config);
}

static skiff_err stop_worker(void *ctx) {
    skiff_psp_app *platform = ctx;
    const skiff_err err =
        skiff_psp_worker_stop(&platform->worker, SKIFF_PSP_WORKER_STOP_TIMEOUT_US);
    platform->worker_stuck = err != SKIFF_OK;
    return err;
}

skiff_app_env skiff_psp_app_env(skiff_psp_app *platform) {
    const skiff_app_env env = {
        .ctx = platform,
        .now_ms = now_ms,
        .measure = measure,
        .switch_on = switch_on,
        .net_start = net_start,
        .net_poll = net_poll,
        .net_online = net_online,
        .leave_network = leave_network,
        .net_failed = net_failed,
        .net_profile = net_profile,
        .net_profile_name = net_profile_name,
        .tls_start = tls_start,
        .open_transport = open_transport,
        .random = random_bytes,
        .cover_ready = skiff_psp_ui_publish,
        .start_worker = start_worker,
        .stop_worker = stop_worker,
        .call_start = call_start,
        .call_done = call_done,
        .call_cancel = call_cancel,
        .suspends = suspends,
    };
    return env;
}

skiff_app_config skiff_psp_app_config(skiff_psp_app *platform) {
    const skiff_app_config config = {
        .storage = platform->storage,
        .roots = platform->roots,
        .language = skiff_language_from_psp(skiff_psp_ui_system_language()),
        .clock = skiff_psp_utc_ms,
        .clock_ctx = NULL,
        .lock = skiff_psp_mutex_lock,
        .unlock = skiff_psp_mutex_unlock,
        .log_lock = &platform->log_lock,
        .jobs_lock = &platform->jobs_lock,
        .jobs_save_lock = &platform->jobs_save_lock,
        .manifest_lock = &platform->manifest_lock,
    };
    return config;
}

/* ---- Starting ---- */

static skiff_err create_mutexes(skiff_psp_app *platform) {
    skiff_psp_mutex *const mutexes[] = {&platform->log_lock, &platform->jobs_lock,
                                        &platform->jobs_save_lock, &platform->manifest_lock,
                                        &platform->net_lock};
    static const char *const NAMES[] = {"skiff_log_lock", "skiff_jobs_lock", "skiff_jobs_save_lock",
                                        "skiff_manifest_lock", "skiff_net_lock"};
    for (size_t i = 0; i < sizeof mutexes / sizeof mutexes[0]; i++) {
        const skiff_err err = skiff_psp_mutex_create(mutexes[i], NAMES[i]);
        if (err != SKIFF_OK) {
            for (size_t j = 0; j < i; j++) {
                skiff_psp_mutex_destroy(mutexes[j]);
            }
            return err;
        }
    }
    platform->mutexes_created = 1;
    return SKIFF_OK;
}

skiff_err skiff_psp_app_start(skiff_psp_app *platform, const char *program_path,
                              skiff_psp_dialog *dialog) {
    platform->dialog = dialog;
    skiff_err err = skiff_psp_storage_create(&platform->storage);
    if (err == SKIFF_OK) {
        err = skiff_storage_roots_from_program(program_path, &platform->roots);
    }
    if (err == SKIFF_OK) {
        err = create_mutexes(platform);
    }
    if (err != SKIFF_OK) {
        return err;
    }
    platform->font = skiff_psp_ui_load_font();
    if (platform->font == NULL) {
        /* The firmware font is read whole into the heap: without it there is nothing to draw. */
        return SKIFF_ERR_NO_MEMORY;
    }
    skiff_psp_ui_start(&platform->ui, platform->font);
    platform->ui_started = 1;
    platform->style.ui = &platform->ui;
    platform->style.size = SKIFF_PSP_UI_TEXT_SIZE;
    skiff_ui_input_init(&platform->input, skiff_psp_ui_confirm_is_cross());
    skiff_ui_wake_init(&platform->wake, now_ms(NULL));
    skiff_psp_backlight_start(&platform->backlight);
    return SKIFF_OK;
}

static unsigned read_input(skiff_psp_app *platform) {
    SceCtrlData pad;
    memset(&pad, 0, sizeof pad);
    if (sceCtrlReadBufferPositive(&pad, 1) < 0) {
        pad.Buttons = 0;
    }
    unsigned buttons = pad.Buttons;
    const uint32_t off_ms = skiff_psp_backlight_off_ms(&platform->backlight);
    if (skiff_ui_wake_filter(&platform->wake, now_ms(NULL), off_ms, &buttons)) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                        "backlight: a press after %u s without one only lit the screen",
                        (unsigned)(off_ms / MS_PER_S));
    }
    return skiff_ui_input_update(&platform->input, buttons);
}

/* A change of the backlight-off time (skiff_psp_backlight_update() or _restore()), logged. */
static void log_backlight(skiff_psp_app *platform, int result) {
    if (result > 0) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                        "backlight: off after %d s (the player's: %d s)", platform->backlight.set_s,
                        platform->backlight.player_s);
    } else if (result < 0) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_WARN, SKIFF_APP_LOG_TAG,
                        "backlight: the firmware refused a new off time (0x%08x); left alone",
                        (unsigned)result);
    }
}

/* The system dialogs read the buttons themselves, past skiff_ui_wake_filter(): the press that lit
 * the screen would reach them. While one is asked for or open, the player's time stays. */
static int dialog_shown(const skiff_psp_app *platform, const skiff_app_view *view) {
    return view->dialog != SKIFF_APP_DIALOG_NONE ||
           (platform->dialog != NULL && platform->dialog->state == SKIFF_PSP_DIALOG_RUNNING);
}

/* ---- Drawing ---- */

static void view_row(void *ctx, size_t index, skiff_psp_ui_row *row) {
    const skiff_app_view *view = ctx;
    const size_t shown = index - view->list.first;
    if (shown >= view->row_count) {
        return;
    }
    row->label = view->rows[shown].label;
    row->detail = view->rows[shown].detail;
    row->dim = view->rows[shown].dim;
    row->attention = view->rows[shown].attention;
    row->gap_above = view->rows[shown].new_group ? BLOCK_GAP : 0;
}

/* The view's QR code in the body's top right corner, as large as SKIFF_APP_QR_WIDTH and the body's
 * height allow. */
static void draw_qr(const skiff_psp_ui *ui, const skiff_ui_qr *qr) {
    const int width = (int)SKIFF_APP_QR_WIDTH;
    const int height = SKIFF_PSP_UI_CONTENT_BOTTOM - SKIFF_PSP_UI_CONTENT_TOP - 2 * BLOCK_GAP;
    const int scale = skiff_ui_qr_scale(qr, width < height ? width : height);
    const int side = (qr->size + 2 * SKIFF_UI_QR_QUIET_ZONE) * scale;
    skiff_psp_ui_qr(ui, SKIFF_PSP_UI_SCREEN_WIDTH - SKIFF_PSP_UI_MARGIN - side,
                    SKIFF_PSP_UI_CONTENT_TOP + BLOCK_GAP, scale, qr);
}

static void draw_cover(const skiff_psp_ui *ui, const skiff_app_view *view) {
    const skiff_cover *cover = view->cover;
    const int compact = view->details_view == SKIFF_DETAILS_COMPACT;
    const int w = compact ? SKIFF_APP_COMPACT_WIDTH : SKIFF_COVER_WIDTH;
    const int h = compact ? SKIFF_APP_COMPACT_HEIGHT : SKIFF_COVER_HEIGHT;
    const int x = view->details_view == SKIFF_DETAILS_SHOWCASE
                      ? SKIFF_PSP_UI_SCREEN_WIDTH - SKIFF_PSP_UI_MARGIN - w
                      : SKIFF_PSP_UI_MARGIN;
    const int y = SKIFF_PSP_UI_CONTENT_TOP + BLOCK_GAP;
    skiff_psp_ui_rect(ui, x, y, w, h, 0xff29190cU);
    if (!cover || !cover->width || !cover->height) {
        skiff_psp_ui_rect(ui, x + 14, y + 16, 36, 3, 0xff3a83e8U);
        skiff_psp_ui_text(ui, x + 14, y + 48, 0.9f, SKIFF_PSP_UI_COLOUR_DIM_TEXT, "Skiff");
        return;
    }
    int cw = cover->width, ch = cover->height;
    if (cw > w || ch > h) {
        if (cw * h > ch * w) {
            ch = 1 + (ch * w - 1) / cw;
            cw = w;
        } else {
            cw = 1 + (cw * h - 1) / ch;
            ch = h;
        }
    }
    skiff_psp_ui_scaled(ui, x + (w - cw) / 2, y + (h - ch) / 2, cw, ch, cover);
}

/* Line index of a view with a scrolling window, at y: the rule across the empty line before the
 * window, and the arrows at the window's right edge beside its first line (more above) and its
 * last (more below). */
static void draw_scroll_marks(const skiff_psp_ui *ui, const skiff_app_view *view, size_t index,
                              int x, int y) {
    const int width = (int)view->scroll_width;
    if (index + 1 == view->scroll_line) {
        skiff_psp_ui_rect(ui, x, y + LINE_HEIGHT / 2, width, 1, SKIFF_PSP_UI_COLOUR_RULE);
    }
    const int mark_x = x + width - SKIFF_UI_SYMBOL_SIZE;
    if (index == view->scroll_line && view->more_above) {
        skiff_psp_ui_symbol(ui, SKIFF_UI_ACTION_UP, mark_x, y + LINE_BASELINE);
    }
    if (index + 1 == view->line_count && view->more_below) {
        skiff_psp_ui_symbol(ui, SKIFF_UI_ACTION_DOWN, mark_x, y + LINE_BASELINE);
    }
}

/* The view's lines from y down, each in its style and as high as the app laid it out, then its
 * progress bar: where they end. */
static int draw_details(const skiff_psp_ui *ui, const skiff_app_view *view, int y) {
    for (size_t i = 0; i < view->line_count; i++) {
        const int heading = view->line_styles[i] == SKIFF_APP_LINE_HEADING;
        int x = SKIFF_PSP_UI_MARGIN;
        int line_y = y;
        unsigned colour = SKIFF_PSP_UI_COLOUR_TEXT;
        if (view->styled_details) {
            const int classic = view->details_view == SKIFF_DETAILS_CLASSIC;
            const int compact = view->details_view == SKIFF_DETAILS_COMPACT;
            const int status = i >= view->status_start && i < view->status_end;
            if (classic || (compact && (i < view->status_start || !view->status_start))) {
                x += (compact ? SKIFF_APP_COMPACT_WIDTH : SKIFF_COVER_WIDTH) +
                     (int)SKIFF_APP_COVER_GAP;
            }
            if (status) {
                if (classic) {
                    line_y =
                        SKIFF_PSP_UI_CONTENT_BOTTOM - (int)(view->status_end - i) * LINE_HEIGHT;
                }
                const int width =
                    compact ? (int)SKIFF_APP_TEXT_WIDTH : (int)SKIFF_APP_COVER_TEXT_WIDTH;
                skiff_psp_ui_rect(ui, x, line_y, width, LINE_HEIGHT, 0xff483017U);
                skiff_psp_ui_rect(ui, x, line_y, 2, LINE_HEIGHT, 0xffdce450U);
                x += 6;
            } else if (!heading && i < view->status_start) {
                colour = SKIFF_PSP_UI_COLOUR_DIM_TEXT;
            }
        }
        skiff_psp_ui_text(ui, x, line_y + (heading ? HEADING_BASELINE : LINE_BASELINE),
                          heading ? HEADING_SIZE : SKIFF_PSP_UI_TEXT_SIZE, colour, view->lines[i]);
        if (view->has_scroll) {
            draw_scroll_marks(ui, view, i, x, y);
        }
        if (!(view->styled_details && view->details_view == SKIFF_DETAILS_CLASSIC &&
              i >= view->status_start && i < view->status_end)) {
            y += skiff_app_line_height(view, i);
        }
    }
    if (view->has_progress) {
        y += BLOCK_GAP;
        skiff_psp_ui_progress_bar(ui, SKIFF_PSP_UI_MARGIN, y,
                                  SKIFF_PSP_UI_SCREEN_WIDTH - 2 * SKIFF_PSP_UI_MARGIN,
                                  PROGRESS_HEIGHT, view->percent);
        y += PROGRESS_HEIGHT;
    }
    return y;
}

/* The view's tables from y down, each an empty line under what is above it: where they end. Cells
 * start at their column's x (body text is drawn at the measure's size, so its units are pixels). */
static int draw_tables(const skiff_psp_ui *ui, const skiff_app_view *view, int y) {
    for (size_t t = 0; t < view->table_count; t++) {
        const skiff_app_table *table = &view->tables[t];
        if (y > SKIFF_PSP_UI_CONTENT_TOP + BLOCK_GAP) {
            y += LINE_HEIGHT;
        }
        if (view->screen == SKIFF_APP_SCREEN_SAVE_CHOICE && t == 0 && table->row_count == 2 &&
            y <= 120) {
            for (int side = 0; side < 2; side++) {
                const skiff_app_table_row *copy = &table->rows[side];
                int x = 12 + side * 231;
                skiff_psp_ui_rect(ui, x, y, 224, 55, 0xff483017U);
                skiff_psp_ui_rect(ui, x, y, 224, 2, side ? 0xff3a83e8U : 0xffdce450U);
                skiff_psp_ui_text(ui, x + 7, y + 17, 0.68f, SKIFF_PSP_UI_COLOUR_TEXT,
                                  copy->cells[0]);
                skiff_psp_ui_text(ui, x + 7, y + 33, 0.6f, SKIFF_PSP_UI_COLOUR_TEXT,
                                  copy->cells[1]);
                skiff_psp_ui_text(ui, x + 134, y + 33, 0.6f, SKIFF_PSP_UI_COLOUR_TEXT,
                                  copy->cells[2]);
                skiff_psp_ui_text(ui, x + 7, y + 47, 0.55f, SKIFF_PSP_UI_COLOUR_DIM_TEXT,
                                  copy->cells[3]);
            }
            y += 55;
            continue;
        }
        for (size_t r = 0; r < table->row_count; r++) {
            const skiff_app_table_row *row = &table->rows[r];
            if (row->action != 0) {
                skiff_psp_ui_symbol(ui, row->action, SKIFF_PSP_UI_MARGIN, y + LINE_BASELINE);
            }
            for (size_t c = 0; c < SKIFF_APP_TABLE_COLUMNS; c++) {
                if (row->cells[c][0] == '\0') {
                    continue;
                }
                skiff_psp_ui_text(ui, SKIFF_PSP_UI_MARGIN + (int)table->column_x[c],
                                  y + LINE_BASELINE, SKIFF_PSP_UI_TEXT_SIZE,
                                  c >= table->dim_from ? SKIFF_PSP_UI_COLOUR_DIM_TEXT
                                                       : SKIFF_PSP_UI_COLOUR_TEXT,
                                  row->cells[c]);
            }
            y += LINE_HEIGHT;
        }
    }
    return y;
}

void skiff_psp_draw_view(const skiff_psp_app *platform, const skiff_app_view *view) {
    const skiff_psp_ui *ui = &platform->ui;
    skiff_psp_background(ui, view);
    skiff_psp_ui_header(ui, view->title, view->status[0] != '\0' ? view->status : NULL);
    if (view->qr != NULL) {
        draw_qr(ui, view->qr);
    }
    if (view->has_cover_box) {
        draw_cover(ui, view);
    }
    const int top = SKIFF_PSP_UI_CONTENT_TOP + BLOCK_GAP;
    if (view->has_transfer) {
        skiff_psp_ui_progress_bar(ui, 345, 20, 123, 2, view->transfer);
    }
    if (view->screen == SKIFF_APP_SCREEN_QUEUE && view->row_count && view->selection[0]) {
        skiff_psp_ui_rect(ui, 8, 28, 464, 84, 0xff483017U);
        skiff_psp_ui_rect(ui, 8, 28, 3, 84, 0xffdce450U);
        if (view->cover) {
            int w = view->cover->width, h = view->cover->height;
            int edge = w > h ? w : h;
            skiff_psp_ui_scaled(ui, 15, 30, 1 + 18 * w / edge, 1 + 18 * h / edge, view->cover);
        }
        skiff_psp_ui_text(ui, view->cover ? 40 : 16, 46, 0.75f, SKIFF_PSP_UI_COLOUR_TEXT,
                          view->selection);
        skiff_psp_ui_text(ui, 344, 46, 0.56f, SKIFF_PSP_UI_COLOUR_DIM_TEXT, view->facts);
        (void)draw_details(ui, view, 51);
        skiff_psp_ui_rows(ui, &view->list, 118, view_row, (void *)view);
    } else if (view->screen == SKIFF_APP_SCREEN_SETTINGS && view->row_count &&
               view->rows[0].badge[0] && view->line_count <= 4) {
        int base = draw_details(ui, view, top) + 5;
        for (size_t i = 0; i < view->row_count; i++) {
            const skiff_app_row *r = &view->rows[i];
            int y = base + (int)i * 15;
            if (i == view->list.selected) {
                skiff_psp_ui_rect(ui, 108, y, 360, 15, SKIFF_PSP_UI_COLOUR_SELECTION);
                skiff_psp_ui_rect(ui, 108, y, 3, 15, 0xffdce450U);
            }
            skiff_psp_ui_text(ui, 12, y + 12, 0.55f, 0xffdce450U, r->badge);
            skiff_psp_ui_text(ui, 117, y + 12, 0.59f,
                              r->dim ? SKIFF_PSP_UI_COLOUR_DIM_TEXT : SKIFF_PSP_UI_COLOUR_TEXT,
                              r->label);
            if (r->detail[0]) {
                skiff_psp_ui_text(ui, 337, y + 12, 0.57f, SKIFF_PSP_UI_COLOUR_ATTENTION, r->detail);
            }
        }
    } else if (view->screen == SKIFF_APP_SCREEN_SERVER ||
               view->screen == SKIFF_APP_SCREEN_STARTING ||
               view->screen == SKIFF_APP_SCREEN_CONNECTING) {
        skiff_psp_ui_text(ui, 12, 79, 1.35f, SKIFF_PSP_UI_COLOUR_TEXT, "Skiff");
        skiff_psp_ui_rect(ui, 12, 90, 35, 3, 0xff3a83e8U);
        (void)draw_details(ui, view, 108);
    } else if (view->layout != SKIFF_LAYOUT_DEFAULT &&
               (view->row_count || view->layout == SKIFF_LAYOUT_HOME)) {
        skiff_psp_shelf(ui, view);
    } else if (view->screen == SKIFF_APP_SCREEN_CONFIRM ||
               view->screen == SKIFF_APP_SCREEN_MESSAGE) {
        int height = skiff_app_lines_height(view);
        int y = height < 170 ? 130 - height / 2 : top;
        skiff_psp_ui_rect(ui, 6, y - 4, 468, height + 8, 0xff423018U);
        skiff_psp_ui_rect(ui, 6, y - 4, 3, height + 8,
                          view->screen == SKIFF_APP_SCREEN_CONFIRM ? SKIFF_PSP_UI_COLOUR_ATTENTION
                                                                   : 0xff8583ffU);
        (void)draw_details(ui, view, y);
    } else if (view->lines_below) {
        if (view->has_list) {
            skiff_psp_ui_rows(ui, &view->list, top, view_row, (void *)view);
        }
        const int height =
            skiff_app_lines_height(view) + (view->has_progress ? BLOCK_GAP + PROGRESS_HEIGHT : 0);
        (void)draw_details(ui, view, SKIFF_PSP_UI_CONTENT_BOTTOM - height);
    } else {
        int y = draw_tables(ui, view, draw_details(ui, view, top));
        if (view->has_list) {
            if (view->line_count > 0 || view->has_progress) {
                y += BLOCK_GAP;
            }
            skiff_psp_ui_rows(ui, &view->list, y, view_row, (void *)view);
        }
    }
    if (view->save_wait) {
        skiff_psp_ui_backdrop(ui);
        skiff_psp_ui_rect(ui, 86, 112, 308, 48, 0xff423018U);
        skiff_psp_ui_rect(ui, 86, 112, 3, 48, 0xffdce450U);
        skiff_psp_ui_text(ui, 104, 142, 0.8f, SKIFF_PSP_UI_COLOUR_TEXT, view->save_wait);
    }
    skiff_psp_ui_hint hints[SKIFF_APP_HINTS_MAX];
    for (size_t i = 0; i < view->hint_count; i++) {
        hints[i].action = view->hints[i].action;
        hints[i].label = view->hints[i].label;
    }
    skiff_psp_ui_footer(ui, hints, view->hint_count, view->screen == SKIFF_APP_SCREEN_DETAILS,
                        view->styled_details);
    if (view->menu_count) {
        skiff_psp_menu(ui, view);
    }
}

/* ---- System dialogs ---- */

static void dialog_ended(skiff_psp_app *platform, skiff_psp_dialog_state state) {
    skiff_psp_dialog *dialog = platform->dialog;
    /* The connection the picker joined is read while the worker cannot touch the network. A stuck
     * picker may still use the network: the lock then stays held until the process exits. */
    if (dialog->kind == SKIFF_PSP_DIALOG_NETWORK && state != SKIFF_PSP_DIALOG_STUCK) {
        platform->picked_error =
            state == SKIFF_PSP_DIALOG_ACCEPTED
                ? skiff_psp_net_connected_profile(&platform->net, &platform->picked_profile)
                : SKIFF_ERR_NET_UNAVAILABLE;
        if (platform->picked_error == SKIFF_OK) {
            platform->net.joined_suspends = platform->join_suspends;
            platform->net_failed = 0;
        }
        give_network(platform);
    }
    if (state == SKIFF_PSP_DIALOG_STUCK) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                        "dialog %d would not close: %s 0x%08X", (int)dialog->kind,
                        dialog->failed_call != NULL ? dialog->failed_call : "-",
                        (unsigned)dialog->sce_result);
        platform->dialog_stuck = 1;
        return;
    }
    if (state == SKIFF_PSP_DIALOG_FAILED) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                        "dialog %d failed: %s 0x%08X", (int)dialog->kind,
                        dialog->failed_call != NULL ? dialog->failed_call : "-",
                        (unsigned)dialog->sce_result);
    }
    static char text[SKIFF_PSP_DIALOG_TEXT_UTF8_MAX];
    text[0] = '\0';
    skiff_app_dialog_result result = SKIFF_APP_DIALOG_FAILED;
    if (state == SKIFF_PSP_DIALOG_ACCEPTED) {
        result = SKIFF_APP_DIALOG_ACCEPTED;
        if (dialog->kind == SKIFF_PSP_DIALOG_KEYBOARD &&
            skiff_psp_dialog_text(dialog, text, sizeof text) != SKIFF_OK) {
            result = SKIFF_APP_DIALOG_FAILED;
        }
    } else if (state == SKIFF_PSP_DIALOG_CANCELLED) {
        result = SKIFF_APP_DIALOG_CANCELLED;
    }
    skiff_app_dialog_done(platform->app, result, text);
}

/* Opens the dialog the view asks for, if it is not open yet: 1 when one is running. */
static int open_dialog(skiff_psp_app *platform, const skiff_app_view *view) {
    skiff_psp_dialog *dialog = platform->dialog;
    if (dialog->state == SKIFF_PSP_DIALOG_RUNNING) {
        return 1;
    }
    if (view->dialog == SKIFF_APP_DIALOG_NONE) {
        return 0;
    }
    skiff_err err = SKIFF_OK;
    if (view->dialog == SKIFF_APP_DIALOG_KEYBOARD) {
        err = skiff_psp_dialog_start_keyboard(dialog, view->dialog_title, view->dialog_text,
                                              SKIFF_PSP_DIALOG_TEXT_MAX);
    } else {
        /* The picker joins with the network modules: the worker must not rejoin meanwhile.
         * While it does, the picker waits for the next frame. */
        if (!try_take_network(platform)) {
            return 0;
        }
        err = load_network(platform);
        if (err == SKIFF_OK) {
            /* The picker refuses to open over a connection the access point still reads as joined
             * (0x80110405 after a router dropped an idle PSP): it joins afresh anyway. */
            (void)skiff_psp_net_disconnect(&platform->net, SKIFF_PSP_APP_DROP_TIMEOUT_US);
            platform->join_suspends = skiff_psp_power_events_now().suspends;
            err = skiff_psp_dialog_start_network(dialog);
        }
        if (err != SKIFF_OK) {
            give_network(platform);
        }
    }
    if (err != SKIFF_OK) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                        "dialog %d did not open: %s (%d)", (int)view->dialog, skiff_err_name(err),
                        (int)err);
        skiff_app_dialog_done(platform->app, SKIFF_APP_DIALOG_FAILED, NULL);
        return 0;
    }
    return 1;
}

int skiff_psp_redraw(skiff_psp_app *platform, const skiff_app_view *view) {
    const int resumes = skiff_psp_power_events_now().resumes;
    const int woke = resumes != platform->drawn_resumes;
    platform->drawn_resumes = resumes;
    return woke || view->redraw || dialog_shown(platform, view);
}

static void draw_frame(skiff_psp_app *platform, const skiff_app_view *view) {
    if (!skiff_psp_redraw(platform, view)) {
        const long long before = sceKernelGetSystemTimeWide();
        skiff_psp_ui_wait();
        platform->stats.present_us = sceKernelGetSystemTimeWide() - before;
        return;
    }
    const int dialog_open = open_dialog(platform, view);
    skiff_psp_ui_begin_frame(&platform->ui);
    skiff_psp_draw_view(platform, view);
    if (dialog_open) {
        skiff_psp_ui_backdrop(&platform->ui);
    }
    skiff_psp_ui_end_frame(&platform->ui);
    if (dialog_open) {
        const skiff_psp_dialog_state state = skiff_psp_dialog_update(platform->dialog);
        if (state != SKIFF_PSP_DIALOG_RUNNING) {
            dialog_ended(platform, state);
        }
    }
    const long long drawn = sceKernelGetSystemTimeWide();
    skiff_psp_ui_present(&platform->ui);
    platform->stats.present_us = sceKernelGetSystemTimeWide() - drawn;
}

static const skiff_app_view *step(skiff_psp_app *platform, int scripted, unsigned actions) {
    skiff_psp_app_stats *stats = &platform->stats;
    const skiff_app_screen screen = skiff_app_view_now(platform->app)->screen;
    const long long started = sceKernelGetSystemTimeWide();
    if (!scripted) {
        actions = read_input(platform);
    }
    const long long read = sceKernelGetSystemTimeWide();
    skiff_app_update(platform->app, actions);
    const skiff_app_view *view = skiff_app_view_now(platform->app);
    const int downloading = skiff_app_downloading(platform->app) && !dialog_shown(platform, view);
    log_backlight(platform, skiff_psp_backlight_update(&platform->backlight, downloading));
    const long long updated = sceKernelGetSystemTimeWide();
    draw_frame(platform, view);
    stats->input_us = read - started;
    stats->update_us = updated - read;
    stats->draw_us = sceKernelGetSystemTimeWide() - updated - stats->present_us;
    count_frame(platform, screen, actions);
    return view;
}

const skiff_app_view *skiff_psp_app_step(skiff_psp_app *platform) { return step(platform, 0, 0); }

void skiff_psp_app_scripted_step(skiff_psp_app *platform, unsigned actions) {
    (void)step(platform, 1, actions);
}

void skiff_psp_app_close_dialog(skiff_psp_app *platform) {
    skiff_psp_dialog *dialog = platform->dialog;
    if (dialog == NULL || dialog->state != SKIFF_PSP_DIALOG_RUNNING) {
        return;
    }
    skiff_psp_dialog_close(dialog);
    const skiff_app_view *view = skiff_app_view_now(platform->app);
    while (dialog->state == SKIFF_PSP_DIALOG_RUNNING) {
        skiff_psp_ui_begin_frame(&platform->ui);
        if (view != NULL) {
            skiff_psp_draw_view(platform, view);
        }
        skiff_psp_ui_backdrop(&platform->ui);
        skiff_psp_ui_end_frame(&platform->ui);
        const skiff_psp_dialog_state state = skiff_psp_dialog_update(dialog);
        skiff_psp_ui_present(&platform->ui);
        if (state != SKIFF_PSP_DIALOG_RUNNING) {
            dialog_ended(platform, state);
        }
    }
}

/* ---- Ending ---- */

int skiff_psp_app_finish(skiff_psp_app *platform) {
    log_backlight(platform, skiff_psp_backlight_restore(&platform->backlight));
    skiff_psp_app_close_dialog(platform);
    if (platform->dialog_stuck) {
        return 0;
    }
    if (skiff_psp_worker_stop(&platform->worker, SKIFF_PSP_WORKER_STOP_TIMEOUT_US) != SKIFF_OK) {
        skiff_log_write(skiff_app_log(platform->app), SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                        "quit: the worker did not stop; the exit releases the rest");
        skiff_log_flush(skiff_app_log(platform->app));
        return 0;
    }
    /* A request still running uses the app's client and call: they stay to the process exit. */
    if (skiff_psp_caller_stop(&platform->caller, SKIFF_PSP_CALLER_STOP_TIMEOUT_US) != SKIFF_OK) {
        skiff_log_flush(skiff_app_log(platform->app));
        return 0;
    }
    skiff_app_destroy(platform->app);
    platform->app = NULL;
    int released = 1;
    if (platform->net.stage != SKIFF_PSP_NET_NONE) {
        /* Tearing the modules down under a live connection can hang the PSP: only after a
         * disconnect that succeeded (which also abandons a pending join). */
        released = skiff_psp_net_disconnect(&platform->net, SKIFF_PSP_APP_DISCONNECT_TIMEOUT_US) ==
                       SKIFF_OK &&
                   skiff_psp_net_unload(&platform->net) == SKIFF_OK;
    }
    give_network(platform);
    if (platform->tls_started) {
        skiff_net_global_cleanup();
    }
    if (platform->mutexes_created && released) {
        skiff_psp_mutex_destroy(&platform->log_lock);
        skiff_psp_mutex_destroy(&platform->jobs_lock);
        skiff_psp_mutex_destroy(&platform->jobs_save_lock);
        skiff_psp_mutex_destroy(&platform->manifest_lock);
        skiff_psp_mutex_destroy(&platform->net_lock);
    }
    if (platform->ui_started) {
        skiff_psp_ui_stop(&platform->ui);
    }
    skiff_psp_ui_unload_font(platform->font);
    skiff_storage_destroy(platform->storage);
    return released;
}
