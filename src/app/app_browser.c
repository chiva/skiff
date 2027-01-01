#include <stdio.h>
#include <string.h>

#include "app_internal.h"

const char *app_words(const skiff_app *app, const char *english, const char *spanish) {
    return app->config.language == SKIFF_LANGUAGE_SPANISH ? spanish : english;
}
static const char *shelf_name(const skiff_app *app, app_shelf shelf) {
    switch (shelf) {
    case RECENT:
        return app_words(app, "Recently installed", "Instalados recientemente");
    case SYSTEMS:
        return app_words(app, "Systems", "Sistemas");
    case FAVOURITES:
        return app_text(app, SKIFF_TEXT_TITLE_FAVOURITES);
    case COLLECTIONS:
        return app_words(app, "Collections", "Colecciones");
    case SHELF_COUNT:
        break;
    }
    return "";
}
static int system_at(const skiff_app *app, size_t index) {
    for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
        if (app->platforms[i].id && index-- == 0) {
            return i;
        }
    }
    return -1;
}
static int system_of(const skiff_app *app, uint64_t id) {
    for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
        if (id && app->platforms[i].id == id) {
            return i;
        }
    }
    return -1;
}
int app_local_system(const char *path) {
    for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
        const skiff_installer *installer = skiff_install_find_installer(app_platform_slug(i));
        if (!installer) {
            continue;
        }
        size_t n = strlen(installer->target_dir);
        if (!strncmp(path, installer->target_dir, n) && path[n] == '/') {
            return i;
        }
    }
    return -1;
}

/* Index only. No path, title or cover is duplicated for all 512 records. */
static void installed_index(skiff_app *app) {
    app_browser *b = &app->browser;
    if (b->index_valid || !app->manifest) {
        return;
    }
    app_lock_manifest(app);
    b->installed_count = app->manifest->count;
    const skiff_install_record *r = app->manifest->records;
    for (size_t i = 0; i < b->installed_count; i++) {
        size_t j = i;
        while (j && r[b->order[j - 1]].installed_ms <= r[i].installed_ms) {
            b->order[j] = b->order[j - 1];
            j--;
        }
        b->order[j] = (uint16_t)i;
    }
    app_unlock_manifest(app);
    b->index_valid = 1;
}
static int installed_at(skiff_app *app, size_t i, skiff_install_record *record) {
    app_browser *b = &app->browser;
    if (i >= b->installed_count) {
        return 0;
    }
    app_lock_manifest(app);
    int valid = b->order[i] < app->manifest->count;
    if (valid) {
        *record = app->manifest->records[b->order[i]];
    }
    app_unlock_manifest(app);
    return valid;
}
static void local_open(skiff_app *app) {
    skiff_install_record r;
    if (!installed_at(app, app->library.selected, &r)) {
        return;
    }
    int system = app_local_system(r.path);
    skiff_romm_rom_summary rom = {.id = r.rom_id, .size = r.size};
    if (system >= 0) {
        rom.platform_id = app->platforms[system].id;
    }
    snprintf(rom.fs_name, sizeof rom.fs_name, "%s", r.file_name);
    snprintf(rom.name, sizeof rom.name, "%s", r.title);
    snprintf(app->browser.location, sizeof app->browser.location, "%s", r.path);
    app_open_game(app, &rom, r.cover);
}

static skiff_ui_list *active_list(skiff_app *app) {
    return app_games_listed(app) ? &app->library : &app->collections_list;
}
void app_browser_lists(skiff_app *app) {
    app_browser *b = &app->browser;
    skiff_ui_list *list = active_list(app);
    int cards = b->home || app->settings.library_view == SKIFF_CARDS;
    size_t count = list->count;
    if (b->installed) {
        installed_index(app);
        count = b->home && b->installed_count > 12 ? 12 : b->installed_count;
    }
    list->rows = cards ? 5 : app->settings.library_view == SKIFF_LIST ? 15 : 9;
    skiff_ui_list_set_count(list, count);
    if (cards && !b->home) {
        list->first = list->selected > 2 ? list->selected - 2 : 0;
    }
}
static void stop_preview(skiff_app *app) {
    if ((app->call.kind == CALL_PREVIEW || app->call.kind == CALL_PAGE ||
         app->call.kind == CALL_COVER) &&
        app->call.speculative) {
        app_call_abandon(app);
    }
}
/* Lists what needs no page of RomM's: the systems it has, or the games Skiff installed. */
static void list_local(skiff_app *app, app_shelf shelf) {
    size_t count = 0;
    if (shelf == SYSTEMS) {
        for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
            count += (size_t)(app->platforms[i].id != 0);
        }
    }
    skiff_ui_list_init(&app->library, count, 5);
    app_browser_lists(app);
    skiff_ui_list_select(&app->library, app->browser.resume);
}
void app_browser_relist(skiff_app *app, int same_list) {
    app_browser *b = &app->browser;
    const size_t row = same_list ? app->library.selected : 0;
    app_library_forget_games(app);
    b->resume = row;
    if (b->installed || (b->home && b->shelf == SYSTEMS)) {
        list_local(app, b->shelf);
        app_browser_lists(app);
    }
}
void app_home(skiff_app *app, app_shelf shelf) {
    app_browser *b = &app->browser;
    installed_index(app);
    if (!app->offline && shelf == RECENT && !b->installed_count) {
        shelf = SYSTEMS;
    }
    if (app->call.kind == CALL_PREVIEW || app->call.kind == CALL_PAGE ||
        app->call.kind == CALL_COLLECTIONS || app->call.kind == CALL_ROM ||
        app->call.kind == CALL_COVER) {
        app_call_abandon(app);
    }
    app->request = REQUEST_NONE;
    b->home = 1;
    b->shelf = shelf;
    b->installed = shelf == RECENT;
    b->mixed = 1;
    b->resume = b->position[shelf];
    b->shelf_error = SKIFF_OK;
    b->refresh = 0;
    b->panel = PANEL_NONE;
    b->idle_done = 0;
    b->direction = 0;
    b->home_pan = 0;
    b->moved = app_now(app);
    b->shelf_ms = b->moved;
    app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
    app->collection_open = 0;
    if (shelf == COLLECTIONS || shelf == FAVOURITES) {
        app_select_source(app, shelf == COLLECTIONS ? SOURCE_COLLECTIONS : SOURCE_FAVOURITES);
    } else {
        app->source = SOURCE_ALL;
        list_local(app, shelf);
    }
}
static void expand(skiff_app *app) {
    app_browser *b = &app->browser;
    stop_preview(app);
    b->position[b->shelf] = active_list(app)->selected;
    if (b->shelf == SYSTEMS) {
        int i = system_at(app, app->library.selected);
        if (i < 0) {
            return;
        }
        b->mixed = 0;
        b->resume = b->system_pos[i];
        app_list_platform(app, i);
        app_select_source(app, SOURCE_ALL);
    }
    b->home = 0;
    app_browser_lists(app);
    app->dirty = 1;
}

static const char *view_name(const skiff_app *app) {
    switch (app->settings.library_view) {
    case SKIFF_CARDS:
        return app_words(app, "Cards", "Tarjetas");
    case SKIFF_LIST:
        return app_words(app, "List", "Lista");
    case SKIFF_DETAILED:
        return app_words(app, "Detailed", "Detalles");
    }
    return "";
}
static const char *enabled(const skiff_app *app, int on) {
    return on ? app_words(app, "On", "Sí") : app_words(app, "Off", "No");
}
static void panel(skiff_app *app, app_panel kind) {
    app_browser *b = &app->browser;
    b->panel = kind;
    b->choice = 0;
    b->game_menu_count = 0;
    b->opened = app_now(app);
    app->dirty = 1;
    if (kind != PANEL_NONE) {
        stop_preview(app);
    }
}
void app_browser_option(skiff_app *app, size_t choice) {
    static const char *const modes[] = {"cards", "list", "detailed"};
    const skiff_config *s = &app->settings;
    const char *key = NULL, *value = NULL;
    switch (choice) {
    case PREF_LIBRARY:
        key = "library_view";
        value = modes[((unsigned)s->library_view + 1) % 3];
        break;
    case PREF_ART:
        key = "artwork_prefetch";
        value = s->artwork_prefetch ? "off" : "on";
        break;
    case PREF_COLOUR:
        key = "dynamic_backgrounds";
        value = s->dynamic_backgrounds ? "off" : "on";
        break;
    case PREF_OFFLINE:
        key = "start_offline";
        value = s->start_offline ? "off" : "on";
        break;
    case PREF_MOTION:
        key = "reduced_motion";
        value = s->reduced_motion ? "off" : "on";
        break;
    case PREF_DETAILS: {
        static const char *const layouts[] = {"classic", "showcase", "compact"};
        key = "details_view";
        value = layouts[((unsigned)s->details_view + 1) % 3];
        break;
    }
    case PREF_CLEAR:
        panel(app, PANEL_CLEAR);
        return;
    default:
        return;
    }
    skiff_config_issue issue;
    if (app_config_set(app, "ui", key, value, &issue) != SKIFF_OK) {
        app_note(app, app_words(app, "Could not save setting", "Error al guardar"));
    }
    if (choice == PREF_DETAILS) {
        app_details_forget_description(app);
    } else {
        app_browser_lists(app);
    }
    app->dirty = 1;
}
static void downloads(skiff_app *app) {
    stop_preview(app);
    app->browser.return_details = app->screen == SKIFF_APP_SCREEN_DETAILS;
    app_queue_refresh(app);
    for (size_t i = 0; i < app->queue.count; i++) {
        const skiff_job *job = &app->queue.jobs[i];
        if ((app->browser.return_details && job->rom_id == app->rom.summary.id &&
             app_job_unfinished(job)) ||
            (!app->browser.return_details && job->state == SKIFF_JOB_ACTIVE)) {
            skiff_ui_list_select(&app->queue_list, i);
            break;
        }
    }
    app_set_screen(app, SKIFF_APP_SCREEN_QUEUE);
}
void app_pause_panel(skiff_app *app) { panel(app, PANEL_PAUSE); }

int app_offline_available(const skiff_app *app) {
    if (app->config.classic_navigation || app->offline || app->worker_running || app->dialog) {
        return 0;
    }
    return app->screen == SKIFF_APP_SCREEN_STARTING || app->screen == SKIFF_APP_SCREEN_SERVER ||
           app->screen == SKIFF_APP_SCREEN_CONNECTING || app->screen == SKIFF_APP_SCREEN_PAIR ||
           (app->screen == SKIFF_APP_SCREEN_MESSAGE && app->manifest &&
            (app->message.back == SKIFF_APP_SCREEN_CONNECTING ||
             app->message.back == SKIFF_APP_SCREEN_PAIR));
}

void app_offline(skiff_app *app) {
    if (app->connect == CONNECT_JOINING && app->env.leave_network) {
        app->env.leave_network(app->env.ctx);
    }
    app->offline = 1;
    app->offline_requested = 0;
    app->net_joined = 0;
    app->has_server = 0;
    app->failed_request = REQUEST_NONE;
    app->pairing_requested = 0;
    app->pairing.active = 0;
    skiff_romm_pairing_clear(&app->pairing.pairing, NULL);
    app_call_abandon(app);
    app_drop_client(app);
    app->browser.started = 0;
    app_home(app, RECENT);
    expand(app);
}

static void connect_online(skiff_app *app) {
    if (app_call_busy(app)) {
        app_note(app, app_words(app, "Please wait and retry", "Espera y vuelve a intentarlo"));
        return;
    }
    app->offline = 0;
    app->request = REQUEST_NONE;
    app->browser.return_details = 0;
    app->browser.installed = 0;
    app->browser.local_detail = 0;
    app->join_retry_ms = 0;
    if (app->settings.server_url[0]) {
        app_connect_begin(app, CONNECT_NETWORK);
    } else {
        app_set_screen(app, SKIFF_APP_SCREEN_SERVER);
    }
}

static const char *replacement(skiff_app *app) {
    if (!app->has_rom || app->offline || app_queue_job_for(app, app->rom.summary.id) ||
        app_details_refusal(app) != SKIFF_TEXT_COUNT) {
        return NULL;
    }
    app_lock_manifest(app);
    const skiff_install_state state = skiff_install_state_of(app->manifest, &app->rom.summary);
    app_unlock_manifest(app);
    return state == SKIFF_INSTALL_INSTALLED ? app_words(app, "Replace", "Reemplazar")
           : state == SKIFF_INSTALL_CHANGED ? app_words(app, "Update", "Actualizar")
                                            : NULL;
}

static void quick_action(skiff_app *app, size_t i) {
    app_browser *b = &app->browser;
    if (app->offline) {
        if (i == 0) {
            b->return_details = 0;
            app_set_screen(app, SKIFF_APP_SCREEN_LIBRARY);
        } else if (i == 1) {
            b->return_details = app->screen == SKIFF_APP_SCREEN_DETAILS;
            app_set_screen(app, SKIFF_APP_SCREEN_SETTINGS);
        } else {
            connect_online(app);
        }
        return;
    }
    if (i < 5) {
        app_home(app, i == 0   ? (b->installed_count ? RECENT : SYSTEMS)
                      : i == 1 ? SYSTEMS
                      : i == 2 ? RECENT
                      : i == 3 ? FAVOURITES
                               : COLLECTIONS);
        if (i >= 2 && (i != 2 || b->installed_count)) {
            expand(app);
        }
        return;
    }
    if (i == 5) {
        downloads(app);
        return;
    }
    b->return_details = app->screen == SKIFF_APP_SCREEN_DETAILS;
    b->direct_saves = i == 6;
    if (i == 6) {
        app_saves_open(app);
    } else {
        app_set_screen(app, SKIFF_APP_SCREEN_SETTINGS);
    }
}
static void filter_next(skiff_app *app) {
    app_browser *b = &app->browser;
    int next = b->mixed ? system_at(app, 0) : app_platform_beside(app, 1);
    /* Past the last system: every system again where the list mixes them, else the first. */
    const int wraps = !b->mixed && next == app->listed_platform;
    if (wraps) {
        next = system_at(app, 0);
    }
    /* RomM has none of the systems: there is nothing to filter by. */
    if (next < 0) {
        return;
    }
    b->mixed = wraps && app->source != SOURCE_ALL;
    app_list_platform(app, next);
    b->resume = 0;
    int collection = app->collection_open;
    app->total_known = 0;
    app->total = 0;
    b->missed = 0;
    skiff_ui_list_init(&app->library, 0, 5);
    if (collection || app_games_listed(app)) {
        /* The previous page may be beyond the end of the filtered library. */
        app->request_page = 0;
        app->request = REQUEST_PAGE;
    }
}
/* Resolve the focused game again on Confirm. An in-flight page or a completed
 * install can change the menu while it is open. Never use a rendered filename. */
static int shortcut(skiff_app *app, int play) {
    const size_t index = app->library.selected;
    if (!app->manifest || !app_games_listed(app) || index >= app->library.count) {
        return 0;
    }
    if (app->browser.installed) {
        skiff_install_record r;
        if (!installed_at(app, index, &r)) {
            return 0;
        }
        const skiff_romm_rom_summary local = {.id = r.rom_id};
        if (!app_playable(app, &local, r.path)) {
            return 0;
        }
        if (play) {
            local_open(app);
        }
    } else {
        const app_page *page = app_visible_page(app, index);
        size_t at = index % SKIFF_ROMM_PAGE_SIZE;
        if (!page || at >= page->page.count || !app_playable(app, &page->page.items[at], NULL)) {
            return 0;
        }
        if (play) {
            app_open_game(app, &page->page.items[at], page->page.covers[at]);
            app->browser.local_detail = 1;
            app->request = REQUEST_NONE;
        }
    }
    if (play) {
        app_launch_begin(app, 0);
    }
    return 1;
}

/* Does what the row of a game's Options said, or shows the options left when that has gone. */
static const char *details_name(const skiff_app *app) {
    switch (app->settings.details_view) {
    case SKIFF_DETAILS_SHOWCASE:
        return app_words(app, "Showcase", "Galería");
    case SKIFF_DETAILS_COMPACT:
        return app_words(app, "Compact", "Compacta");
    default:
        return app_words(app, "Classic", "Clásica");
    }
}

static void file_info(skiff_app *app) {
    const skiff_romm_rom_summary *rom = &app->rom.summary;
    char path[SKIFF_STORAGE_PATH_MAX] = "";
    if (app->browser.installed) {
        snprintf(path, sizeof path, "%s", app->browser.location);
    } else if (app->manifest) {
        app_lock_manifest(app);
        const skiff_install_record *record =
            skiff_install_manifest_find_rom(app->manifest, rom->id);
        if (record) {
            snprintf(path, sizeof path, "%s", record->path);
        }
        app_unlock_manifest(app);
    }
    const int system = system_of(app, rom->platform_id);
    if (!path[0] && app->installer && system >= 2) {
        snprintf(path, sizeof path, "ROMS/%s", app_platform_slug(system));
    }
    char space[SKIFF_TEXT_MAX] = "";
    char size[32];
    if (app->free_known) {
        app_format_bytes(app, app->free_bytes, size, sizeof size);
        const char *args[] = {size};
        app_format(app, SKIFF_TEXT_FREE_SPACE, args, 1, space);
    }
    app_format_bytes(app, rom->size, size, sizeof size);
    char text[sizeof rom->fs_name + sizeof path + sizeof space + sizeof size + 8];
    snprintf(text, sizeof text, "%s%s%s%s%s%s%s", rom->fs_name, rom->fs_name[0] ? "\n" : "", path,
             path[0] ? "\n" : "", size, space[0] ? "\n" : "", space);
    app_show_text(app, SKIFF_TEXT_TITLE_FILE_INFO, text, MESSAGE_BACK, SKIFF_APP_SCREEN_DETAILS);
}

static void game_action(skiff_app *app, app_game_choice choice) {
    if (choice == GAME_LAYOUT) {
        app_browser_option(app, PREF_DETAILS);
    } else if (choice == GAME_FILE_INFO) {
        file_info(app);
    } else if (choice == GAME_CONNECT) {
        connect_online(app);
    } else if (choice == GAME_DOWNLOADS) {
        downloads(app);
    } else if (choice == GAME_REPLACE && replacement(app)) {
        app_download(app);
    } else if (choice == GAME_SYNC_SAVE && app->has_rom && app_saves_details_offered(app)) {
        app_saves_details_sync(app);
    } else {
        panel(app, PANEL_GAME);
    }
}

static void panel_input(skiff_app *app, unsigned a) {
    app_browser *b = &app->browser;
    size_t count = app->view.menu_count;
    if (a & (SKIFF_UI_ACTION_BACK | SKIFF_UI_ACTION_SELECT | SKIFF_UI_ACTION_MENU)) {
        panel(app, PANEL_NONE);
        return;
    }
    if ((a & SKIFF_UI_ACTION_DOWN) && b->choice + 1 < count) {
        b->choice++;
    }
    if ((a & SKIFF_UI_ACTION_UP) && b->choice) {
        b->choice--;
    }
    if (a) {
        app->dirty = 1;
    }
    if (!(a & SKIFF_UI_ACTION_CONFIRM)) {
        return;
    }
    app_panel kind = b->panel;
    size_t i = b->choice;
    const app_game_choice game = i < b->game_menu_count ? b->game_menu[i] : GAME_DOWNLOADS;
    panel(app, PANEL_NONE);
    if (kind == PANEL_QUICK) {
        quick_action(app, i);
    } else if (kind == PANEL_CLEAR && i == 1) {
        if (app_call_busy(app)) {
            app_note(app, app_words(app, "Busy, try again", "Ocupado, vuelve a intentarlo"));
            return;
        }
        app_art_clear(app);
        app->call.storage = app->config.storage;
        app->call.roots = app->config.roots;
        app_call_start(app, CALL_CLEAR_ART);
    } else if (kind == PANEL_PAUSE && i == 1) {
        app_launch_begin(app, 1);
    } else if (kind == PANEL_GAME) {
        game_action(app, game);
    } else if (kind == PANEL_BROWSER) {
        if (i < 2) {
            app_browser_option(app, i);
        } else if (i == (b->installed ? 2U : 4U)) {
            (void)shortcut(app, 1);
        } else if (i == 2) {
            filter_next(app);
        } else {
            b->resume = 0;
            app_source next = app->source == SOURCE_ALL          ? SOURCE_FAVOURITES
                              : app->source == SOURCE_FAVOURITES ? SOURCE_COLLECTIONS
                                                                 : SOURCE_ALL;
            if (next == SOURCE_ALL) {
                app_list_platform(app, app->listed_platform);
                b->mixed = 0;
            }
            app_select_source(app, next);
        }
    }
}

int app_browser_input(skiff_app *app, unsigned a) {
    app_browser *b = &app->browser;
    if (b->panel != PANEL_NONE) {
        panel_input(app, a);
        return 1;
    }
    if ((app->screen == SKIFF_APP_SCREEN_QUEUE || app->screen == SKIFF_APP_SCREEN_SETTINGS) &&
        (a & SKIFF_UI_ACTION_BACK) && b->return_details) {
        b->return_details = 0;
        app_set_screen(app, SKIFF_APP_SCREEN_DETAILS);
        return 1;
    }
    if (app->screen != SKIFF_APP_SCREEN_LIBRARY && app->screen != SKIFF_APP_SCREEN_DETAILS) {
        return 0;
    }
    if (app->batch.step != BATCH_NONE) {
        return 0;
    }
    if (a & SKIFF_UI_ACTION_SELECT) {
        panel(app, PANEL_QUICK);
        return 1;
    }
    if (a & SKIFF_UI_ACTION_EXTRA) {
        if (app->offline) {
            connect_online(app);
            return 1;
        }
        downloads(app);
        return 1;
    }
    if (app->screen == SKIFF_APP_SCREEN_DETAILS) {
        if (a & SKIFF_UI_ACTION_MENU) {
            panel(app, PANEL_GAME);
            return 1;
        }
        if ((a & SKIFF_UI_ACTION_CONFIRM) && app_primary_action(app) == PRIMARY_PROGRESS) {
            downloads(app);
            return 1;
        }
        return 0;
    }
    if (!a) {
        return 0;
    }
    if (b->home && (a & (SKIFF_UI_ACTION_UP | SKIFF_UI_ACTION_DOWN | SKIFF_UI_ACTION_START))) {
        b->position[b->shelf] = active_list(app)->selected;
        int next = (int)b->shelf + ((a & SKIFF_UI_ACTION_UP) ? -1 : 1);
        if (a & SKIFF_UI_ACTION_START) {
            next = SYSTEMS;
        }
        if (next >= (b->installed_count ? RECENT : SYSTEMS) && next < SHELF_COUNT) {
            app_home(app, (app_shelf)next);
        }
        return 1;
    }
    if (a & SKIFF_UI_ACTION_BACK) {
        if (app->offline) {
            panel(app, PANEL_QUICK);
            return 1;
        }
        if (b->home) {
            return 1;
        }
        if (app->collection_open) {
            if (b->collection_from_home) {
                app_home(app, COLLECTIONS);
                return 1;
            }
            return 0;
        }
        if (b->shelf == SYSTEMS) {
            b->system_pos[app->listed_platform] = app->library.selected;
        }
        app_home(app, b->shelf);
        return 1;
    }
    if (a & SKIFF_UI_ACTION_MENU) {
        if (b->home) {
            if (app->view.row_count) {
                expand(app);
            }
        } else {
            panel(app, PANEL_BROWSER);
        }
        return 1;
    }
    if (a & SKIFF_UI_ACTION_CONFIRM) {
        stop_preview(app);
        if (b->shelf_error) {
            /* Explicit retry must fetch again even when an older page is resident. */
            for (size_t i = 0; i < SKIFF_APP_CACHED_PAGES; i++) {
                if (app->pages[i].filter == SKIFF_ROMM_LIST_FAVOURITES) {
                    app->pages[i].valid = 0;
                }
            }
            app_home(app, b->shelf);
            return 1;
        }
        if (b->home && b->shelf == SYSTEMS) {
            expand(app);
            return 1;
        }
        if (b->installed) {
            local_open(app);
            return 1;
        }
        if (!app_games_listed(app) && app->collections_list.count) {
            b->position[COLLECTIONS] = app->collections_list.selected;
            b->resume = 0;
            b->collection_from_home = b->home;
            b->home = 0;
        }
        return 0;
    }
    int cards = b->home || app->settings.library_view == SKIFF_CARDS;
    if (a & (SKIFF_UI_ACTION_LEFT | SKIFF_UI_ACTION_RIGHT | SKIFF_UI_ACTION_UP |
             SKIFF_UI_ACTION_DOWN | SKIFF_UI_ACTION_PAGE_UP | SKIFF_UI_ACTION_PAGE_DOWN)) {
        if (cards) {
            if (a & SKIFF_UI_ACTION_LEFT) {
                a = SKIFF_UI_ACTION_UP;
            } else if (a & SKIFF_UI_ACTION_RIGHT) {
                a = SKIFF_UI_ACTION_DOWN;
            }
        } else if (a & (SKIFF_UI_ACTION_LEFT | SKIFF_UI_ACTION_RIGHT)) {
            return 1;
        }
        skiff_ui_list *list = active_list(app);
        const size_t old = list->selected, first = list->first;
        if (skiff_ui_list_apply(list, a)) {
            b->idle_done = 0;
            b->moved = app_now(app);
            b->direction = list->selected > old ? 1 : -1;
            if (b->home) {
                b->position[b->shelf] = list->selected;
            }
            app_browser_lists(app);
            /* Selection guides prefetch, but only a one-slot viewport change
             * moves the Home shelf. Page jumps and wraparound land directly. */
            b->home_pan = 0;
            if (b->home && (old + 1 == list->selected || list->selected + 1 == old)) {
                if (list->first > first) {
                    b->home_pan = 1;
                } else if (list->first < first) {
                    b->home_pan = -1;
                }
            }
            app->dirty = 1;
        }
        return 1;
    }
    if (a & SKIFF_UI_ACTION_START) {
        stop_preview(app);
    }
    return 0;
}

/* Only the browsing worker touches the stick and the network. Decide what to
 * load from the current cursor, never a queue of obsolete scroll events. */
void app_browser_idle(skiff_app *app) {
    app_browser *b = &app->browser;
    if (app->screen == SKIFF_APP_SCREEN_QUEUE && app->queue.count && !app_call_busy(app) &&
        !app->dialog) {
        const skiff_job *job = &app->queue.jobs[app->queue_list.selected];
        app_art_load(app, job->rom_id, job->cover, 1);
        return;
    }
    if (app->screen != SKIFF_APP_SCREEN_LIBRARY || b->panel || app->dialog ||
        app->batch.step != BATCH_NONE) {
        return;
    }
    if (!b->index_valid) {
        installed_index(app);
        if (b->installed) {
            app_browser_lists(app);
        }
    }
    if (b->home && b->shelf == SYSTEMS && app->settings.artwork_prefetch && !b->preloaded &&
        app->has_platform && app->net_joined && !app_call_busy(app) && !app->queue.progress_job &&
        app_now(app) - b->moved >= 350) {
        app_scope(app);
        b->preloaded = 1;
        app->call.filter = SKIFF_ROMM_LIST_FAVOURITES;
        app->call.collection_id = 0;
        app->call.with_files = 0;
        app->call.page_index = 0;
        app->call.speculative = 1;
        app_call_start(app, CALL_PREVIEW);
        return;
    }
    if (b->refresh && app->net_joined && !app_call_busy(app) && app->request == REQUEST_NONE &&
        app_games_listed(app) && app->total_known && app_now(app) - b->moved >= 350) {
        app_refresh_list(app);
        return;
    }
    if (!app->dirty && b->idle_done) {
        return;
    }
    if (app_call_busy(app) || app->request != REQUEST_NONE || !app_games_listed(app) ||
        (b->home && b->shelf == SYSTEMS) || b->shelf_error || !app->library.count ||
        app_now(app) - b->moved < 150) {
        return;
    }
    b->idle_done = 0;
    size_t focus = app->library.selected;
    int radius = b->home ? 4 : app->settings.library_view == SKIFF_DETAILED ? 1 : 3;
    if (!app->settings.artwork_prefetch || app->queue.progress_job) {
        radius = 0;
    }
    if (b->home || app->settings.library_view != SKIFF_LIST) {
        size_t considered = 0;
        for (int k = 0; k <= 2 * radius && considered < b->slots; k++) {
            int step = (k + 1) / 2 * (k % 2 ? 1 : -1) * (b->direction < 0 ? -1 : 1);
            if (step < 0 && (size_t)-step > focus) {
                continue;
            }
            size_t index = step < 0 ? focus - (size_t)-step : focus + (size_t)step;
            if (index >= app->library.count) {
                continue;
            }
            if (b->home && (index < app->library.first || index >= app->library.first + 5)) {
                continue;
            }
            considered++;
            if (b->installed) {
                skiff_install_record r;
                if (installed_at(app, index, &r)) {
                    app_art_load(app, r.rom_id, r.cover, 1);
                }
            } else if (app->net_joined) {
                const app_page *page = app_visible_page(app, index);
                size_t at = index % SKIFF_ROMM_PAGE_SIZE;
                if (page && at < page->page.count) {
                    app_art_load(app, page->page.items[at].id, page->page.covers[at], 0);
                }
            }
            if (app_call_busy(app)) {
                return;
            }
        }
    }
    if (!b->installed && app->net_joined && !app->queue.progress_job) {
        app_prefetch_page(app);
    }
    b->idle_done = !app_call_busy(app);
}

static void hint(skiff_app_view *v, unsigned action, const char *label) {
    if (v->hint_count == SKIFF_APP_HINTS_MAX) {
        return;
    }
    skiff_app_hint *h = &v->hints[v->hint_count++];
    h->action = action;
    snprintf(h->label, sizeof h->label, "%s", label);
}
static void option(skiff_app *app, const char *text) {
    skiff_app_view *v = &app->view;
    app_fit(app, text, 158.0f, v->menu[v->menu_count++], sizeof v->menu[0]);
}
static void preference(const skiff_app *app, size_t i, char *out, size_t size) {
    if (i < 4) {
        const char *names[] = {app_words(app, "View", "Vista"),
                               app_words(app, "Prefetch", "Precarga"),
                               app_words(app, "Dynamic colour", "Color dinámico"),
                               app_words(app, "Reduce motion", "Reducir movimiento")};
        const char *values[] = {view_name(app), enabled(app, app->settings.artwork_prefetch),
                                enabled(app, app->settings.dynamic_backgrounds),
                                enabled(app, app->settings.reduced_motion)};
        snprintf(out, size, "%s  /  %s", names[i], values[i]);
    } else if (i == PREF_DETAILS) {
        snprintf(out, size, "%s  /  %s", app_words(app, "Game details", "Detalles del juego"),
                 details_name(app));
    } else if (i == PREF_OFFLINE) {
        snprintf(out, size, "%s  /  %s", app_words(app, "Start offline", "Iniciar sin conexión"),
                 enabled(app, app->settings.start_offline));
    } else {
        snprintf(out, size, "%s",
                 app_words(app, "Clear artwork cache", "Borrar caché de carátulas"));
    }
}
static void game_option(skiff_app *app, app_game_choice choice, const char *label) {
    app->browser.game_menu[app->browser.game_menu_count++] = choice;
    option(app, label);
}

/* A game's Options; the cursor stays on what it was on when a row joins or leaves. */
static void game_menu_view(skiff_app *app) {
    app_browser *b = &app->browser;
    const int had = b->choice < b->game_menu_count;
    const app_game_choice chosen = had ? b->game_menu[b->choice] : GAME_DOWNLOADS;
    b->game_menu_count = 0;
    if (app->offline) {
        game_option(app, GAME_CONNECT, app_words(app, "Connect to RomM", "Conectar a RomM"));
    } else {
        const char *replace = replacement(app);
        if (replace) {
            game_option(app, GAME_REPLACE, replace);
        }
        if (app->has_rom && app_saves_details_offered(app)) {
            game_option(app, GAME_SYNC_SAVE, app_text(app, SKIFF_TEXT_SYNC_SAVE));
        }
        game_option(app, GAME_DOWNLOADS, app_text(app, SKIFF_TEXT_DOWNLOADS));
    }
    char layout[64];
    snprintf(layout, sizeof layout, "%s  /  %s", app_words(app, "Layout", "Diseño"),
             details_name(app));
    game_option(app, GAME_LAYOUT, layout);
    game_option(app, GAME_FILE_INFO, app_text(app, SKIFF_TEXT_TITLE_FILE_INFO));
    for (size_t i = 0; had && i < b->game_menu_count; i++) {
        if (b->game_menu[i] == chosen) {
            app->view.menu_selected = b->choice = i;
        }
    }
}

static void menu_view(skiff_app *app) {
    skiff_app_view *v = &app->view;
    app_browser *b = &app->browser;
    v->menu_selected = b->choice;
    v->menu_ms = b->opened;
    switch (b->panel) {
    case PANEL_NONE:
        return;
    case PANEL_QUICK:
        if (app->offline) {
            option(app, app_words(app, "Installed", "Instalados"));
            option(app, app_text(app, SKIFF_TEXT_SETTINGS));
            option(app, app_words(app, "Connect to RomM", "Conectar a RomM"));
            break;
        }
        option(app, app_words(app, "Home", "Inicio"));
        option(app, shelf_name(app, SYSTEMS));
        option(app, app_words(app, "Installed", "Instalados"));
        option(app, shelf_name(app, FAVOURITES));
        option(app, shelf_name(app, COLLECTIONS));
        char queue[80];
        snprintf(queue, sizeof queue, "%s   %zu", app_text(app, SKIFF_TEXT_DOWNLOADS),
                 app_queue_unfinished(app));
        option(app, queue);
        option(app, app_words(app, "PSP Saves", "Partidas PSP"));
        option(app, app_text(app, SKIFF_TEXT_SETTINGS));
        break;
    case PANEL_BROWSER: {
        char line[80];
        for (size_t i = 0; i < 2; i++) {
            preference(app, i, line, sizeof line);
            option(app, line);
        }
        if (!b->installed) {
            snprintf(line, sizeof line, "%s  /  %s", app_words(app, "System", "Sistema"),
                     b->mixed ? app_words(app, "All", "Todos")
                              : app_platform_label(app->listed_platform));
            option(app, line);
            const char *source =
                app->source == SOURCE_ALL
                    ? app_words(app, "All games", "Juegos")
                    : shelf_name(app, app->source == SOURCE_FAVOURITES ? FAVOURITES : COLLECTIONS);
            snprintf(line, sizeof line, "%s  /  %s", app_words(app, "Source", "Origen"), source);
            option(app, line);
        }
        if (shortcut(app, 0)) {
            option(app, app_words(app, "Play", "Jugar"));
        }
        break;
    }
    case PANEL_PAUSE:
        option(app, app_text(app, SKIFF_TEXT_CANCEL));
        option(app, app_words(app, "Pause downloads & play", "Pausar descargas y jugar"));
        break;
    case PANEL_GAME:
        game_menu_view(app);
        break;
    case PANEL_CLEAR:
        option(app, app_text(app, SKIFF_TEXT_CANCEL));
        option(app, app_words(app, "Clear artwork cache", "Borrar carátulas"));
        break;
    }
}

static void tile(skiff_app *app, skiff_app_row *r, size_t index) {
    const app_browser *b = &app->browser;
    skiff_app_view *v = &app->view;
    int focus = index == v->list.selected;
    const char *title = app_text(app, SKIFF_TEXT_LIBRARY_LOADING);
    const char *path = "";
    uint64_t id = 0, bytes = 0;
    skiff_install_record local;
    r->system = -1;
    if (b->home && b->shelf == SYSTEMS) {
        r->tile = SKIFF_TILE_SYSTEM;
        r->system = system_at(app, index);
        if (r->system < 0) {
            return;
        }
        const skiff_romm_platform *p = &app->platforms[r->system];
        title = p->name[0] ? p->name : app_platform_label(r->system);
        if (focus && p->rom_count) {
            snprintf(v->facts, sizeof v->facts, "%llu %s", (unsigned long long)p->rom_count,
                     app_words(app, "games", "juegos"));
        }
    } else if (b->installed) {
        if (!installed_at(app, index, &local)) {
            return;
        }
        title = local.title[0] ? local.title : local.file_name;
        r->system = app_local_system(local.path);
        id = local.rom_id;
        bytes = local.size;
        path = local.cover;
        r->installed = 1;
        snprintf(r->detail, sizeof r->detail, "%s", app_text(app, SKIFF_TEXT_INSTALLED));
    } else if (!app_games_listed(app)) {
        const skiff_romm_collection *c = &app->collections.items[index];
        title = app_collection_name(app, c);
        size_t used = 0;
        for (size_t i = 0; i < SKIFF_APP_CACHED_PAGES && used < 3; i++) {
            const app_page *p = &app->pages[i];
            if (!p->valid || p->collection_id != c->id ||
                p->filter !=
                    (c->smart ? SKIFF_ROMM_LIST_SMART_COLLECTION : SKIFF_ROMM_LIST_COLLECTION)) {
                continue;
            }
            for (size_t j = 0; j < p->page.count && used < 3; j++) {
                const app_art *cover = app_art_find(app, p->page.items[j].id, p->page.covers[j]);
                if (cover) {
                    r->mosaic[used++] = cover->image;
                }
            }
        }
        r->tile = c->smart ? SKIFF_TILE_SMART : SKIFF_TILE_COLLECTION;
        snprintf(r->detail, sizeof r->detail, "%llu", (unsigned long long)c->rom_count);
        if (focus) {
            snprintf(v->facts, sizeof v->facts, "%s   /   %s %s",
                     c->smart ? app_words(app, "Smart", "Inteligente")
                              : app_words(app, "Collection", "Colección"),
                     r->detail, app_words(app, "across all systems", "en todos los sistemas"));
        }
    } else {
        const app_page *p = app_visible_page(app, index);
        size_t at = index % SKIFF_ROMM_PAGE_SIZE;
        if (p && at < p->page.count) {
            const skiff_romm_rom_summary *rom = &p->page.items[at];
            title = app_rom_name(rom);
            bytes = rom->size;
            id = rom->id;
            r->system = system_of(app, rom->platform_id);
            path = p->page.covers[at];
            const skiff_job *job = app_queue_job_for(app, id);
            if (job && job->id == app->queue.progress_job) {
                r->progress = skiff_ui_progress_percent(&app->queue.progress);
            }
            r->installed = !strcmp(r->detail, app_text(app, SKIFF_TEXT_INSTALLED));
        }
    }
    snprintf(r->badge, sizeof r->badge, "%s", app_platform_label(r->system));
    app_fit(app, title, v->layout == SKIFF_LAYOUT_DETAILED ? 254.0f : 294.0f, r->label,
            sizeof r->label);
    app_fit(app, title, 70.0f, r->caption, sizeof r->caption);
    const app_art *art = app_art_find(app, id, path);
    if (art) {
        r->art = art->image;
    }
    if (focus) {
        if (app->settings.dynamic_backgrounds && b->slots) {
            static const unsigned palettes[] = {0xffac7153U, 0xff805587U, 0xff474eabU, 0xffad547aU,
                                                0xff478655U, 0xff3393a2U, 0xff935690U};
            if (art) {
                v->tint = art->tint;
            } else if (r->system >= 0) {
                v->tint = palettes[r->system];
            }
        }
        app_fit(app, title, 334.0f, v->selection, sizeof v->selection);
        if (r->tile == SKIFF_TILE_GAME && id) {
            char size[32];
            (void)skiff_ui_format_bytes(bytes, app_words(app, ".", ","), size, sizeof size);
            snprintf(v->facts, sizeof v->facts, "%s   /   %s   %s", r->badge, size, r->detail);
        }
    }
}

static void shelf_view(skiff_app *app) {
    app_browser *b = &app->browser;
    skiff_app_view *v = &app->view;
    if (app->batch.step != BATCH_NONE) {
        return;
    }
    v->layout = b->home                                     ? SKIFF_LAYOUT_HOME
                : app->settings.library_view == SKIFF_CARDS ? SKIFF_LAYOUT_CARDS
                : app->settings.library_view == SKIFF_LIST  ? SKIFF_LAYOUT_LIST
                                                            : SKIFF_LAYOUT_DETAILED;
    v->direction = b->home ? b->home_pan : b->direction;
    v->moved_ms = b->moved;
    v->list = *active_list(app);
    if (b->home || b->installed) {
        snprintf(v->title, sizeof v->title, "%s",
                 app->offline ? app_words(app, "Installed · Offline", "Instalados · Sin conexión")
                 : b->home    ? "Skiff"
                              : app_words(app, "Installed", "Instalados"));
        snprintf(v->shelf, sizeof v->shelf, "%s", shelf_name(app, b->shelf));
        if (b->home && b->shelf == SYSTEMS) {
            memcpy(v->preview, b->previews, sizeof v->preview);
        }
        if (b->home && b->shelf == RECENT) {
            for (size_t i = 0; i < 5; i++) {
                snprintf(v->preview[i], sizeof v->preview[i], "%s",
                         app_platform_label(system_at(app, i)));
            }
        }
        if (b->home && b->shelf == FAVOURITES && app->collections_known) {
            for (size_t i = 0; i < 5 && i < app->collections.count; i++) {
                app_fit(app, app->collection_labels[i], 64.0f, v->preview[i], sizeof v->preview[i]);
            }
        }
        if (b->shelf + 1 < SHELF_COUNT) {
            snprintf(v->next_shelf, sizeof v->next_shelf, "%s",
                     shelf_name(app, (app_shelf)(b->shelf + 1)));
        }
    } else if (b->mixed && !app->collection_open) {
        snprintf(v->title, sizeof v->title, "%s",
                 shelf_name(app, app->source == SOURCE_COLLECTIONS ? COLLECTIONS : FAVOURITES));
    }
    if (b->installed || (b->home && b->shelf == SYSTEMS)) {
        v->line_count = 0;
        v->row_count = 0;
        if (!v->list.count) {
            snprintf(v->lines[v->line_count++], SKIFF_TEXT_MAX, "%s",
                     app->offline
                         ? app_words(app, "No installed games. Connect to RomM to download.",
                                     "No hay juegos instalados. Conecta a RomM para descargar.")
                         : app_words(app, "No supported systems found in RomM.",
                                     "No hay sistemas compatibles en RomM."));
        } else {
            size_t left = v->list.count - v->list.first;
            v->row_count = left < v->list.rows ? left : v->list.rows;
        }
    }
    if (!v->list.count && app_games_listed(app) && !b->installed && app->total_known && b->mixed &&
        (app->source == SOURCE_FAVOURITES || app->collection_open)) {
        v->line_count = 1;
        snprintf(v->lines[0], SKIFF_TEXT_MAX, "%s",
                 app->collection_open
                     ? app_words(app, "No supported games in this collection.",
                                 "No hay juegos compatibles en esta colección.")
                     : app_words(app, "Star a supported game in RomM to see it here.",
                                 "Añade juegos compatibles a tus favoritos en RomM."));
    }
    if (b->shelf_error) {
        v->row_count = 0;
        v->line_count = 1;
        snprintf(v->lines[0], SKIFF_TEXT_MAX, "%s",
                 app_words(app, "Could not load favourites. Confirm to retry.",
                           "Error al cargar favoritos. Confirma para reintentar."));
    }
    for (size_t i = 0; i < v->row_count; i++) {
        tile(app, &v->rows[i], v->list.first + i);
    }
    if (b->home) {
        char size[32] = "";
        if (app->free_known) {
            (void)skiff_ui_format_bytes(app->free_bytes, app_words(app, ".", ","), size,
                                        sizeof size);
        }
        snprintf(v->status, sizeof v->status, "%zu %s    %s", app_queue_unfinished(app),
                 app_text(app, SKIFF_TEXT_DOWNLOADS), size);
    } else if (v->list.count) {
        snprintf(v->status, sizeof v->status, "%zu / %zu", v->list.selected + 1, v->list.count);
    }
    v->hint_count = 0;
    if (v->row_count || b->shelf_error ||
        (!app_games_listed(app) && (app_collections_denied(app) || app->collections_error))) {
        hint(v, SKIFF_UI_ACTION_CONFIRM,
             b->shelf_error || (!app_games_listed(app) && app->collections_error)
                 ? app_text(app, SKIFF_TEXT_RETRY)
             : !app_games_listed(app) && app_collections_denied(app)
                 ? app_text(app, SKIFF_TEXT_PAIR_AGAIN)
                 : app_words(app, "Open", "Abrir"));
    }
    if (!b->home || v->row_count) {
        hint(v, SKIFF_UI_ACTION_MENU,
             b->home ? app_words(app, "See all", "Ver todo") : app_words(app, "View", "Vista"));
    }
    if (!b->home && !b->installed && app_batch_offered(app)) {
        hint(v, SKIFF_UI_ACTION_START, app_text(app, SKIFF_TEXT_DOWNLOAD_ALL));
    } else {
        hint(v, SKIFF_UI_ACTION_EXTRA,
             app->offline ? app_words(app, "Connect", "Conectar")
                          : app_text(app, SKIFF_TEXT_DOWNLOADS));
    }
    hint(v, SKIFF_UI_ACTION_SELECT, app_words(app, "Menu", "Menú"));
    if (!b->home) {
        hint(v, SKIFF_UI_ACTION_BACK, app_text(app, SKIFF_TEXT_BACK));
    }
}

void app_browser_view(skiff_app *app) {
    skiff_app_view *v = &app->view;
    v->motion = !app->settings.reduced_motion;
    if (app->settings.dynamic_backgrounds && app->browser.slots) {
        v->tint = 0xff997040U;
    }
    if (app_offline_available(app)) {
        hint(v, SKIFF_UI_ACTION_EXTRA, app_words(app, "Play offline", "Jugar sin conexión"));
    }
    if (v->screen == SKIFF_APP_SCREEN_LIBRARY) {
        shelf_view(app);
        if (app->queue.progress_job) {
            v->transfer = skiff_ui_progress_percent(&app->queue.progress);
            v->has_transfer = 1;
        }
    }
    if (v->screen == SKIFF_APP_SCREEN_SAVE_CHOICE && v->table_count &&
        v->tables[0].row_count == 2) {
        for (size_t i = 0; i < 2; i++) {
            skiff_app_table_row *row = &v->tables[0].rows[i];
            char source[SKIFF_APP_CELL_MAX];
            app_fit(app, row->cells[3], 199.0f, source, sizeof source);
            snprintf(row->cells[3], sizeof row->cells[3], "%s", source);
        }
    }
    if (v->screen == SKIFF_APP_SCREEN_SAVES) {
        snprintf(v->title, sizeof v->title, "%s", app_words(app, "PSP Saves", "Partidas PSP"));
    }
    if (v->screen == SKIFF_APP_SCREEN_SETTINGS) {
        for (size_t i = 0; i < PREF_COUNT; i++) {
            skiff_app_row *r = &v->rows[v->row_count++];
            preference(app, i, r->label, sizeof r->label);
            r->new_group =
                i == PREF_LIBRARY || i == PREF_COLOUR || i == PREF_CLEAR || i == PREF_OFFLINE;
        }
        v->list.count = v->row_count;
        const char *sections[] = {app_words(app, "Connection", "Conexión"),
                                  "",
                                  app_words(app, "Saves", "Partidas"),
                                  app_words(app, "Downloads", "Descargas"),
                                  app_words(app, "Library", "Biblioteca"),
                                  "",
                                  app_words(app, "Appearance", "Apariencia"),
                                  "",
                                  "",
                                  app_words(app, "Storage", "Espacio"),
                                  app_words(app, "Startup", "Inicio")};
        for (size_t i = 0; i < sizeof sections / sizeof sections[0]; i++) {
            snprintf(v->rows[i].badge, sizeof v->rows[i].badge, "%s", sections[i]);
        }
    }
    if (v->screen == SKIFF_APP_SCREEN_DETAILS) {
        const app_art *art = app_art_find(app, app->rom.summary.id, app->rom.cover_path);
        if (art && app->settings.dynamic_backgrounds) {
            v->tint = art->tint;
        }
        snprintf(v->status, sizeof v->status, "%s",
                 app_platform_label(app->browser.installed
                                        ? app_local_system(app->browser.location)
                                        : system_of(app, app->rom.summary.platform_id)));
        v->hint_count = 0;
        app_primary action = app_primary_action(app);
        if (action != PRIMARY_NONE) {
            hint(v, SKIFF_UI_ACTION_CONFIRM, app_primary_label(app, action));
        }
        /* Wait for the complete menu so an incoming Update or Sync save
         * cannot replace Downloads under the player's cursor. */
        if (app->has_rom || app->browser.local_detail) {
            hint(v, SKIFF_UI_ACTION_MENU, app_words(app, "Options", "Opciones"));
        }
        hint(v, SKIFF_UI_ACTION_EXTRA,
             app->offline ? app_words(app, "Connect", "Conectar")
                          : app_text(app, SKIFF_TEXT_DOWNLOADS));
        hint(v, SKIFF_UI_ACTION_BACK, app_text(app, SKIFF_TEXT_BACK));
    }
    app_browser *b = &app->browser;
    if (v->tint != b->tint) {
        b->previous_tint = b->tint;
        b->tint = v->tint;
        b->tinted_ms = app_now(app);
    }
    v->previous_tint = b->previous_tint;
    v->tinted_ms = b->tinted_ms;
    v->shelf_ms = b->shelf_ms;
    menu_view(app);
    if (v->menu_count && b->choice >= v->menu_count) {
        v->menu_selected = b->choice = 0;
    }
    if (app->launch.pending) {
        v->hint_count = 0;
        hint(v, SKIFF_UI_ACTION_BACK, app_text(app, SKIFF_TEXT_CANCEL));
    }
}
