#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"

/* ---- The page cache ---- */

void app_scope(skiff_app *app) {
    app_call *call = &app->call;
    call->system_count = 0;
    call->speculative = 0;
    call->refresh = 0;
    call->platform_id = app->platform.id;
    if (app->browser.mixed) {
        call->platform_id = 0;
        for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
            if (app->platforms[i].id) {
                call->systems[call->system_count++] = app->platforms[i].id;
            }
        }
    }
}
static int in_listed_games(const skiff_app *app, const app_page *page) {
    skiff_romm_list_filter filter;
    uint64_t collection;
    app_current_list(app, &filter, &collection);
    return page->valid && page->filter == filter && page->collection_id == collection &&
           page->platform_id == (app->browser.mixed ? 0 : app->platform.id);
}
static int same_page(const skiff_app *app, const app_page *page, uint64_t index) {
    return page->index == index && in_listed_games(app, page);
}
const app_page *app_visible_page(const skiff_app *app, size_t index) {
    for (size_t i = 0; i < SKIFF_APP_CACHED_PAGES; i++) {
        if (same_page(app, &app->pages[i], index / SKIFF_ROMM_PAGE_SIZE)) {
            return &app->pages[i];
        }
    }
    return NULL;
}
static app_page *cached_page(skiff_app *app, uint64_t index) {
    for (size_t i = 0; i < SKIFF_APP_CACHED_PAGES; i++) {
        if (same_page(app, &app->pages[i], index)) {
            app->pages[i].used = ++app->page_clock;
            return &app->pages[i];
        }
    }
    return NULL;
}

/* The list's first page as RomM has it now, against the one kept: 0 when it holds other games, or
 * the list is longer or shorter. */
static int first_page_unchanged(skiff_app *app, const skiff_romm_rom_page *now) {
    const app_page *kept = cached_page(app, 0);
    if (kept == NULL || kept->page.total != now->total || kept->page.count != now->count) {
        return 0;
    }
    for (size_t i = 0; i < now->count; i++) {
        if (kept->page.items[i].id != now->items[i].id) {
            return 0;
        }
    }
    return 1;
}

/* Every page kept of the list goes: its games may have moved between them. */
static void forget_listed_pages(skiff_app *app) {
    for (size_t i = 0; i < SKIFF_APP_CACHED_PAGES; i++) {
        if (in_listed_games(app, &app->pages[i])) {
            app->pages[i].valid = 0;
        }
    }
}

static app_page *page_to_replace(skiff_app *app) {
    app_page *oldest = &app->pages[0];
    for (size_t i = 0; i < SKIFF_APP_CACHED_PAGES; i++) {
        if (!app->pages[i].valid) {
            return &app->pages[i];
        }
        if (app->pages[i].used < oldest->used) {
            oldest = &app->pages[i];
        }
    }
    return oldest;
}

const char *app_rom_name(const skiff_romm_rom_summary *rom) {
    return rom->name[0] != '\0' ? rom->name : rom->fs_name;
}

static void fit_page(const skiff_app *app, app_page *page) {
    for (size_t i = 0; i < page->page.count; i++) {
        app_fit(app, app_rom_name(&page->page.items[i]), SKIFF_APP_LABEL_WIDTH, page->labels[i],
                sizeof page->labels[i]);
    }
}

/* The ROM at index of the library, or NULL when its page is not loaded. */
static const skiff_romm_rom_summary *rom_at(skiff_app *app, size_t index, const char **label) {
    app_page *page = cached_page(app, index / SKIFF_ROMM_PAGE_SIZE);
    const size_t at = index % SKIFF_ROMM_PAGE_SIZE;
    if (page == NULL || at >= page->page.count) {
        return NULL;
    }
    if (label != NULL) {
        *label = page->labels[at];
    }
    return &page->page.items[at];
}

void app_current_list(const skiff_app *app, skiff_romm_list_filter *filter,
                      uint64_t *collection_id) {
    *collection_id = 0;
    switch (app->source) {
    case SOURCE_FAVOURITES:
        *filter = SKIFF_ROMM_LIST_FAVOURITES;
        return;
    case SOURCE_COLLECTIONS:
        *filter =
            app->collection.smart ? SKIFF_ROMM_LIST_SMART_COLLECTION : SKIFF_ROMM_LIST_COLLECTION;
        *collection_id = app->collection.id;
        return;
    case SOURCE_ALL:
        break;
    }
    *filter = SKIFF_ROMM_LIST_ALL;
}

int app_games_listed(const skiff_app *app) {
    return app->source != SOURCE_COLLECTIONS || app->collection_open;
}

void app_list_name(skiff_romm_list_filter filter, uint64_t collection_id, char *out, size_t size) {
    switch (filter) {
    case SKIFF_ROMM_LIST_FAVOURITES:
        snprintf(out, size, "favourites");
        return;
    case SKIFF_ROMM_LIST_COLLECTION:
    case SKIFF_ROMM_LIST_SMART_COLLECTION:
        snprintf(out, size, "%scollection %llu",
                 filter == SKIFF_ROMM_LIST_SMART_COLLECTION ? "smart " : "",
                 (unsigned long long)collection_id);
        return;
    case SKIFF_ROMM_LIST_WITH_SAVES:
        snprintf(out, size, "games with saves");
        return;
    case SKIFF_ROMM_LIST_ALL:
        break;
    }
    snprintf(out, size, "every game");
}

/* The running or finished call lists the games the library lists now. */
static int call_for_listed_games(const skiff_app *app) {
    skiff_romm_list_filter filter = SKIFF_ROMM_LIST_ALL;
    uint64_t collection_id = 0;
    app_current_list(app, &filter, &collection_id);
    return app_games_listed(app) &&
           app->call.platform_id == (app->browser.mixed ? 0 : app->platform.id) &&
           app->call.filter == filter && app->call.collection_id == collection_id;
}

/* The page is on its way: a call for it runs, and its result will be kept. */
static int page_loading(const skiff_app *app, uint64_t index) {
    return app->call.kind == CALL_PAGE && !app->call.abandoned && app->call.page_index == index &&
           call_for_listed_games(app);
}

/* Asks for the first page, or the page of a row on screen that is not loaded, unless it is on its
 * way; 0 when every row is loaded (or the library lists no games: the collections). */
static int request_missing_page(skiff_app *app) {
    if (app->browser.installed || (app->browser.home && app->browser.shelf == SYSTEMS) ||
        app->browser.shelf_error || !app->has_platform || !app_games_listed(app)) {
        return 0;
    }
    if (!app->total_known) {
        if (!page_loading(app, 0)) {
            app->request = REQUEST_PAGE;
            app->request_page = 0;
        }
        return 1;
    }
    /* Resolve the centre before adjacent rows at a page boundary. */
    for (size_t i = 0; i <= app->library.rows && app->library.count; i++) {
        const size_t index = i == 0 ? app->library.selected : app->library.first + i - 1;
        if (index >= app->library.count) {
            break;
        }
        const uint64_t page = index / SKIFF_ROMM_PAGE_SIZE;
        if (cached_page(app, page) == NULL) {
            if (!page_loading(app, page)) {
                app->request = REQUEST_PAGE;
                app->request_page = page;
                app->dirty = 1;
            }
            return 1;
        }
    }
    return 0;
}

void app_library_open(skiff_app *app) {
    if (!app->config.classic_navigation && !app->browser.started) {
        app->browser.started = 1;
        app_home(app, RECENT);
        return;
    }
    app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
    if (app->has_platform && !app_games_listed(app)) {
        app_collections_request(app);
    }
    (void)request_missing_page(app);
}

void app_library_refresh_markers(skiff_app *app) { app->dirty = 1; }

void app_page_done(skiff_app *app) {
    const app_call *call = &app->call;
    const skiff_err err = call->err;
    char list[APP_LIST_NAME_MAX];
    app_list_name(call->filter, call->collection_id, list, sizeof list);
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_DEBUG : SKIFF_LOG_ERROR,
                    SKIFF_APP_LOG_TAG, "page %llu of %s: %zu of %llu: %s (%d)",
                    (unsigned long long)call->page_index, list,
                    err == SKIFF_OK ? call->page.count : 0,
                    (unsigned long long)(err == SKIFF_OK ? call->page.total : 0),
                    skiff_err_name(err), (int)err);
    /* A page of the list the player switched away from: dropped, the other list loads next. */
    if (!call_for_listed_games(app)) {
        app_network_failed(app, err);
        return;
    }
    if (call->page_index == 0) {
        app->browser.refresh = 0;
    }
    if (err != SKIFF_OK && call->refresh) {
        return; /* The list kept stays on screen. */
    }
    if (err != SKIFF_OK && call->speculative) {
        app->browser.missed = 1;
        app->browser.missed_page = call->page_index;
        return;
    }
    if (err != SKIFF_OK && app->browser.home) {
        app->browser.shelf_error = err;
        app_network_failed(app, err);
        return;
    }
    if (err != SKIFF_OK) {
        app_network_failed(app, err);
        app->failed_page = call->page_index;
        if (app_rejoin_and_retry(app, err, REQUEST_PAGE)) {
            return;
        }
        app->failed_request = REQUEST_PAGE;
        const int network = app_is_network_error(err);
        app_show_error(app, err, NULL, MESSAGE_RETRY_REQUEST,
                       network ? MESSAGE_PICK_NETWORK : MESSAGE_SETTINGS,
                       network ? SKIFF_TEXT_CHOOSE_NETWORK : SKIFF_TEXT_SETTINGS,
                       SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    app->network_retried = 0;
    if (!app->total_known || (call->refresh && !first_page_unchanged(app, &call->page))) {
        forget_listed_pages(app);
    }
    app_page *page = cached_page(app, call->page_index);
    if (!page) {
        page = page_to_replace(app);
    }
    memset(page, 0, sizeof *page);
    page->page = call->page;
    page->valid = 1;
    page->platform_id = call->platform_id;
    page->filter = call->filter;
    page->collection_id = call->collection_id;
    page->index = call->page_index;
    page->used = ++app->page_clock;
    fit_page(app, page);
    /* Fill old records from the page already in hand. The next normal manifest
     * save persists this metadata without a write on the display thread. */
    if (app->manifest && !app->config.classic_navigation) {
        app_lock_manifest(app);
        for (size_t i = 0; i < app->manifest->count; i++) {
            skiff_install_record *r = &app->manifest->records[i];
            for (size_t j = 0; j < page->page.count; j++) {
                const skiff_romm_rom_summary *rom = &page->page.items[j];
                if (r->rom_id != rom->id || strcmp(r->file_name, rom->fs_name) != 0) {
                    continue;
                }
                if (!r->title[0] && strlen(rom->name) < sizeof r->title) {
                    memcpy(r->title, rom->name, strlen(rom->name) + 1);
                }
                const char *path = page->page.covers[j];
                if (path[0] && strlen(path) < sizeof r->cover) {
                    memcpy(r->cover, path, strlen(path) + 1);
                }
                for (int k = 0; k < APP_PLATFORM_COUNT; k++) {
                    if (app->platforms[k].id == rom->platform_id) {
                        snprintf(r->system, sizeof r->system, "%s", app_platform_slug(k));
                    }
                }
                break;
            }
        }
        app_unlock_manifest(app);
    }
    if (call->speculative && !call->refresh) {
        return;
    }
    /* The library may have grown or shrunk since the first page. */
    app->total = page->page.total;
    if (!app->total_known) {
        app->total_known = 1;
        skiff_ui_list_init(&app->library, (size_t)app->total, APP_LIBRARY_ROWS);
        if (!app->config.classic_navigation) {
            skiff_ui_list_select(&app->library, app->browser.resume);
            app_browser_lists(app);
        }
    } else {
        skiff_ui_list_set_count(&app->library, (size_t)app->total);
        if (!app->config.classic_navigation) {
            app_browser_lists(app);
        }
    }
}

void app_rom_done(skiff_app *app) {
    /* The call's copy: a failed request empties it, and a retry still needs the ROM's id. */
    const skiff_romm_rom *fetched = &app->call.rom;
    skiff_err err = app->call.err;
    if (err == SKIFF_OK && !app->config.classic_navigation &&
        (app->rom.summary.platform_id != fetched->summary.platform_id ||
         !app_installer_for(app, fetched->summary.platform_id))) {
        err = SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_DEBUG : SKIFF_LOG_ERROR,
                    SKIFF_APP_LOG_TAG, "ROM %llu: %zu file(s): %s (%d)",
                    (unsigned long long)app->call.rom_id, err == SKIFF_OK ? fetched->file_count : 0,
                    skiff_err_name(err), (int)err);
    if (err != SKIFF_OK) {
        if (app->browser.installed) {
            app->browser.local_detail = 1;
            app_network_failed(app, err);
            return;
        }
        app->has_rom = 0;
        app_network_failed(app, err);
        if (app_rejoin_and_retry(app, err, REQUEST_ROM)) {
            return;
        }
        app->failed_request = REQUEST_ROM;
        app_show_error(app, err, NULL, MESSAGE_RETRY_REQUEST, MESSAGE_BACK, SKIFF_TEXT_BACK,
                       SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    app->network_retried = 0;
    app->rom = *fetched;
    app->has_rom = 1;
    if (!app->config.classic_navigation) {
        app->installer = app_installer_for(app, fetched->summary.platform_id);
    }
    (void)app_art_find(app, app->rom.summary.id, app->rom.cover_path);
    app_details_forget_description(app);
    app_saves_rom_loaded(app);
    /* The cover after the details: they decide whether the game downloads, it is decoration. */
    if (app->rom.cover_path[0] != '\0' && !app_cover_shown(app)) {
        app->request = REQUEST_COVER;
    }
}

/* The key of the details screen's ROM's cover, from the server it is browsed on. */
static skiff_cover_key art_key(const skiff_app *app, uint64_t id, const char *path) {
    if (app->romm.base_url[0]) {
        return skiff_cover_key_of(app->romm.base_url, id, path);
    }
    char base[SKIFF_CONFIG_URL_MAX];
    snprintf(base, sizeof base, "%s", app->settings.server_url);
    size_t n = strlen(base);
    while (n && base[n - 1] == '/') {
        base[--n] = 0;
    }
    return skiff_cover_key_of(base, id, path);
}

static skiff_cover_key current_cover_key(const skiff_app *app) {
    return art_key(app, app->rom.summary.id, app->rom.cover_path);
}

static int same_cover(const skiff_cover_key *a, const skiff_cover_key *b) {
    return a->rom_id == b->rom_id && a->server == b->server && a->cover_path == b->cover_path;
}

int app_cover_shown(const skiff_app *app) {
    if (!app->has_cover || app->rom.cover_path[0] == '\0') {
        return 0;
    }
    const skiff_cover_key key = current_cover_key(app);
    return same_cover(&key, &app->cover_key);
}

void app_art_init(skiff_app *app) {
    app_browser *b = &app->browser;
    app->cover_spare = aligned_alloc(SKIFF_COVER_ALIGNMENT, sizeof(skiff_cover));
    if (!app->cover_spare) {
        return;
    }
    for (size_t i = 0; i < APP_ART_SLOTS; i++) {
        b->art[i].image = aligned_alloc(SKIFF_COVER_ALIGNMENT, sizeof(skiff_cover));
        if (!b->art[i].image) {
            break;
        }
        b->slots++;
    }
}
void app_art_free(skiff_app *app) {
    for (size_t i = 0; i < app->browser.slots; i++) {
        free(app->browser.art[i].image);
    }
    free(app->cover_spare);
}
void app_art_clear(skiff_app *app) {
    app->has_cover = 0;
    app->cover = NULL;
    for (size_t i = 0; i < app->browser.slots; i++) {
        app->browser.art[i].used = 0;
    }
    memset(app->browser.failed, 0, sizeof app->browser.failed);
}
const app_art *app_art_find(skiff_app *app, uint64_t id, const char *path) {
    if (!path || !*path) {
        return NULL;
    }
    skiff_cover_key key = art_key(app, id, path);
    for (size_t i = 0; i < app->browser.slots; i++) {
        app_art *a = &app->browser.art[i];
        if (a->used && same_cover(&a->key, &key)) {
            a->used = ++app->browser.clock;
            if (id == app->rom.summary.id && !strcmp(path, app->rom.cover_path)) {
                app->cover = a->image;
                app->cover_key = key;
                app->has_cover = 1;
            }
            return a;
        }
    }
    return NULL;
}
void app_art_load(skiff_app *app, uint64_t id, const char *path, int cache_only) {
    if (!app->browser.slots || !path || !*path || app_call_busy(app) ||
        app_art_find(app, id, path)) {
        return;
    }
    app_call *call = &app->call;
    call->cover_key = art_key(app, id, path);
    call->speculative = app->screen != SKIFF_APP_SCREEN_DETAILS;
    if (call->speculative) {
        for (size_t i = 0; i < APP_ART_SLOTS; i++) {
            if ((cache_only || !app->browser.local_failure[i]) &&
                same_cover(&call->cover_key, &app->browser.failed[i])) {
                return;
            }
        }
    }
    call->cache_only = cache_only;
    call->rom_id = id;
    snprintf(call->cover_path, sizeof call->cover_path, "%s", path);
    call->storage = app->config.storage;
    call->roots = app->config.roots;
    call->now_ms = app->env.now_ms;
    call->clock_ctx = app->env.ctx;
    call->app = app;
    call->cover = app->cover_spare;
    call->cover_cached = 0;
    call->cover_bytes = 0;
    call->cover_fetch_ms = 0;
    call->cover_decode_ms = 0;
    call->cover_cache_err = SKIFF_OK;
    call->cover_store_err = SKIFF_OK;
    app_call_start(app, CALL_COVER);
}

void app_cover_done(skiff_app *app) {
    const app_call *call = &app->call;
    const skiff_err err = call->err;
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_DEBUG : SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG,
                    "cover: ROM %llu %s, %zu bytes, %ux%u, fetch %lld ms, decode %lld ms, cache "
                    "%s, store %s: %s (%d)",
                    (unsigned long long)call->rom_id, call->cover_cached ? "cached" : "from RomM",
                    call->cover_bytes, err == SKIFF_OK ? call->cover->width : 0U,
                    err == SKIFF_OK ? call->cover->height : 0U, (long long)call->cover_fetch_ms,
                    (long long)call->cover_decode_ms, skiff_err_name(call->cover_cache_err),
                    skiff_err_name(call->cover_store_err), skiff_err_name(err), (int)err);
    app_browser *b = &app->browser;
    if (err != SKIFF_OK) {
        /* No GE work is in flight between frames. Give the allocator spare
         * textures back after a failed decode and keep the text UI usable. */
        if (err == SKIFF_ERR_NO_MEMORY && b->slots) {
            size_t keep = b->slots / 2;
            while (b->slots > keep) {
                app_art *unused = &b->art[--b->slots];
                if (unused->image == app->cover) {
                    app->cover = NULL;
                    app->has_cover = 0;
                }
                free(unused->image);
                memset(unused, 0, sizeof *unused);
            }
        }
        size_t failure = b->fail_next++ % APP_ART_SLOTS;
        b->failed[failure] = call->cover_key;
        b->local_failure[failure] = call->cache_only;
        if (!call->speculative) {
            app_network_failed(app, err);
        }
        return;
    }
    /* It loads now: once its slot is reused, browsing may read it from the Memory Stick again. */
    for (size_t i = 0; i < APP_ART_SLOTS; i++) {
        if (same_cover(&b->failed[i], &call->cover_key)) {
            memset(&b->failed[i], 0, sizeof b->failed[i]);
        }
    }
    app_art *slot = &b->art[0];
    for (size_t i = 1; i < b->slots; i++) {
        if (b->art[i].used < slot->used) {
            slot = &b->art[i];
        }
    }
    if (app->cover == slot->image) {
        app->has_cover = 0;
    }
    b->evictions += (slot->used != 0);
    b->disk_hits += (call->cover_cached != 0);
    b->loads++;
    if (b->loads % 16 == 0) {
        skiff_log_write(app->log, SKIFF_LOG_DEBUG, SKIFF_APP_LOG_TAG,
                        "artwork: %u loads, %u disk hits, %u evictions, %zu slots", b->loads,
                        b->disk_hits, b->evictions, b->slots);
    }
    app->cover_spare = slot->image;
    slot->image = call->cover;
    slot->key = call->cover_key;
    slot->used = ++b->clock;
    unsigned red = 0, green = 0, blue = 0;
    for (unsigned i = 0; i < 16; i++) {
        unsigned x = slot->image->width * (i % 4) / 4, y = slot->image->height * (i / 4) / 4;
        unsigned pixel = slot->image->pixels[y * SKIFF_COVER_WIDTH + x];
        red += (pixel & 31U) * 8;
        green += ((pixel >> 5) & 63U) * 4;
        blue += (pixel >> 11) * 8;
    }
    slot->tint = 0xff000000U | (blue / 16 << 16) | (green / 16 << 8) | (red / 16);
    (void)app_art_find(app, call->rom_id, call->cover_path);
}
void app_refresh_list(skiff_app *app) {
    app_scope(app);
    app_current_list(app, &app->call.filter, &app->call.collection_id);
    app->call.with_files = 0;
    app->call.page_index = 0;
    app->call.speculative = 1;
    app->call.refresh = 1;
    app_call_start(app, CALL_PAGE);
}
void app_prefetch_page(skiff_app *app) {
    size_t selected = app->library.selected;
    size_t at = selected % SKIFF_ROMM_PAGE_SIZE;
    uint64_t page = selected / SKIFF_ROMM_PAGE_SIZE;
    if (app->browser.direction < 0 && at < 5 && page) {
        page--;
    } else if (at >= SKIFF_ROMM_PAGE_SIZE - 5 && (page + 1) * SKIFF_ROMM_PAGE_SIZE < app->total) {
        page++;
    } else {
        return;
    }
    if (cached_page(app, page) || (app->browser.missed && page == app->browser.missed_page)) {
        return;
    }
    app_scope(app);
    app_current_list(app, &app->call.filter, &app->call.collection_id);
    app->call.with_files = 0;
    app->call.page_index = page;
    app->call.speculative = 1;
    app_call_start(app, CALL_PAGE);
}

void app_request_run(skiff_app *app) {
    if (app->request == REQUEST_NONE || app_call_busy(app)) {
        return;
    }
    const app_request request = app->request;
    app->request = REQUEST_NONE;
    /* A cover is never worth joining the Wi-Fi again for: the game shows without it. */
    if (request == REQUEST_COVER) {
        if ((app->browser.local_detail || app->net_joined) &&
            app->screen == SKIFF_APP_SCREEN_DETAILS) {
            app_art_load(app, app->rom.summary.id, app->rom.cover_path, app->browser.local_detail);
        }
        return;
    }
    /* A dropped request found the network gone: join again first; connecting then makes this
     * request (app_resume_after_connect()). */
    if (!app->net_joined) {
        app->failed_request = request;
        app_connect_begin(app, CONNECT_NETWORK);
        return;
    }
    if (request == REQUEST_COLLECTIONS) {
        app_collections_run(app);
        return;
    }
    /* Asked for while another page loaded: the player may have scrolled on since, or left the
     * games for the collections. */
    if (request == REQUEST_PAGE &&
        (!app_games_listed(app) || (app->total_known && !request_missing_page(app)))) {
        return;
    }
    if (app->request == REQUEST_PAGE) {
        app->request = REQUEST_NONE;
    }
    if (request == REQUEST_PAGE) {
        app_scope(app);
        app_current_list(app, &app->call.filter, &app->call.collection_id);
        app->call.with_files = 0;
        app->call.page_index = app->request_page;
        app_call_start(app, CALL_PAGE);
    } else {
        app->call.rom_id = app->rom.summary.id;
        app_call_start(app, CALL_ROM);
    }
}

/* ---- What a ROM shows ---- */

/* The file the details' game downloads, into *out: its only one, or the cue sheet or playlist that
 * stands for a PS1 game's several (skiff_install_entry_file()). 0 when it has none. */
static int entry_file(const skiff_app *app, skiff_romm_file *out) {
    return skiff_install_entry_file(app->installer, &app->rom, out);
}

/* What names file in its download: its id when it is one of the details' ROM's several, 0 for the
 * ROM's only file (skiff_job.file_id). */
static uint64_t member_id(const skiff_app *app, const skiff_romm_file *file) {
    return app->rom.file_count > 1 ? file->id : 0;
}

/* A list item stands for its one file by its fs_name. */
static skiff_install_support support_of(const skiff_app *app, const skiff_romm_rom_summary *rom,
                                        const skiff_romm_file *file) {
    skiff_romm_file listed;
    if (file == NULL) {
        memset(&listed, 0, sizeof listed);
        snprintf(listed.file_name, sizeof listed.file_name, "%s", rom->fs_name);
        listed.name_status = rom->name_status;
        file = &listed;
    }
    return skiff_install_check(
        app->browser.mixed ? app_installer_for(app, rom->platform_id) : app->installer, rom, file);
}

int app_rom_downloadable(const skiff_app *app, const skiff_romm_rom_summary *rom) {
    const skiff_install_support support = support_of(app, rom, NULL);
    /* A list has no download_formats: the heartbeat says whether RomM may convert it. Nor has it a
     * folder's files: under an installer that takes a cue sheet with its tracks (or a playlist with
     * its discs), the details tell whether the folder is one. */
    const skiff_installer *installer =
        app->browser.mixed ? app_installer_for(app, rom->platform_id) : app->installer;
    const int may_convert =
        support == SKIFF_INSTALL_NEEDS_CONVERSION ||
        (support == SKIFF_INSTALL_MULTIPLE_FILES && installer != NULL &&
         (installer->sheet_extensions != NULL || installer->playlist_extensions != NULL) &&
         rom->name_status == SKIFF_ROMM_NAME_OK);
    return support == SKIFF_INSTALL_SUPPORTED || support == SKIFF_INSTALL_NEEDS_UNPACKING ||
           (may_convert && app->server.conversion_enabled);
}

void app_rom_detail(skiff_app *app, const skiff_romm_rom_summary *rom, char *out, size_t size) {
    out[0] = '\0';
    const skiff_job *job = app_queue_job_for(app, rom->id);
    if (job != NULL) {
        const skiff_text_id id = job->state == SKIFF_JOB_ACTIVE   ? SKIFF_TEXT_QUEUE_DOWNLOADING
                                 : job->state == SKIFF_JOB_FAILED ? SKIFF_TEXT_QUEUE_FAILED
                                                                  : SKIFF_TEXT_QUEUE_WAITING;
        char code[16];
        snprintf(code, sizeof code, "%d", (int)job->error);
        const char *args[] = {code};
        char text[SKIFF_TEXT_MAX];
        app_format(app, id, args, 1, text);
        app_fit(app, text, SKIFF_APP_DETAIL_WIDTH, out, size);
        return;
    }
    app_lock_manifest(app);
    const skiff_install_state state = skiff_install_state_of(app->manifest, rom);
    app_unlock_manifest(app);
    if (state == SKIFF_INSTALL_NOT_INSTALLED) {
        return;
    }
    app_fit(app,
            app_text(app, state == SKIFF_INSTALL_INSTALLED ? SKIFF_TEXT_INSTALLED
                                                           : SKIFF_TEXT_INSTALL_CHANGED),
            SKIFF_APP_DETAIL_WIDTH, out, size);
}

/* ---- The library screen ---- */

/* The games listed go: the next list starts from its first page, at its top. A page still loading
 * for the list left behind finishes and is dropped (app_page_done()), rather than cancelled with
 * its connection. */
void app_library_forget_games(skiff_app *app) {
    if (app->config.classic_navigation) {
        memset(app->pages, 0, sizeof app->pages);
    }
    app->browser.missed = 0;
    app->browser.refresh = 0;
    app->browser.shelf_error = SKIFF_OK;
    app->total = 0;
    app->total_known = 0;
    skiff_ui_list_init(&app->library, 0, APP_LIBRARY_ROWS);
    if (app->request == REQUEST_PAGE || app->request == REQUEST_COLLECTIONS) {
        app->request = REQUEST_NONE;
    }
    if (app->failed_request == REQUEST_PAGE || app->failed_request == REQUEST_COLLECTIONS) {
        app->failed_request = REQUEST_NONE;
    }
    app->dirty = 1;
}

static void log_list(skiff_app *app) {
    char list[APP_LIST_NAME_MAX];
    skiff_romm_list_filter filter = SKIFF_ROMM_LIST_ALL;
    uint64_t collection_id = 0;
    app_current_list(app, &filter, &collection_id);
    app_list_name(filter, collection_id, list, sizeof list);
    skiff_log_write(app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG, "library: %s",
                    app_games_listed(app) ? list : "collections");
}

/* SELECT, or Back from the collections: the library lists source, from its start. */
void app_select_source(skiff_app *app, app_source source) {
    app->source = source;
    app->collection_open = 0;
    app_library_forget_games(app);
    if (source == SOURCE_COLLECTIONS) {
        app_collections_enter(app);
    } else if (!app->config.classic_navigation && !app->browser.shelf_error) {
        const app_page *cached = cached_page(app, app->browser.resume / SKIFF_ROMM_PAGE_SIZE);
        if (cached) {
            app->browser.refresh = 1;
            app->total_known = 1;
            app->total = cached->page.total;
            skiff_ui_list_init(&app->library, (size_t)app->total, 5);
            skiff_ui_list_select(&app->library, app->browser.resume);
            app_browser_lists(app);
        }
    }
    log_list(app);
    (void)request_missing_page(app);
}

int app_platform_beside(const skiff_app *app, int step) {
    for (int i = app->listed_platform + step; i >= 0 && i < APP_PLATFORM_COUNT; i += step) {
        if (app->platforms[i].id != 0) {
            return i;
        }
    }
    return app->listed_platform;
}

/* Left or right on the d-pad: the library lists the platform on that side, in the list it was
 * showing, when RomM has several and there is one on that side. */
static void show_platform(skiff_app *app, int index) {
    if (!app_platforms_several(app) || index == app->listed_platform) {
        return;
    }
    app_list_platform(app, index);
    skiff_log_write(app->log, SKIFF_LOG_INFO, SKIFF_APP_LOG_TAG, "library: %s games",
                    app_platform_label(index));
    app_select_source(app, app->source);
}

static app_source next_source(app_source source) {
    switch (source) {
    case SOURCE_ALL:
        return SOURCE_FAVOURITES;
    case SOURCE_FAVOURITES:
        return SOURCE_COLLECTIONS;
    case SOURCE_COLLECTIONS:
        break;
    }
    return SOURCE_ALL;
}

/* The collection selected in the collections list: its games, from their first page. */
static void open_collection(skiff_app *app) {
    app->collection = app->collections.items[app->collections_list.selected];
    app->collection_open = 1;
    app_library_forget_games(app);
    log_list(app);
    (void)request_missing_page(app);
}

/* Back from a collection's games: the collections list, at the row it was opened from. */
static void close_collection(skiff_app *app) {
    app->collection_open = 0;
    app_library_forget_games(app);
    log_list(app);
}

int app_batch_offered(const skiff_app *app) {
    return app->source != SOURCE_ALL && app_games_listed(app) && app->total_known && app->total > 0;
}

void app_library_update(skiff_app *app, unsigned actions) {
    app_request_run(app);
    /* While the favourites are checked for "Download all", only Back (which stops it) counts;
     * while they are queued (a moment), nothing does: the batch's room in the queue and
     * installed.json must not be taken meanwhile. */
    if (app->batch.step == BATCH_SCANNING || app->batch.step == BATCH_SPACE ||
        app->batch.step == BATCH_QUEUEING) {
        if (actions & SKIFF_UI_ACTION_BACK) {
            app_batch_cancel(app);
        }
        return;
    }
    if ((actions & SKIFF_UI_ACTION_START) && app_batch_offered(app)) {
        app_batch_start(app);
        return;
    }
    if ((actions & SKIFF_UI_ACTION_SELECT) && app->has_platform) {
        app_select_source(app, next_source(app->source));
        return;
    }
    if (actions & (SKIFF_UI_ACTION_LEFT | SKIFF_UI_ACTION_RIGHT)) {
        show_platform(app,
                      app_platform_beside(app, (actions & SKIFF_UI_ACTION_RIGHT) != 0 ? 1 : -1));
        return;
    }
    /* Back walks out of the collections: from a collection's games to the list, from the list on
     * to every game, as SELECT does. */
    if ((actions & SKIFF_UI_ACTION_BACK) && app->source == SOURCE_COLLECTIONS) {
        if (app->collection_open) {
            close_collection(app);
        } else {
            app_select_source(app, SOURCE_ALL);
        }
        return;
    }
    if (actions & SKIFF_UI_ACTION_EXTRA) {
        app_queue_refresh(app);
        app_set_screen(app, SKIFF_APP_SCREEN_QUEUE);
        return;
    }
    if (actions & SKIFF_UI_ACTION_MENU) {
        app_set_screen(app, SKIFF_APP_SCREEN_SETTINGS);
        return;
    }
    if (!app_games_listed(app)) {
        if (app_collections_update(app, actions)) {
            open_collection(app);
        }
        return;
    }
    if (skiff_ui_list_apply(&app->library, actions)) {
        if (!app->config.classic_navigation) {
            app_browser_lists(app);
        }
        app->dirty = 1;
    }
    /* The selected row's page, and the rest of the screen's, load as they come into view. */
    if (request_missing_page(app) &&
        (app->config.classic_navigation || !(actions & SKIFF_UI_ACTION_CONFIRM))) {
        return;
    }
    if ((actions & SKIFF_UI_ACTION_CONFIRM) && app->library.count > 0) {
        const skiff_romm_rom_summary *rom = rom_at(app, app->library.selected, NULL);
        if (rom == NULL) {
            return;
        }
        const app_page *page = app_visible_page(app, app->library.selected);
        app_open_game(app, rom, page->page.covers[app->library.selected % SKIFF_ROMM_PAGE_SIZE]);
    }
}
void app_open_game(skiff_app *app, const skiff_romm_rom_summary *rom, const char *cover) {
    memset(&app->rom, 0, sizeof app->rom);
    app->rom.summary = *rom;
    snprintf(app->rom.cover_path, sizeof app->rom.cover_path, "%s", cover);
    app->has_rom = 0;
    app_details_forget_description(app);
    app_set_screen(app, SKIFF_APP_SCREEN_DETAILS);
    (void)app_art_find(app, rom->id, cover);
    app->launch.missing = 0;
    if (!app->browser.installed) {
        app->browser.location[0] = 0;
        app_lock_manifest(app);
        const skiff_install_record *r = skiff_install_manifest_find_rom(app->manifest, rom->id);
        if (r) {
            snprintf(app->browser.location, sizeof app->browser.location, "%s", r->path);
        }
        app_unlock_manifest(app);
    }
    app->browser.local_detail = app->browser.installed && (!app->net_joined || !rom->platform_id);
    app->request = app->browser.local_detail ? REQUEST_COVER : REQUEST_ROM;
}

/* ---- Details and downloading ---- */

skiff_text_id app_install_support_text(skiff_install_support support) {
    switch (support) {
    case SKIFF_INSTALL_MULTIPLE_FILES:
        return SKIFF_TEXT_INSTALL_MULTIPLE_FILES;
    case SKIFF_INSTALL_UNUSABLE_NAME:
        return SKIFF_TEXT_NAME_UNSUPPORTED;
    case SKIFF_INSTALL_NEEDS_CONVERSION:
        return SKIFF_TEXT_INSTALL_NO_CONVERSION;
    case SKIFF_INSTALL_LONE_PLAYLIST:
        return SKIFF_TEXT_INSTALL_LONE_PLAYLIST;
    case SKIFF_INSTALL_UNKNOWN_EXTENSION:
    case SKIFF_INSTALL_SUPPORTED:
    case SKIFF_INSTALL_NEEDS_UNPACKING:
        break;
    }
    return SKIFF_TEXT_INSTALL_UNKNOWN_EXTENSION;
}

/* The format the details' game downloads in: RomM converts it into the first of the installer's
 * formats its details offer; SKIFF_ROMM_FORMAT_STORED for a file downloaded as stored, or none.
 * RomM offers formats only for a ROM of one file: for a cue sheet or playlist among several, the
 * heartbeat says whether RomM may convert it, as for a list. */
skiff_romm_format app_details_format(const skiff_app *app) {
    skiff_romm_file file;
    if (!entry_file(app, &file)) {
        return SKIFF_ROMM_FORMAT_STORED;
    }
    const unsigned heartbeat = app->server.conversion_enabled ? SKIFF_INSTALL_ANY_FORMAT : 0U;
    return skiff_install_format_for(app->installer, file.file_name,
                                    member_id(app, &file) != 0 ? heartbeat
                                                               : app->rom.download_formats);
}

skiff_text_id app_details_refusal(const skiff_app *app) {
    skiff_romm_file file;
    const uint64_t platform_id = app->rom.summary.platform_id;
    if (!entry_file(app, &file)) {
        return app_platform_text(app, platform_id,
                                 app->rom.file_count > 1 ? SKIFF_TEXT_INSTALL_MULTIPLE_FILES
                                                         : SKIFF_TEXT_INSTALL_UNKNOWN_EXTENSION);
    }
    const skiff_install_support support = support_of(app, &app->rom.summary, &file);
    if (support == SKIFF_INSTALL_NEEDS_CONVERSION &&
        app_details_format(app) != SKIFF_ROMM_FORMAT_STORED) {
        return SKIFF_TEXT_COUNT;
    }
    return support == SKIFF_INSTALL_SUPPORTED || support == SKIFF_INSTALL_NEEDS_UNPACKING
               ? SKIFF_TEXT_COUNT
               : app_platform_text(app, platform_id, app_install_support_text(support));
}

/* A logical path a queued download is promised: skiff_install_plan_download()'s taken hook. */
static int promised(void *ctx, const char *logical_path) {
    const skiff_app *app = ctx;
    char path[SKIFF_STORAGE_PATH_MAX];
    if (skiff_storage_resolve(&app->config.roots, logical_path, path, sizeof path) != SKIFF_OK) {
        return 1;
    }
    for (size_t i = 0; i < app->queue.count; i++) {
        const skiff_job *job = &app->queue.jobs[i];
        if (app_job_unfinished(job) && app_same_path(job->target, path)) {
            return 1;
        }
    }
    return 0;
}

skiff_err app_download_run(skiff_app *app) {
    /* download() found the file before asking. */
    skiff_romm_file entry;
    (void)entry_file(app, &entry);
    const skiff_romm_file *file = &entry;
    const skiff_romm_format format = app_details_format(app);
    skiff_install_plan plan;
    app_lock_manifest(app);
    skiff_err err = skiff_install_plan_download(app->installer, &app->rom.summary, file, format,
                                                &app->config.roots, app->manifest,
                                                app->config.storage, promised, app, &plan);
    app_unlock_manifest(app);
    char games[SKIFF_STORAGE_PATH_MAX];
    if (err == SKIFF_OK) {
        err = skiff_storage_resolve(&app->config.roots, app->installer->target_dir, games,
                                    sizeof games);
    }
    if (err == SKIFF_OK) {
        err = skiff_storage_mkdirs(app->config.storage, games);
    }
    char unpack_extensions[SKIFF_JOBS_EXTENSIONS_MAX];
    if (err == SKIFF_OK) {
        err = skiff_install_unpack_extensions(app->installer, file->file_name, unpack_extensions,
                                              sizeof unpack_extensions);
    }
    uint32_t id = 0;
    if (err == SKIFF_OK) {
        const skiff_job_request request = {
            .rom_id = app->rom.summary.id,
            .title = app_rom_name(&app->rom.summary),
            .cover = app->rom.cover_path,
            .file_name = file->file_name,
            .format = format,
            .file_id = member_id(app, file),
            .target = plan.path,
            .size = file->size,
            .has_crc32 = file->has_crc32,
            .crc32 = file->crc32,
            .replace_target = plan.replaces_own,
            .own_folder = app->installer->folder_file_name != NULL,
            .replace_size = plan.own_size,
            .unpack_extensions = unpack_extensions,
        };
        err = skiff_jobs_add(app->jobs, &request, &id);
    }
    skiff_log_write(app->log, err == SKIFF_OK ? SKIFF_LOG_INFO : SKIFF_LOG_ERROR, SKIFF_APP_LOG_TAG,
                    "queue ROM %llu as job %u to %s (renamed %d, replaces %d): %s (%d)",
                    (unsigned long long)app->rom.summary.id, (unsigned)id, plan.logical_path,
                    plan.renamed, plan.replaces_own, skiff_err_name(err), (int)err);
    return err;
}

void app_download_confirmed(skiff_app *app) { app_queue_edit(app, EDIT_DOWNLOAD, 0); }

/* Records installed.json holds, plus one for each queued download that will need its own. Under
 * the manifest lock. */
static size_t records_taken(const skiff_app *app) {
    size_t taken = app->manifest->count;
    for (size_t i = 0; i < app->queue.count; i++) {
        const skiff_job *job = &app->queue.jobs[i];
        taken += (size_t)(app_job_unfinished(job) &&
                          skiff_install_manifest_find(app->manifest, job->rom_id, job->file_name) ==
                              NULL);
    }
    return taken;
}

int app_installed_room(skiff_app *app, uint64_t rom_id, const char *file_name) {
    app_lock_manifest(app);
    const int recorded = skiff_install_manifest_find(app->manifest, rom_id, file_name) != NULL;
    const int room = recorded || records_taken(app) < SKIFF_INSTALL_RECORDS_MAX;
    app_unlock_manifest(app);
    return room;
}

size_t app_installed_records_free(skiff_app *app) {
    app_lock_manifest(app);
    const size_t taken = records_taken(app);
    app_unlock_manifest(app);
    return taken < SKIFF_INSTALL_RECORDS_MAX ? SKIFF_INSTALL_RECORDS_MAX - taken : 0;
}

void app_download(skiff_app *app) {
    if (app->offline || !app->has_rom || app_sends_queueing(app) ||
        app_details_refusal(app) != SKIFF_TEXT_COUNT) {
        return;
    }
    if (app_queue_job_for(app, app->rom.summary.id) != NULL) {
        app_queue_refresh(app);
        app_set_screen(app, SKIFF_APP_SCREEN_QUEUE);
        return;
    }
    const skiff_err worker = app_start_worker(app);
    if (worker != SKIFF_OK) {
        app_show_error(app, worker, NULL, MESSAGE_RETRY_WORKER, MESSAGE_BACK, SKIFF_TEXT_BACK,
                       SKIFF_APP_SCREEN_DETAILS);
        return;
    }
    if (app_queue_unfinished(app) >= SKIFF_JOBS_MAX) {
        app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, app_text(app, SKIFF_TEXT_QUEUE_FULL),
                      MESSAGE_BACK, SKIFF_APP_SCREEN_DETAILS);
        return;
    }
    skiff_romm_file file;
    (void)entry_file(app, &file);
    const int full = !app_installed_room(app, app->rom.summary.id, file.file_name);
    app_lock_manifest(app);
    const skiff_install_state state = skiff_install_state_of(app->manifest, &app->rom.summary);
    app_unlock_manifest(app);
    if (full) {
        app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, app_text(app, SKIFF_TEXT_INSTALLED_FULL),
                      MESSAGE_BACK, SKIFF_APP_SCREEN_DETAILS);
        return;
    }
    if (state != SKIFF_INSTALL_NOT_INSTALLED) {
        app_confirm(app,
                    state == SKIFF_INSTALL_INSTALLED ? SKIFF_TEXT_CONFIRM_REPLACE
                                                     : SKIFF_TEXT_CONFIRM_REPLACE_CHANGED,
                    CONFIRM_REPLACE, 0);
        return;
    }
    app_download_confirmed(app);
}

void app_details_forget_description(skiff_app *app) {
    memset(&app->description, 0, sizeof app->description);
}

/* Up and Down move the description a line, L and R a window, stopping at its ends; only while it
 * is longer than the room the last view gave it. */
static void scroll_description(skiff_app *app, unsigned actions) {
    app_description *description = &app->description;
    const size_t window = description->window;
    if (window == 0 || description->line_count <= window) {
        return;
    }
    const size_t last_first = description->line_count - window;
    size_t first = description->first < last_first ? description->first : last_first;
    if (actions & SKIFF_UI_ACTION_UP) {
        first = first > 0 ? first - 1 : 0;
    }
    if (actions & SKIFF_UI_ACTION_DOWN) {
        first = first < last_first ? first + 1 : last_first;
    }
    if (actions & SKIFF_UI_ACTION_PAGE_UP) {
        first = first > window ? first - window : 0;
    }
    if (actions & SKIFF_UI_ACTION_PAGE_DOWN) {
        first = last_first - first > window ? first + window : last_first;
    }
    if (first != description->first) {
        description->first = first;
        app->dirty = 1;
    }
}

void app_details_update(skiff_app *app, unsigned actions) {
    app_request_run(app);
    scroll_description(app, actions);
    if (actions & SKIFF_UI_ACTION_BACK) {
        /* Leaving while the ROM or its cover loads: the request is dropped, or never made. */
        if (app->call.kind == CALL_ROM || app->call.kind == CALL_COVER) {
            app_call_abandon(app);
        }
        if (app->request == REQUEST_ROM || app->request == REQUEST_COVER) {
            app->request = REQUEST_NONE;
        }
        app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
        return;
    }
    /* Not while games sent from RomM are queued (well under a second): their room is counted. */
    if ((actions & SKIFF_UI_ACTION_CONFIRM) && !app->config.classic_navigation) {
        app_primary_select(app);
        return;
    }
    if ((actions & SKIFF_UI_ACTION_CONFIRM) && app->has_rom && !app_sends_queueing(app)) {
        app_download(app);
        return;
    }
    if (actions & SKIFF_UI_ACTION_EXTRA) {
        app_saves_details_sync(app);
    }
}
