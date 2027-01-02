#ifndef SKIFF_APP_H
#define SKIFF_APP_H

/*
 * The app: its screens and the state machine that walks the player from a first launch to a
 * downloaded game (set the server, pair, browse, download, watch the downloads, settings). It is
 * portable: the platform reads the buttons, draws the view this module describes, runs the system
 * dialogs and the network, and reaches it through skiff_app_env. Host tests drive it with fakes.
 *
 * The UI polls the browsing thread for startup, queue edits and RomM requests. The download
 * worker records completed files under the manifest lock. Until startup finishes the renderer
 * uses the initial loading view. While a queue edit is in flight its inputs stay stable and
 * the UI keeps ticking without waiting for a Memory Stick write.
 *
 * Requests to RomM run on the browsing thread the platform provides (call_start, call_done), one
 * at a time, and the UI thread applies each result on a later frame, so the screen keeps answering
 * while they run. Joining the Wi-Fi takes seconds and is polled instead (net_start, net_poll).
 */

#include <stddef.h>
#include <stdint.h>

#include "skiff/config.h"
#include "skiff/cover.h"
#include "skiff/error.h"
#include "skiff/i18n.h"
#include "skiff/jobs.h"
#include "skiff/log.h"
#include "skiff/romm.h"
#include "skiff/storage.h"
#include "skiff/storage_paths.h"
#include "skiff/transport.h"
#include "skiff/ui.h"

#define SKIFF_APP_LOG_TAG "app"
#define SKIFF_APP_LOG_FILE_NAME "skiff.log"
/* The CA bundle in the Skiff folder that the release ships (Mozilla's roots, as curl publishes
 * them): the server certificates trusted when config.ini sets no ca_file. A ca_file replaces it. */
#define SKIFF_APP_DEFAULT_CA_FILE "cacert.pem"
/* The platform the library lists, and the other one whose games the app installs when RomM sends
 * them (PS1 games, which run on the PSP's own PS1 emulator), by their RomM slugs. */
#define SKIFF_APP_PLATFORM_SLUG "psp"
#define SKIFF_APP_PS1_PLATFORM_SLUG "psx"

/* The body, the area between header and footer, in pixels on the PSP: its height, a line or list
 * row, the gap above the first block and between blocks (lines, progress bar, list), and the
 * progress bar. The renderer draws with these; the app sizes its lists by them. */
#define SKIFF_APP_BODY_HEIGHT 228
#define SKIFF_APP_LINE_HEIGHT 13
#define SKIFF_APP_BLOCK_GAP 4
#define SKIFF_APP_PROGRESS_HEIGHT 8
/* The list rows that fit under lines lines and a progress bar if progress (1) is set. */
#define SKIFF_APP_ROWS_FIT(lines, progress)                                                        \
    ((SKIFF_APP_BODY_HEIGHT - SKIFF_APP_BLOCK_GAP - (lines) * SKIFF_APP_LINE_HEIGHT -              \
      (((lines) > 0 || (progress)) ? SKIFF_APP_BLOCK_GAP : 0) -                                    \
      ((progress) ? SKIFF_APP_BLOCK_GAP + SKIFF_APP_PROGRESS_HEIGHT : 0)) /                        \
     SKIFF_APP_LINE_HEIGHT)

/* A heading line (the game's name on the details screen) is drawn SKIFF_APP_HEADING_SCALE times
 * the size of body text (the measure's), on a line SKIFF_APP_HEADING_LINE_HEIGHT pixels high, and
 * the last of a run of them has SKIFF_APP_HEADING_GAP pixels under it. The scale is the PSP's
 * heading size over its text size (0.75 / 0.6, src/platform/psp/app_psp.c). */
#define SKIFF_APP_HEADING_SCALE (5.0f / 4.0f)
#define SKIFF_APP_HEADING_LINE_HEIGHT 16
#define SKIFF_APP_HEADING_GAP SKIFF_APP_BLOCK_GAP

/* What the view holds: as many lines as fill the body (17 of SKIFF_APP_LINE_HEIGHT under the gap
 * above the first block), which the details screen uses beside the cover for the game's facts and
 * description; with heading lines, fewer fit (skiff_app_lines_height()). A list alone fills the
 * body too. */
#define SKIFF_APP_LINES_MAX SKIFF_APP_ROWS_FIT(0, 0)
#define SKIFF_APP_ROWS_MAX SKIFF_APP_ROWS_FIT(0, 0)
#define SKIFF_APP_HINTS_MAX 5
#define SKIFF_APP_TITLE_MAX 64
/* The header's status takes what the title leaves of the line: room for a game's whole name. */
#define SKIFF_APP_STATUS_MAX SKIFF_TEXT_MAX
#define SKIFF_APP_HINT_MAX 32
#define SKIFF_APP_DETAIL_MAX 32
#define SKIFF_APP_LABEL_MAX 160
/* Widths in the measure callback's units (pixels on the PSP): a body line, a list row's label,
 * and the column on its right that holds the row's detail ("Installed", "45 %"). */
#define SKIFF_APP_TEXT_WIDTH 456.0f
#define SKIFF_APP_LABEL_WIDTH 340.0f
#define SKIFF_APP_DETAIL_WIDTH 110.0f
/* The header, one line SKIFF_APP_TEXT_WIDTH wide: the title on its left, drawn
 * SKIFF_APP_TITLE_SCALE times the size of body text (the measure's), and the status on its right,
 * SKIFF_APP_STATUS_SCALE times, at least SKIFF_APP_HEADER_GAP apart (in pixels on the screen). The
 * status takes what the title leaves, never less than SKIFF_APP_STATUS_MIN_WIDTH (in the measure's
 * units). The scales are the PSP's title and hint sizes over its text size
 * (src/platform/psp/ui_psp.h). */
#define SKIFF_APP_TITLE_SCALE (4.0f / 3.0f)
#define SKIFF_APP_STATUS_SCALE (5.0f / 6.0f)
#define SKIFF_APP_HEADER_GAP 16.0f
#define SKIFF_APP_STATUS_MIN_WIDTH 120.0f
/* The pairing screen's QR code takes a square this wide on the right of the body (the platform
 * fits the code and its quiet zone in it), and the body's text wraps to what is left. */
#define SKIFF_APP_QR_WIDTH 176.0f
#define SKIFF_APP_QR_GAP 8.0f
#define SKIFF_APP_QR_TEXT_WIDTH (SKIFF_APP_TEXT_WIDTH - SKIFF_APP_QR_WIDTH - SKIFF_APP_QR_GAP)

#define SKIFF_APP_COMPACT_WIDTH 76
#define SKIFF_APP_COMPACT_HEIGHT 104
/* Full-size details artwork reserves a column on either side, as tall as
 * SKIFF_COVER_HEIGHT under the gap above the first block, and the body's text wraps to what is
 * left, cover or not, so nothing moves when it arrives. */
#define SKIFF_APP_COVER_WIDTH ((float)SKIFF_COVER_WIDTH)
#define SKIFF_APP_COVER_GAP 8.0f
#define SKIFF_APP_COVER_TEXT_WIDTH                                                                 \
    (SKIFF_APP_TEXT_WIDTH - SKIFF_APP_COVER_WIDTH - SKIFF_APP_COVER_GAP)

/* Tables in the body, under its lines (the choice between two saves: both sides, then the buttons
 * and what each does). A table's cells start at their column's x, in the measure's units from the
 * body's left edge, and are fitted to what is left of the line; a row with an action is led by that
 * button's symbol, as the footer draws it, SKIFF_APP_SYMBOL_WIDTH pixels wide with the gap after
 * it. Columns are SKIFF_APP_COLUMN_GAP apart, and an empty line's height sets each table apart from
 * what is above it. */
#define SKIFF_APP_TABLES_MAX 2
#define SKIFF_APP_TABLE_ROWS_MAX 3
#define SKIFF_APP_TABLE_COLUMNS 4
#define SKIFF_APP_CELL_MAX 96
#define SKIFF_APP_SYMBOL_WIDTH 13
#define SKIFF_APP_COLUMN_GAP 12.0f

/* Frames the starting screen is drawn before startup's blocking work (the first free-space query
 * takes 3 s on a 64 GB Memory Stick): with one, a PSP-1000 kept a half-drawn frame on screen. */
#define SKIFF_APP_STARTING_FRAMES 3
/* A Wi-Fi join the access point refused is tried this many more times, SKIFF_APP_JOIN_RETRY_MS
 * apart, before the player sees the error: on a PSP-1000 about a third of joins failed once and a
 * later one worked (hardware rows J1 and A1). */
#define SKIFF_APP_JOIN_RETRIES 2
#define SKIFF_APP_JOIN_RETRY_MS 1000

/* ROM pages kept in memory while browsing: the one on screen and its neighbours. */
#define SKIFF_APP_CACHED_PAGES 3
/* How long a short message ("Added to downloads") stays in the header. */
#define SKIFF_APP_NOTE_MS 3000
/* While connected, Skiff asks RomM this often for games sent to it from RomM's web UI (Install on
 * device): RomM's dialog shows a device online for 90 s after its last claim, and a send lands
 * on the next claim, also while the PSP sits on Downloads. The interval runs from the end of the
 * last claim, so a send can wait this long plus one claim's time. 10 s after I1 on a PSP-1000: an
 * empty claim took about 150 ms (3% took 0.7-7 s), and 20 s felt slow to wait for. */
#define SKIFF_APP_INSTALL_CLAIM_INTERVAL_MS 10000
/* The view is rebuilt at most this often for progress alone. */
#define SKIFF_APP_PROGRESS_REFRESH_MS 250

typedef enum skiff_app_screen {
    /* Reading config.ini, the queue and installed.json. */
    SKIFF_APP_SCREEN_STARTING,
    /* No server address yet: the player types one. */
    SKIFF_APP_SCREEN_SERVER,
    /* Joining the Wi-Fi, starting TLS, or contacting RomM. */
    SKIFF_APP_SCREEN_CONNECTING,
    SKIFF_APP_SCREEN_PAIR,
    SKIFF_APP_SCREEN_LIBRARY,
    SKIFF_APP_SCREEN_DETAILS,
    SKIFF_APP_SCREEN_QUEUE,
    SKIFF_APP_SCREEN_SETTINGS,
    /* An error or a notice, with OK and sometimes another choice (retry, choose a network). */
    SKIFF_APP_SCREEN_MESSAGE,
    /* A question: OK goes ahead, back does not. */
    SKIFF_APP_SCREEN_CONFIRM,
    /* Settings → Saves: every game with saves here or in RomM, and its state. */
    SKIFF_APP_SCREEN_SAVES,
    /* A game's save backups. */
    SKIFF_APP_SCREEN_SAVE_BACKUPS,
    /* A game whose saves changed on both sides, or were deleted on one: the player picks. */
    SKIFF_APP_SCREEN_SAVE_CHOICE,
} skiff_app_screen;

/* The system dialog the platform should run, while the view shows the screen under it. */
typedef enum skiff_app_dialog {
    SKIFF_APP_DIALOG_NONE,
    /* The on-screen keyboard, for the server address: the view's dialog_title and dialog_text. */
    SKIFF_APP_DIALOG_KEYBOARD,
    /* The network picker (netconf), connecting to an access point. */
    SKIFF_APP_DIALOG_NETWORK,
} skiff_app_dialog;

typedef enum skiff_app_dialog_result {
    /* Keyboard: text accepted. Network: connected. */
    SKIFF_APP_DIALOG_ACCEPTED,
    SKIFF_APP_DIALOG_CANCELLED,
    SKIFF_APP_DIALOG_FAILED,
} skiff_app_dialog_result;

/* How a body line is drawn: as body text, or as a heading (SKIFF_APP_HEADING_SCALE). */
typedef enum skiff_app_line_style {
    SKIFF_APP_LINE_TEXT,
    SKIFF_APP_LINE_HEADING,
} skiff_app_line_style;

typedef enum skiff_layout {
    SKIFF_LAYOUT_DEFAULT,
    SKIFF_LAYOUT_HOME,
    SKIFF_LAYOUT_CARDS,
    SKIFF_LAYOUT_DETAILED,
    SKIFF_LAYOUT_LIST
} skiff_layout;
typedef enum skiff_tile {
    SKIFF_TILE_GAME,
    SKIFF_TILE_SYSTEM,
    SKIFF_TILE_COLLECTION,
    SKIFF_TILE_SMART
} skiff_tile;
typedef struct skiff_app_row {
    const skiff_cover *art;
    const skiff_cover *mosaic[3];
    skiff_tile tile;
    int system;
    int installed;
    unsigned progress;
    char badge[12];
    char caption[48];
    /* Fitted to SKIFF_APP_LABEL_WIDTH and SKIFF_APP_DETAIL_WIDTH. */
    char label[SKIFF_APP_LABEL_MAX];
    char detail[SKIFF_APP_DETAIL_MAX];
    /* Shown but not usable (a ROM Skiff cannot download): draw it dimmed. */
    int dim;
    /* Starts a new group (Settings' Saves, after the server rows): drawn SKIFF_APP_BLOCK_GAP below
     * the row above it. Only in a list that never scrolls, whose rows and gaps fit the list's
     * rows of SKIFF_APP_LINE_HEIGHT. */
    int new_group;
    /* Needs the player (a save to choose): draw its detail in the colour that asks for attention.
     */
    int attention;
} skiff_app_row;

typedef struct skiff_app_table_row {
    /* The SKIFF_UI_ACTION_* whose button symbol leads the row; 0 for none. */
    unsigned action;
    /* "" for an empty cell. */
    char cells[SKIFF_APP_TABLE_COLUMNS][SKIFF_APP_CELL_MAX];
} skiff_app_table_row;

typedef struct skiff_app_table {
    float column_x[SKIFF_APP_TABLE_COLUMNS];
    /* Cells of this column and the ones after it are drawn dimmed. */
    size_t dim_from;
    size_t row_count;
    skiff_app_table_row rows[SKIFF_APP_TABLE_ROWS_MAX];
} skiff_app_table;

typedef struct skiff_app_hint {
    unsigned action;
    char label[SKIFF_APP_HINT_MAX];
} skiff_app_hint;

/* What to draw this frame. Strings are UTF-8, already fitted or wrapped to their widths. */
typedef struct skiff_app_view {
    skiff_app_screen screen;
    skiff_layout layout;
    char shelf[64], next_shelf[64], selection[SKIFF_APP_LABEL_MAX], facts[96];
    char menu[8][64];
    size_t menu_count, menu_selected;
    /* Localised static text while the player waits for this game's save. */
    const char *save_wait;
    unsigned tint, previous_tint;
    int64_t tinted_ms, shelf_ms;
    char preview[5][24];
    unsigned transfer;
    int has_transfer;
    int motion, direction;
    /* Redraw on a view change and through the last frame of a transition. */
    int redraw;
    int64_t moved_ms, menu_ms, now_ms;
    char title[SKIFF_APP_TITLE_MAX];
    /* Right of the title: a count, or a short message. */
    char status[SKIFF_APP_STATUS_MAX];
    /* Body text, each line within SKIFF_APP_TEXT_WIDTH (SKIFF_APP_QR_TEXT_WIDTH beside a QR code)
     * as measured at its style's size; an empty one separates blocks. Each line is as high as
     * skiff_app_line_height() says. */
    size_t line_count;
    char lines[SKIFF_APP_LINES_MAX][SKIFF_TEXT_MAX];
    skiff_app_line_style line_styles[SKIFF_APP_LINES_MAX];
    /* A QR code to draw in the body's top right corner, within SKIFF_APP_QR_WIDTH (the pairing
     * address); NULL for none. Points into the app, valid until its next update. */
    const skiff_ui_qr *qr;
    /* The details screen's cover box follows details_view. Draw the
     * cover when it is in, otherwise a placeholder (loading, or the game has none). cover points
     * into the app, valid until its next update. */
    int has_cover_box;
    int styled_details;
    skiff_details_view details_view;
    /* Lines between the facts and the description, drawn at the bottom in Classic. */
    size_t status_start, status_end;
    const skiff_cover *cover;
    /* A window on a longer text at the end of the lines (the details screen's description), from
     * line scroll_line on, within scroll_width: the empty line just before it is drawn as a rule
     * scroll_width wide, and an arrow at the window's right edge marks more text above it (beside
     * its first line, more_above) or below it (beside its last line, more_below). Its lines leave
     * the arrows SKIFF_APP_SYMBOL_WIDTH. */
    int has_scroll;
    size_t scroll_line;
    float scroll_width;
    int more_above;
    int more_below;
    /* Tables under the lines, in order (skiff_app_table); never with lines_below. */
    size_t table_count;
    skiff_app_table tables[SKIFF_APP_TABLES_MAX];
    /* A list under the lines: rows[i] is item list.first + i. */
    int has_list;
    skiff_ui_list list;
    size_t row_count;
    skiff_app_row rows[SKIFF_APP_ROWS_MAX];
    /* A progress bar under the list or the lines. */
    int has_progress;
    unsigned percent;
    /* The list first, at the body's top, and the lines and progress bar at its bottom: rows then
     * stay put whether or not the details under them are shown. */
    int lines_below;
    size_t hint_count;
    skiff_app_hint hints[SKIFF_APP_HINTS_MAX];
    /* A system dialog to show over the screen (draw the dim backdrop under it). */
    skiff_app_dialog dialog;
    char dialog_title[SKIFF_APP_TITLE_MAX];
    char dialog_text[SKIFF_CONFIG_URL_MAX];
} skiff_app_view;

/* ---- What the app needs from the platform ---- */

/* The file names in config.ini made into paths, and its custom headers, for a transport. */
typedef struct skiff_app_transport_settings {
    /* Always set: config.ini's ca_file, or SKIFF_APP_DEFAULT_CA_FILE. */
    char ca_file[SKIFF_STORAGE_PATH_MAX];
    /* Empty for none. */
    char client_cert[SKIFF_STORAGE_PATH_MAX];
    char client_key[SKIFF_STORAGE_PATH_MAX];
    /* Views into the config the app keeps. */
    skiff_http_header headers[SKIFF_CONFIG_HEADERS_MAX];
    size_t header_count;
} skiff_app_transport_settings;

/* What the download worker runs with; everything it points to lives in the app until
 * stop_worker() returned SKIFF_OK. */
typedef struct skiff_app_worker_spec {
    skiff_jobs *jobs;
    const skiff_romm_client *romm;
    const skiff_app_transport_settings *transport;
    /* The Network Settings connection to rejoin. */
    int profile;
    skiff_log *log;
} skiff_app_worker_spec;

/* Work the app hands the platform to run off the screen's thread (call_start). */
typedef void (*skiff_app_call_fn)(void *arg);

typedef struct skiff_app_env {
    void *ctx;
    /* A monotonic clock in milliseconds. */
    int64_t (*now_ms)(void *ctx);
    /* The width text takes in the UI's text style. */
    skiff_ui_measure_fn measure;
    /* The Wi-Fi switch is on. */
    int (*switch_on)(void *ctx);
    /* Starts joining a Network Settings connection (loading the network first if needed), then
     * net_poll() once per frame: SKIFF_OK with *joined 0 while it runs, 1 once joined; or the
     * join's error (SKIFF_ERR_NET_UNAVAILABLE, SKIFF_ERR_NET_WIFI_JOIN). */
    skiff_err (*net_start)(void *ctx, int profile);
    skiff_err (*net_poll)(void *ctx, int *joined);
    /* 1 when the Wi-Fi is joined now by a join made after the last suspend, whoever made it (the
     * download worker rejoins on its own); 0 otherwise, or while the network is busy (a join under
     * way). It may read 1 over a connection a request just failed on (net_failed()): RomM may have
     * been out of reach, or the router may have dropped the PSP. Never joins, never waits. */
    int (*net_online)(void *ctx);
    /* Release an outstanding startup join when switching to local browsing. */
    void (*leave_network)(void *ctx);
    /* A request failed with a network error: the connection is not to be trusted, though the
     * access point may still read as joined (a router that dropped an idle PSP). Until a join
     * succeeds, net_start() drops it and joins again from scratch. */
    void (*net_failed)(void *ctx);
    /* After the network picker connected: the connection it joined, for config.ini. */
    skiff_err (*net_profile)(void *ctx, int *profile);
    /* The name the player gave a Network Settings connection, shown while joining it. */
    skiff_err (*net_profile_name)(void *ctx, int profile, char *out, size_t size);
    /* Starts TLS once: SKIFF_OK, or why it cannot (SKIFF_ERR_NET_NEEDS_ARK,
     * SKIFF_ERR_NET_ENTROPY). */
    skiff_err (*tls_start)(void *ctx);
    /* A transport for browsing (destroyed by the app). */
    skiff_err (*open_transport)(void *ctx, const skiff_app_transport_settings *settings,
                                skiff_transport **out);
    /* Random bytes from the source TLS uses (for this PSP's device identifier). */
    skiff_err (*random)(void *ctx, unsigned char *out, size_t size);
    /* The download worker: started once Skiff can reach RomM; a stop that returns anything but
     * SKIFF_OK leaves the worker running, and nothing it uses may be changed or freed. */
    skiff_err (*start_worker)(void *ctx, const skiff_app_worker_spec *spec);
    skiff_err (*stop_worker)(void *ctx);
    /* The app's requests to RomM, which can take seconds, run off the screen's thread: call_start()
     * runs fn(arg) on another thread (SKIFF_OK, or why it cannot), and call_done() is asked once a
     * frame until it returns 1, after which fn has returned and what it wrote may be read. One
     * call at a time. call_cancel() asks the running call's transfers to stop soon; they then fail
     * with SKIFF_ERR_CANCELLED. Before skiff_app_destroy(), the platform must have seen the last
     * call done (or stopped the thread that runs it). */
    skiff_err (*call_start)(void *ctx, skiff_app_call_fn fn, void *arg);
    int (*call_done)(void *ctx);
    void (*call_cancel)(void *ctx);
    /* How many times the PSP has suspended since Skiff started. A change means the Wi-Fi
     * connection is gone and the Memory Stick's open files with it: the app joins again before its
     * next request, and a call that failed across a suspend counts as a lost connection. */
    uint32_t (*suspends)(void *ctx);
    /* Publish the worker's completed texture to the display hardware once. */
    void (*cover_ready)(const skiff_cover *cover);
} skiff_app_env;

typedef void (*skiff_app_lock_fn)(void *ctx);

typedef struct skiff_app_config {
    /* Not owned; must outlive the app. */
    skiff_storage *storage;
    skiff_storage_roots roots;
    /* From the PSP's system language (skiff_language_from_psp()). */
    skiff_language language;
    /* For skiff.log's timestamps; NULL for none. */
    skiff_log_clock_fn clock;
    void *clock_ctx;
    /* Mutexes shared with the worker, passed to lock and unlock: the log's, the queue's state and
     * commit locks, and installed.json's. All four or none (one thread, as in tests without a
     * worker); each must be its own. */
    skiff_app_lock_fn lock;
    skiff_app_lock_fn unlock;
    void *log_lock;
    void *jobs_lock;
    void *jobs_save_lock;
    void *manifest_lock;
    /* Optional compact front end for clients that only use the original list controls. */
    int classic_navigation;
    /* Hardware measurement build. Leave the saved log preference untouched. */
    int diagnostics;
    /* Only the production PSP entry point opts in after probing firmware. */
    int launch_psp, launch_ps1;
    int offline_grace_ms, recover_offline;
} skiff_app_config;

typedef struct skiff_app skiff_app;

/*
 * Creates the app on the STARTING screen; the first updates read config.ini, start the log, the
 * queue and installed.json, and go on from there. Returns SKIFF_ERR_INVALID_ARG for a NULL
 * argument, a missing hook or storage, or some but not all of the locks; SKIFF_ERR_NO_MEMORY.
 * *out is NULL on error.
 */
skiff_err skiff_app_create(const skiff_app_config *config, const skiff_app_env *env,
                           skiff_app **out);

/*
 * Frees the app: the queue, installed.json's records, the log (written out first) and the browse
 * transport. Call it only after the worker stopped (stop_worker() returned SKIFF_OK); otherwise
 * leave everything to the process exit. Does nothing for NULL.
 */
void skiff_app_destroy(skiff_app *app);

/* One frame: the actions from skiff_ui_input_update(), the queue's events, and at most one request
 * to RomM. */
void skiff_app_update(skiff_app *app, unsigned actions);

/* What to draw now. Valid until the next update. */
const skiff_app_view *skiff_app_view_now(const skiff_app *app);

/* The system dialog the view asked for ended: the keyboard's text (UTF-8) when accepted, or how
 * the network picker ended. */
void skiff_app_dialog_done(skiff_app *app, skiff_app_dialog_result result, const char *text);

/* The player asked to quit (OK on a message that ends Skiff, such as a config.ini it cannot use).
 * The platform then stops the worker and calls skiff_app_destroy(), as it does for HOME -> Quit. */
int skiff_app_quit_requested(const skiff_app *app);

typedef struct skiff_launch_target {
    char path[SKIFF_STORAGE_PATH_MAX];
    uint64_t size;
    skiff_romm_format format;
    uint32_t suspends;
} skiff_launch_target;

/* Copies the validated handoff before the app and its storage are destroyed. */
int skiff_app_launch_target(const skiff_app *app, skiff_launch_target *out);
skiff_err skiff_launch_validate(skiff_storage *storage, const skiff_launch_target *target);

/* The logger, once started (NULL before), for the platform's own lines. */
skiff_log *skiff_app_log(const skiff_app *app);

/* 1 while the download worker runs with a download queued or active (its recovery included), so
 * the platform may let the backlight turn off sooner (skiff_ui_backlight_off_s()); 0 otherwise,
 * also with only failed downloads left, and for NULL. */
int skiff_app_downloading(const skiff_app *app);

/* ---- Exposed for the tests and the platform ---- */

/*
 * The pixels line index of view takes on the PSP, from its top to the next line's:
 * SKIFF_APP_LINE_HEIGHT for body text; SKIFF_APP_HEADING_LINE_HEIGHT for a heading, plus
 * SKIFF_APP_HEADING_GAP for the last of a run of them. 0 for NULL or an index past the lines.
 */
int skiff_app_line_height(const skiff_app_view *view, size_t index);

/* The pixels all of view's lines take (the sum of skiff_app_line_height()); 0 for NULL. */
int skiff_app_lines_height(const skiff_app_view *view);

/* Opens the Saves screen (Settings → Saves), as the platform's smoke test does to draw it.
 * SKIFF_ERR_INVALID_ARG for NULL, before startup, or under a system dialog. */
skiff_err skiff_app_open_saves(skiff_app *app);

/*
 * Makes config's ca_file, cert_file and key_file into paths in app: and points headers at its
 * custom headers. An unset ca_file becomes SKIFF_APP_DEFAULT_CA_FILE. SKIFF_ERR_INVALID_ARG for a
 * NULL argument, skiff_storage_resolve()'s error for a name that does not resolve.
 */
skiff_err skiff_app_transport_settings_from(const skiff_config *config,
                                            const skiff_storage_roots *roots,
                                            skiff_app_transport_settings *out);

/*
 * Breaks text into lines of at most width (measured), between words where it can and between
 * UTF-8 characters where a word alone is too wide; a line break ('\n') always ends a line, and one
 * right after another makes an empty line. Writes up to max_lines lines of line_size bytes into
 * lines and returns how many; text that does not fit max_lines ends its last line cut with
 * SKIFF_UI_ELLIPSIS, its remaining line breaks read as spaces.
 */
size_t skiff_app_wrap(const char *text, float width, skiff_ui_measure_fn measure, void *measure_ctx,
                      char (*lines)[SKIFF_TEXT_MAX], size_t max_lines);

/* A line of a wrapped text: length bytes of it from start, under SKIFF_TEXT_MAX. */
typedef struct skiff_app_span {
    size_t start;
    size_t length;
} skiff_app_span;

/*
 * Breaks text as skiff_app_wrap() does, but every line, the last included, into spans of text
 * rather than copies, so a long text is wrapped once and its lines are taken when shown. Returns
 * how many of max_spans it wrote; *cut (when not NULL) is 1 when text had more lines than that,
 * and then the lines kept end on text (empty ones before the cut are dropped). 0 for a NULL text,
 * measure or spans.
 */
size_t skiff_app_wrap_spans(const char *text, float width, skiff_ui_measure_fn measure,
                            void *measure_ctx, skiff_app_span *spans, size_t max_spans, int *cut);

#endif
