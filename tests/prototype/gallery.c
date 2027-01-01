/* Capture the actual 8888 frame before the swap, without a desktop window or a server. */
#include <malloc.h>
#include <pspkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include "app_psp.h"

static skiff_psp_app console;
static skiff_app_view scene;
static skiff_cover art[5];

static int capture(const char *name) {
    skiff_psp_ui_begin_frame(&console.ui);
    skiff_psp_draw_view(&console, &scene);
    skiff_psp_ui_end_frame(&console.ui);
    const uint32_t *frame = skiff_psp_ui_drawn_frame(&console.ui);
    char path[80];
    snprintf(path, sizeof path, "ms0:/skiff-%s.rgba", name);
    FILE *file = fopen(path, "wb");
    if (!file) {
        return 0;
    }
    int ok = 1;
    for (int y = 0; y < 272; y++) {
        if (fwrite(frame + 512 * y, 4, 480, file) != 480) {
            ok = 0;
        }
    }
    if (fclose(file)) {
        ok = 0;
    }
    skiff_psp_ui_present(&console.ui);
    return ok;
}

/* Five miniature landscape prints with a low sun and overlapping hills. */
static void landscape(skiff_cover *c, int n) {
    c->width = 160;
    c->height = (uint16_t)(n == 1 ? 160 : n == 3 ? 112 : 220);
    for (int y = 0; y < c->height; y++) {
        for (int x = 0; x < 160; x++) {
            int h = y * 220 / c->height;
            int dx = x - 48 - 13 * n, dy = h - 81;
            int ridge = (x + 19 * n) % 120 - 60;
            unsigned r = (unsigned)(31 + 32 * n + h / 2), g = (unsigned)(49 + 12 * n + h / 2),
                     b = (unsigned)(116 + 24 * n - h / 3);
            if (dx * dx + dy * dy < 1225) {
                r = 255;
                g = 213;
                b = 125;
            }
            if (h > 92 + ridge * ridge / 80) {
                r = 56;
                g = 119;
                b = 131;
            }
            if (h > 123 + (x + 13 * n) % 90 / 2) {
                r = 38;
                g = 72;
                b = 99;
            }
            if (h > 160 + (160 - x) / 6) {
                r = 17;
                g = 36;
                b = 50;
            }
            c->pixels[160 * y + x] = skiff_cover_rgb565((uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    }
}
/* An in-memory RomM page behind the normal transport contract. No network
 * or auth provider is involved. Exercise the PSP caller and portable browser. */
static unsigned games;
static int with_art;
/* A synthetic 2 x 2 PNG, also used by the host browser test. */
static const unsigned char COVER_PNG[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D,
    0x24, 0x00, 0x00, 0x00, 0x13, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
    0x1F, 0x0C, 0x81, 0x34, 0x08, 0x30, 0x00, 0x00, 0x48, 0xC9, 0x08, 0xF8, 0xC5, 0x34, 0xFD, 0x05,
    0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
static skiff_err page(skiff_transport *self, const skiff_http_request *request,
                      skiff_http_response *response) {
    (void)self;
    if (strstr(request->url, SKIFF_ROMM_COVER_PREFIX) && request->on_body) {
        response->status = 200;
        return request->on_body(request->body_ctx, COVER_PNG, sizeof COVER_PNG);
    }
    const char *offset = strstr(request->url, "&offset=");
    if (!offset || !request->on_body) {
        return SKIFF_ERR_INVALID_ARG;
    }
    unsigned start = (unsigned)strtoul(offset + 8, NULL, 10);
    static char json[6144];
    size_t used = (size_t)snprintf(json, sizeof json, "{\"total\":%u,\"offset\":%u,\"items\":[",
                                   games, start);
    for (unsigned i = start; i < games && i - start < SKIFF_ROMM_PAGE_SIZE; i++) {
        char extra[128] = "";
        if (with_art) {
            snprintf(extra, sizeof extra,
                     ",\"path_cover_small\":\"" SKIFF_ROMM_COVER_PREFIX "art/%u.png?v=1\"", i + 1);
        }
        used +=
            (size_t)snprintf(json + used, sizeof json - used,
                             "%s{\"id\":%u,\"platform_id\":1,\"name\":\"Harbor "
                             "%u\",\"fs_name\":\"Harbor %u.iso\",\"fs_size_bytes\":1073741824%s}",
                             i == start ? "" : ",", i + 1, i + 1, i + 1, extra);
    }
    memcpy(json + used, "]}", 3);
    response->status = 200;
    return request->on_body(request->body_ctx, (const unsigned char *)json, used + 2);
}
static void release(skiff_transport *self) { (void)self; }
static int settle(skiff_app *app) {
    for (int i = 0; i < 300; i++) {
        skiff_app_update(app, 0);
        if (!app_call_busy(app) && app->request == REQUEST_NONE) {
            return app->screen == SKIFF_APP_SCREEN_LIBRARY;
        }
        sceKernelDelayThread(5000);
    }
    return 0;
}
/* Render the real setup views without attempting a connection or creating
 * a usable pairing. Keep the expiry label stable across emulator speeds. */
static int setup_frames(skiff_app *app) {
    app_set_screen(app, SKIFF_APP_SCREEN_SERVER);
    app_view_build(app);
    scene = app->view;
    if (!capture("app-welcome")) {
        return 0;
    }
    app_pairing *pair = &app->pairing;
    pair->active = 1;
    strcpy(pair->pairing.user_code, "SKIFF234");
    strcpy(pair->pairing.verification_url_complete,
           "https://gallery.invalid/device?user_code=SKIFF234");
    if (skiff_ui_qr_encode(pair->pairing.verification_url_complete, &pair->qr) != SKIFF_OK) {
        return 0;
    }
    app_set_screen(app, SKIFF_APP_SCREEN_PAIR);
    pair->pairing.expires_in_s = 300;
    pair->started_ms = app_now(app) - 500;
    app_view_build(app);
    scene = app->view;
    int ok = capture("app-pair");
    memset(pair, 0, sizeof *pair);
    return ok;
}

/* Sample actual LCD pixels throughout a 4 -> 5 -> 4 move, including the
 * first frame. The first three cards must remain fixed in both directions. */
static uint32_t stationary_cards(unsigned elapsed) {
    scene.now_ms = scene.moved_ms + elapsed;
    scene.shelf_ms = 0;
    scene.tint = 0; /* The background colour follows focus even between stationary cards. */
    skiff_psp_ui_begin_frame(&console.ui);
    skiff_psp_draw_view(&console, &scene);
    skiff_psp_ui_end_frame(&console.ui);
    const uint32_t *frame = skiff_psp_ui_drawn_frame(&console.ui);
    uint32_t pixels = 2166136261U;
    for (int y = 60; y < 175; y++) {
        for (int x = 0; x < 280; x++) {
            pixels = (pixels ^ frame[512 * y + x]) * 16777619U;
        }
    }
    skiff_psp_ui_present(&console.ui);
    return pixels;
}

static int systems_motion(skiff_app *app) {
    app->settings.reduced_motion = 0;
    for (int i = 0; i < 3; i++) {
        skiff_app_update(app, SKIFF_UI_ACTION_RIGHT);
    }
    scene = app->view;
    const uint32_t reference = stationary_cards(160);
    for (int step = 0; step < 2; step++) {
        skiff_app_update(app, step ? SKIFF_UI_ACTION_LEFT : SKIFF_UI_ACTION_RIGHT);
        scene = app->view;
        if (!scene.motion || scene.list.first || scene.list.selected != (step ? 3U : 4U)) {
            return 0;
        }
        for (unsigned ms = 0; ms <= 160; ms += 20) {
            if (stationary_cards(ms) != reference) {
                printf("Unexpected shelf motion at %u ms, step %d\n", ms, step);
                return 0;
            }
        }
    }
    printf("Home stationary cards OK in both directions\n");
    app->settings.reduced_motion = 1;
    skiff_app_update(app, SKIFF_UI_ACTION_PAGE_DOWN);
    scene = app->view;
    if (scene.list.selected != 6 || !capture("app-handhelds")) {
        return 0;
    }
    skiff_app_update(app, SKIFF_UI_ACTION_RIGHT);
    return app->view.list.selected == 0;
}

/* The last two hints must not slide left while the first two are unavailable. */
static uint32_t details_footer(void) {
    skiff_psp_ui_begin_frame(&console.ui);
    skiff_psp_draw_view(&console, &scene);
    skiff_psp_ui_end_frame(&console.ui);
    const uint32_t *frame = skiff_psp_ui_drawn_frame(&console.ui);
    uint32_t pixels = 2166136261U;
    for (int y = 255; y < SKIFF_PSP_UI_SCREEN_HEIGHT; ++y) {
        for (int x = 240; x < SKIFF_PSP_UI_SCREEN_WIDTH; ++x) {
            pixels = (pixels ^ frame[SKIFF_PSP_UI_BUFFER_WIDTH * y + x]) * 16777619U;
        }
    }
    skiff_psp_ui_present(&console.ui);
    return pixels;
}

static int stable_details_footer(void) {
    if (scene.hint_count != 4 || scene.hints[2].action != SKIFF_UI_ACTION_EXTRA ||
        scene.hints[3].action != SKIFF_UI_ACTION_BACK) {
        return 0;
    }
    const uint32_t ready = details_footer();
    scene.hints[0] = scene.hints[2];
    scene.hints[1] = scene.hints[3];
    scene.hint_count = 2;
    const uint32_t loading = details_footer();
    scene.hint_count = 0;
    return ready == loading && ready != details_footer();
}

static int layouts(skiff_app *app, const char *scenario) {
    static const char *const names[] = {"classic", "showcase", "compact"};
    for (unsigned i = 0; i < 3; i++) {
        app->settings.details_view = (skiff_details_view)i;
        app_details_forget_description(app);
        app_view_build(app);
        scene = app->view;
        char name[64];
        snprintf(name, sizeof name, "details-%s-%s", names[i], scenario);
        if ((!strcmp(scenario, "long") && !scene.more_below) || !capture(name)) {
            return 0;
        }
        if (!i && !strcmp(scenario, "download") && !capture("details")) {
            return 0;
        }
    }
    app->settings.details_view = SKIFF_DETAILS_CLASSIC;
    app_details_forget_description(app);
    return 1;
}

static int online_layouts(skiff_app *app) {
    app_set_screen(app, SKIFF_APP_SCREEN_DETAILS);
    app->config.language = SKIFF_LANGUAGE_ENGLISH;
    skiff_romm_rom_metadata *m = &app->rom.metadata;
    m->release_year = 2006;
    m->genre_count = 1;
    strcpy(m->genres[0], "Adventure");
    strcpy(m->players, "1-2");
    strcpy(m->developer, "Beacon Studio");
    strcpy(m->description, "The lighthouse has gone dark. Sail across the bay, follow the old "
                           "charts and bring the fleet home before the storm arrives.");
    app->has_server = 1;
    strcpy(app->settings.scopes, "assets.read,assets.write,devices.read,devices.write");
    strcpy(app->settings.device_id, "00000000-0000-4000-8000-0000000000aa");
    app->rom.summary.save_layout = SKIFF_ROMM_SAVE_LAYOUT_FOLDER_PREFIX;
    strcpy(app->rom.summary.save_target, "SKIF00011");
    app->saves->shown->count = 1;
    app_save_game *save = &app->saves->shown->games[0];
    *save = (app_save_game){.rom_id = app->rom.summary.id, .decided = 1};
    strcpy(save->save_target, app->rom.summary.save_target);
    save->decision.action = SKIFF_SAVES_IN_SYNC;
    char state[SKIFF_TEXT_MAX];
    if (!app_saves_details_line(app, state)) {
        return 0;
    }
    if (app_primary_action(app) != PRIMARY_PLAY || !layouts(app, "installed")) {
        return 0;
    }
    app->config.language = SKIFF_LANGUAGE_SPANISH;
    app->browser.panel = PANEL_GAME;
    app_view_build(app);
    scene = app->view;
    if (!capture("details-options-es")) {
        return 0;
    }
    app->browser.panel = PANEL_NONE;
    strcpy(m->genres[0], "Aventura");
    strcpy(m->description, "El faro se ha apagado. Cruza la bahía y guía a la flota de regreso "
                           "antes de que llegue la tormenta.");
    app->launch.missing = 1;
    if (app_primary_action(app) != PRIMARY_MISSING || !layouts(app, "es")) {
        return 0;
    }
    app->launch.missing = 0;
    app->config.language = SKIFF_LANGUAGE_ENGLISH;
    strcpy(m->genres[0], "Adventure");
    strcpy(m->description, "The lighthouse has gone dark. Sail across the bay, follow the old "
                           "charts and bring the fleet home before the storm arrives.");
    app->browser.installed = 0;
    app->rom.summary.id = 42;
    app->rom.summary.size = app->rom.files[0].size = 612U * 1024 * 1024;
    app->cover_key =
        skiff_cover_key_of(app->romm.base_url, app->rom.summary.id, app->rom.cover_path);
    if (app_primary_action(app) != PRIMARY_DOWNLOAD || !layouts(app, "download")) {
        return 0;
    }
    strcpy(app->rom.summary.name,
           "Harbor Lights: The Mystery of the Last Lighthouse on the Northern Islands");
    strcpy(m->description,
           "The lighthouse has gone dark. Sail across the bay, follow the old charts and bring the "
           "fleet home before the storm arrives. "
           "Each island has its own harbor, its own weather and a piece of the lost chart. Learn "
           "to read the tide and find the route through the reefs. "
           "At night the currents change and the stars are your only guide. Find a safe place to "
           "anchor before heading out in search of the missing crew. "
           "The last ship was seen near the old signal tower. Climb the stairs to the lantern "
           "room, repair the broken lens and turn the beam towards the channel. "
           "Listen for three short blasts of the foghorn before guiding the fishing boats back to "
           "the harbor.");
    if (!layouts(app, "long")) {
        return 0;
    }
    app->has_cover = 0;
    memset(m, 0, sizeof *m);
    strcpy(app->rom.summary.name, "Harbor Lights");
    return layouts(app, "missing");
}

/* Reuse the resident window and the gallery's original landscape prints. Never
 * create a file or submit Play. Only the firmware capability flags are modelled. */
static int launcher_frames(skiff_app *app) {
    app->config.launch_psp = 1;
    app->settings.library_view = SKIFF_CARDS;
    snprintf(app->settings.server_url, sizeof app->settings.server_url, "https://gallery.invalid");
    static const char *names[] = {"Harbor Lights", "New Horizons", "Cape North", "West Wind",
                                  "Cove"};
    for (unsigned i = 0; i < 5; ++i) {
        skiff_install_record r = {.rom_id = 11 + i, .size = 1073741824, .installed_ms = 5 - i};
        snprintf(r.title, sizeof r.title, "%s", names[i]);
        snprintf(r.file_name, sizeof r.file_name, "%s.iso", names[i]);
        snprintf(r.path, sizeof r.path, "games:/%s.iso", names[i]);
        snprintf(r.cover, sizeof r.cover, SKIFF_ROMM_COVER_PREFIX "art/%u.png?v=1", i + 11);
        const app_art *slot = app_art_find(app, r.rom_id, r.cover);
        if (slot) {
            landscape(slot->image, (int)i);
            skiff_psp_ui_publish(slot->image);
        }
        if (skiff_install_manifest_record(app->manifest, &r) != SKIFF_OK) {
            return 0;
        }
    }
    app->browser.index_valid = 0;
    app_offline(app);
    if (!settle(app)) {
        return 0;
    }
    scene = app->view;
    if (!capture("app-offline")) {
        return 0;
    }
    skiff_app_update(app, SKIFF_UI_ACTION_MENU);
    scene = app->view;
    if (!capture("app-shortcut")) {
        return 0;
    }
    skiff_app_update(app, SKIFF_UI_ACTION_BACK);
    skiff_app_update(app, SKIFF_UI_ACTION_CONFIRM);
    scene = app->view;
    if (!layouts(app, "offline")) {
        return 0;
    }
    app_view_build(app);
    scene = app->view;
    if (app_primary_action(app) != PRIMARY_PLAY || !capture("app-play") ||
        !stable_details_footer()) {
        return 0;
    }
    app->config.language = SKIFF_LANGUAGE_SPANISH;
    app_view_build(app);
    scene = app->view;
    if (!capture("app-play-es") || !stable_details_footer()) {
        return 0;
    }
    /* Model a delayed online save negotiation without sending a request. */
    app->offline = 0;
    app->has_rom = 1;
    app->browser.local_detail = 0;
    app->installer = skiff_install_find_installer(SKIFF_APP_PLATFORM_SLUG);
    app->rom.summary.platform_id = app->platforms[0].id;
    app->rom.file_count = app->rom.stored_count = 1;
    app->rom.files[0] =
        (skiff_romm_file){.id = 1, .file_name = "Harbor Lights.iso", .size = app->rom.summary.size};
    app->saves->one.rom_id = app->rom.summary.id;
    app->saves->one_origin = SAVES_FROM_DETAILS;
    app->saves->want_one = 1;
    app_view_build(app);
    scene = app->view;
    if (!scene.save_wait || scene.hint_count != 1 || !capture("app-save-wait-es")) {
        return 0;
    }
    app->saves->want_one = 0;
    /* This gallery has no job queue. Show the same warning as the field probe. */
    app_show_text(app, SKIFF_TEXT_TITLE_NOTICE, "El archivo instalado ha cambiado o está dañado.",
                  MESSAGE_BACK, SKIFF_APP_SCREEN_DETAILS);
    app_view_build(app);
    scene = app->view;
    return scene.screen == SKIFF_APP_SCREEN_MESSAGE && scene.line_count == 1 &&
           strstr(scene.lines[0], "dañado") && capture("app-damaged-es") && online_layouts(app);
}

static int browse(void) {
    static const skiff_transport_ops ops = {.perform = page, .destroy = release};
    static skiff_transport transport = {.ops = &ops};
    skiff_app_config config = skiff_psp_app_config(&console);
    skiff_app_env env = skiff_psp_app_env(&console);
    if (skiff_app_create(&config, &env, &console.app) != SKIFF_OK) {
        return 0;
    }
    skiff_app *app = console.app;
    if (skiff_install_manifest_create(&app->manifest) != SKIFF_OK) {
        return 0;
    }
    app->transport = &transport;
    if (skiff_romm_client_init(&app->romm, &transport, "https://gallery.invalid", "fixture") !=
        SKIFF_OK) {
        return 0;
    }
    app->net_joined = 1;
    app->settings.dynamic_backgrounds = 1;
    app->settings.reduced_motion = 1;
    if (!setup_frames(app)) {
        return 0;
    }
    for (int i = 0; i < APP_PLATFORM_COUNT; i++) {
        app->platforms[i].id = (uint64_t)i + 1;
        snprintf(app->platforms[i].name, sizeof app->platforms[i].name, "%s",
                 app_platform_label(i));
    }
    app_list_platform(app, 0);
    const unsigned counts[] = {10, 100, 1000, 10000};
    for (size_t n = 0; n < 4; n++) {
        games = counts[n];
        memset(app->pages, 0, sizeof app->pages);
        app->browser.system_pos[0] = 0;
        printf("Starting %u games\n", games);
        app->platforms[0].rom_count = games;
        app_home(app, SYSTEMS);
        skiff_app_update(app, 0);
        if (app->view.row_count != 5) {
            return 0;
        }
        if (n == 3) {
            scene = app->view;
            if (!capture("app-systems") || !systems_motion(app)) {
                return 0;
            }
        }
        skiff_app_update(app, SKIFF_UI_ACTION_CONFIRM);
        if (!settle(app) || app->library.count != games) {
            return 0;
        }
        skiff_app_update(app, SKIFF_UI_ACTION_LEFT);
        if (!settle(app) || app->library.selected != games - 1) {
            return 0;
        }
        skiff_app_update(app, SKIFF_UI_ACTION_RIGHT);
        for (int j = 0; j < 20; j++) {
            skiff_app_update(app, SKIFF_UI_ACTION_PAGE_DOWN);
        }
        if (!settle(app) || app->library.selected != (games <= 100 ? games - 1 : 100)) {
            return 0;
        }
        printf("Gallery %u games, selection %u, heap %u, art slots %u\n", games,
               (unsigned)app->library.selected, (unsigned)mallinfo().uordblks,
               (unsigned)app->browser.slots);
        if (n == 3) {
            scene = app->view;
            if (!capture("app-library")) {
                return 0;
            }
            skiff_app_update(app, SKIFF_UI_ACTION_SELECT);
            scene = app->view;
            if (!capture("app-menu")) {
                return 0;
            }
            skiff_app_update(app, SKIFF_UI_ACTION_BACK);
            skiff_app_update(app, SKIFF_UI_ACTION_MENU);
            scene = app->view;
            if (!capture("app-options")) {
                return 0;
            }
            skiff_app_update(app, SKIFF_UI_ACTION_BACK);
            app->config.language = SKIFF_LANGUAGE_SPANISH;
            for (int mode = 0; mode < 3; mode++) {
                app->settings.library_view = mode == 0   ? SKIFF_LIST
                                             : mode == 1 ? SKIFF_DETAILED
                                                         : SKIFF_CARDS;
                app_browser_lists(app);
                app->dirty = 1;
                skiff_app_update(app, 0);
                if (app->library.selected != 100) {
                    return 0;
                }
                scene = app->view;
                if (!capture(mode == 0   ? "app-list-es"
                             : mode == 1 ? "app-detailed-es"
                                         : "app-cards-es")) {
                    return 0;
                }
            }
            skiff_app_update(app, SKIFF_UI_ACTION_SELECT);
            for (int j = 0; j < 7; j++) {
                skiff_app_update(app, SKIFF_UI_ACTION_DOWN);
            }
            skiff_app_update(app, SKIFF_UI_ACTION_CONFIRM);
            scene = app->view;
            if (!capture("app-settings-es")) {
                return 0;
            }
            app->config.language = SKIFF_LANGUAGE_ENGLISH;
            app_view_build(app);
            scene = app->view;
            if (!capture("app-settings")) {
                return 0;
            }
            app->connect = CONNECT_DONE;
            skiff_app_update(app, SKIFF_UI_ACTION_BACK);
        }
        skiff_app_update(app, SKIFF_UI_ACTION_BACK);
        if (app->view.layout != SKIFF_LAYOUT_HOME) {
            return 0;
        }
    }
    /* Back through the real request and PNG decoder. Jump during a load,
     * then traverse enough distinct keys to evict the entire original window. */
    with_art = 1;
    app->settings.artwork_prefetch = 1;
    app->browser.system_pos[0] = 10;
    memset(app->pages, 0, sizeof app->pages);
    skiff_app_update(app, SKIFF_UI_ACTION_CONFIRM);
    if (!settle(app)) {
        return 0;
    }
    for (unsigned pass = 0; pass < 3; pass++) {
        app->browser.moved = app_now(app) - 200;
        skiff_app_update(app, 0);
        if (!settle(app)) {
            return 0;
        }
        size_t selected = app->library.selected;
        char path[96];
        snprintf(path, sizeof path, SKIFF_ROMM_COVER_PREFIX "art/%u.png?v=1",
                 (unsigned)selected + 1);
        const app_art *focus = app_art_find(app, selected + 1, path);
        if (!focus || focus->image != app->view.rows[selected - app->library.first].art) {
            return 0;
        }
        if (pass == 2) {
            break;
        }
        unsigned move = pass == 0 ? SKIFF_UI_ACTION_RIGHT : SKIFF_UI_ACTION_LEFT;
        skiff_app_update(app, move);
        app->browser.moved = app_now(app) - 200;
        skiff_app_update(app, 0);
        for (int i = 1; i < 10; i++) {
            skiff_app_update(app, move);
        }
        if (!settle(app)) {
            return 0;
        }
    }
    printf("Artwork loads %u disk hits %u evictions %u final selection %u\n", app->browser.loads,
           app->browser.disk_hits, app->browser.evictions, (unsigned)app->library.selected);
    return app->browser.evictions >= 7 && app->library.selected == 10 && launcher_frames(app);
}
int main(void) {
    static skiff_psp_dialog dialog;
    if (skiff_psp_app_start(&console, "ms0:/PSP/GAME/SkiffGallery/EBOOT.PBP", &dialog) !=
        SKIFF_OK) {
        return 1;
    }
    skiff_app_view *v = &scene;
    v->screen = SKIFF_APP_SCREEN_LIBRARY;
    static const char *const titles[] = {"Jet Harbor",   "Nightfall",  "Solstice",
                                         "Summer Rally", "Signal",     "A Long Way Home",
                                         "Cinder",       "Arctic Run", "Far Shores"};
    static const char *const systems[] = {"PSP", "PS1", "NES", "SNES", "GB", "GBC", "GBA"};
    for (int i = 0; i < 9; i++) {
        skiff_app_row *r = &v->rows[i];
        snprintf(r->label, sizeof r->label, "%s", titles[i]);
        snprintf(r->caption, sizeof r->caption, "%.9s", titles[i]);
        snprintf(r->badge, sizeof r->badge, "%s", systems[i % 7]);
        r->system = i % 7;
        if (i < 5) {
            landscape(&art[i], i);
            skiff_psp_ui_publish(&art[i]);
            r->art = &art[i];
        }
    }
    v->rows[0].installed = 1;
    v->rows[1].progress = 47;
    v->row_count = 5;
    skiff_ui_list_init(&v->list, 386, 5);
    skiff_ui_list_select(&v->list, 2);
    strcpy(v->title, "Skiff");
    strcpy(v->status, "2 downloads     12.4 GB");
    strcpy(v->selection, "Solstice");
    strcpy(v->facts, "NES   /   256 KB");
    v->hint_count = 4;
    v->hints[0] = (skiff_app_hint){SKIFF_UI_ACTION_CONFIRM, "Details"};
    v->hints[1] = (skiff_app_hint){SKIFF_UI_ACTION_MENU, "See all"};
    v->hints[2] = (skiff_app_hint){SKIFF_UI_ACTION_EXTRA, "Downloads"};
    v->hints[3] = (skiff_app_hint){SKIFF_UI_ACTION_SELECT, "Menu"};
    v->tint = 0xff99468bU;
    v->layout = SKIFF_LAYOUT_HOME;
    strcpy(v->shelf, "Recently installed");
    strcpy(v->next_shelf, "Systems");
    for (int i = 0; i < 5; i++) {
        strcpy(v->preview[i], systems[i]);
    }
    v->has_transfer = 1;
    v->transfer = 47;
    int ok = capture("home");
    unsigned peak = 0, total = 0;
    for (unsigned i = 0; i < 120; i++) {
        unsigned begin = sceKernelGetSystemTimeLow();
        skiff_psp_ui_begin_frame(&console.ui);
        skiff_psp_draw_view(&console, v);
        skiff_psp_ui_end_frame(&console.ui);
        unsigned elapsed = sceKernelGetSystemTimeLow() - begin;
        total += elapsed;
        if (elapsed > peak) {
            peak = elapsed;
        }
        skiff_psp_ui_present(&console.ui);
    }
    printf("Home draw 120 frames, mean %u us, peak %u us, texture pool %u bytes\n", total / 120,
           peak, (unsigned)(8 * sizeof(skiff_cover)));
    memset(v->preview, 0, sizeof v->preview);
    strcpy(v->shelf, "Favourites");
    strcpy(v->next_shelf, "Collections");
    ok &= capture("favourites");
    static const char *const menu[] = {"Home",        "Systems",   "Installed", "Favourites",
                                       "Collections", "Downloads", "PSP Saves", "Settings"};
    for (int i = 0; i < 8; i++) {
        strcpy(v->menu[i], menu[i]);
    }
    v->menu_count = 8;
    v->menu_selected = 3;
    ok &= capture("menu");
    v->menu_count = 0;
    v->has_transfer = 0;
    strcpy(v->title, "Favourites");
    v->hints[3] = (skiff_app_hint){SKIFF_UI_ACTION_BACK, "Back"};
    strcpy(v->status, "3 / 386");
    strcpy(v->hints[1].label, "View");
    v->layout = SKIFF_LAYOUT_CARDS;
    ok &= capture("cards");
    v->row_count = 9;
    v->list.rows = 9;
    v->layout = SKIFF_LAYOUT_DETAILED;
    ok &= capture("detailed");
    v->layout = SKIFF_LAYOUT_LIST;
    ok &= capture("list");
    v->layout = SKIFF_LAYOUT_DEFAULT;
    v->has_list = 1;

    v->has_list = 0;
    v->row_count = 5;
    v->layout = SKIFF_LAYOUT_HOME;
    strcpy(v->title, "Skiff");
    strcpy(v->shelf, "Systems");
    strcpy(v->status, "2 downloads     12.4 GB");
    strcpy(v->hints[0].label, "Open");
    strcpy(v->hints[1].label, "See all");
    v->hints[3] = (skiff_app_hint){SKIFF_UI_ACTION_SELECT, "Menu"};
    strcpy(v->selection, "Nintendo Entertainment System");
    strcpy(v->next_shelf, "Favourites");
    strcpy(v->facts, "212 games");
    for (int i = 0; i < 5; i++) {
        v->rows[i].art = NULL;
        v->rows[i].tile = SKIFF_TILE_SYSTEM;
        v->rows[i].installed = 0;
        v->rows[i].progress = 0;
    }
    ok &= capture("systems");
    strcpy(v->shelf, "Collections");
    strcpy(v->selection, "Weekend picks");
    v->rows[2].mosaic[0] = &art[1];
    v->rows[2].mosaic[1] = &art[2];
    v->rows[2].mosaic[2] = &art[4];
    strcpy(v->rows[2].caption, "Weekend");
    strcpy(v->facts, "12 games");
    v->next_shelf[0] = 0;
    for (int i = 0; i < 5; i++) {
        v->rows[i].tile = i % 2 ? SKIFF_TILE_SMART : SKIFF_TILE_COLLECTION;
        v->rows[i].badge[0] = 0;
    }
    ok &= capture("collections");
    v->layout = SKIFF_LAYOUT_DEFAULT;
    v->has_cover_box = 0;
    v->has_progress = 1;
    v->percent = 47;
    v->has_list = 1;
    strcpy(v->title, "Downloads");
    strcpy(v->status, "12.4 GB");
    strcpy(v->lines[0], "Nightfall");
    strcpy(v->lines[1], "Downloading");
    strcpy(v->lines[3], "47%    412 kB/s    12m left");
    v->line_count = 4;
    v->screen = SKIFF_APP_SCREEN_QUEUE;
    v->cover = &art[1];
    skiff_ui_list_init(&v->list, 5, 10);
    skiff_ui_list_select(&v->list, 1);
    strcpy(v->rows[0].detail, "Installed");
    strcpy(v->rows[1].detail, "47%");
    strcpy(v->rows[2].detail, "Waiting");
    strcpy(v->rows[3].detail, "Waiting");
    strcpy(v->rows[4].detail, "Retry");
    v->rows[4].attention = 1;
    strcpy(v->facts, "Downloading");
    strcpy(v->selection, "Nightfall");
    v->line_count = 1;
    v->line_styles[0] = SKIFF_APP_LINE_TEXT;
    strcpy(v->lines[0], "47%    412 kB/s    12m left");
    v->hint_count = 2;
    v->hints[0] = (skiff_app_hint){SKIFF_UI_ACTION_EXTRA, "Cancel"};
    v->hints[1] = (skiff_app_hint){SKIFF_UI_ACTION_BACK, "Back"};
    ok &= capture("downloads");
    memset(v, 0, sizeof *v);
    v->screen = SKIFF_APP_SCREEN_SAVE_CHOICE;
    strcpy(v->title, "Choose a save");
    strcpy(v->status, "Solstice");
    strcpy(v->lines[0], "Both copies have changed. Which one should you keep?");
    v->line_count = 1;
    v->table_count = 1;
    v->tables[0].row_count = 2;
    strcpy(v->tables[0].rows[0].cells[0], "This PSP");
    strcpy(v->tables[0].rows[0].cells[1], "19 Dec");
    strcpy(v->tables[0].rows[0].cells[2], "11:48");
    strcpy(v->tables[0].rows[1].cells[0], "RomM");
    strcpy(v->tables[0].rows[1].cells[1], "20 Dec");
    strcpy(v->tables[0].rows[1].cells[2], "14:16");
    strcpy(v->tables[0].rows[1].cells[3], "Living room");
    v->hint_count = 3;
    v->hints[0] = (skiff_app_hint){SKIFF_UI_ACTION_CONFIRM, "Keep PSP"};
    v->hints[1] = (skiff_app_hint){SKIFF_UI_ACTION_EXTRA, "Keep RomM"};
    v->hints[2] = (skiff_app_hint){SKIFF_UI_ACTION_BACK, "Back"};
    ok &= capture("saves");
    ok &= browse();
    printf("SKIFF GALLERY %s\n", ok ? "OK" : "FAIL");
    (void)skiff_psp_app_finish(&console);
    sceKernelExitGame();
    return ok ? 0 : 1;
}
