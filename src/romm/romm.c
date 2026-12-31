#include "skiff/romm.h"

#include <cjson/cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "skiff/http.h"

#include "romm_internal.h"

#define PATH_HEARTBEAT "/api/heartbeat"
#define HEARTBEAT_DEVICE_INSTALL "DEVICE_INSTALL"
#define HEARTBEAT_ENABLED "ENABLED"
#define HEARTBEAT_CONVERTO "CONVERTO"
#define ROM_DOWNLOAD_FORMATS "download_formats"
#define CONTENT_FORMAT_QUERY "?format="
#define CONTENT_FILE_QUERY "&file_ids="
/* A 64-bit id in decimal, terminator included. */
#define FILE_ID_TEXT_MAX 21
#define PATH_PLATFORMS "/api/platforms"
#define PATH_ROMS "/api/roms"
#define BEARER_PREFIX "Bearer "
#define HEADER_AUTHORIZATION "Authorization"
#define CONTENT_TYPE_JSON "application/json"
/* What a ROM list asks for besides the page: a stable order, and none of the extras RomM adds by
 * default: per-library ones (a character index, filter values, the id of every ROM), which grow
 * with the whole library rather than the page, and each ROM's raw provider metadata (RomM 5.5+;
 * older servers ignore it). RetroAchievements' alone makes a page of 25 PS1 or NES games over
 * SKIFF_ROMM_BODY_MAX; Skiff reads only summary and metadatum, which RomM always sends. */
#define ROM_LIST_QUERY                                                                             \
    "&order_by=name&order_dir=asc&with_char_index=false&with_filter_values=false"                  \
    "&with_rom_id_index=false&with_provider_metadata=false"
/* What a ROM list adds for each filter, and for with_files. */
#define ROM_LIST_FAVOURITES "&favorite=true"
#define ROM_LIST_COLLECTION "&collection_id="
#define ROM_LIST_SMART_COLLECTION "&smart_collection_id="
#define ROM_LIST_WITH_FILES "&with_files=true"
#define ROM_LIST_WITH_SAVES "&has_saves=true"
/* RomM's save_target_layout for a PSP game's folders (its SaveTargetLayout.FOLDER_PREFIX). */
#define SAVE_LAYOUT_FOLDER_PREFIX "folder-prefix"
#define UNRESERVED_SYMBOLS "-._~"
/* Kept as they are in a cover URL besides the unreserved ones: they separate the path's segments
 * and its query. */
#define COVER_URL_SYMBOLS "/?=&:"
#define HEX_DIGITS "0123456789ABCDEF"
#define CRC32_HEX_DIGITS_MAX 8
#define HEX_BASE 16
#define DECIMAL_BASE 10
/* The digits of the largest uint64_t, 18446744073709551615. */
#define DECIMAL_DIGITS_MAX 20
#define ASCII_DELETE 0x7F
/* First size of the response buffer; it doubles up to SKIFF_ROMM_BODY_MAX. */
#define BODY_INITIAL_BYTES ((size_t)16 * 1024)
/* 2^53: ids and sizes arrive as JSON numbers, which cJSON reads as doubles. Every whole number
 * below it is exact; at it and above, a neighbour would round to the same value (2^53 + 1 reads as
 * 2^53). */
#define JSON_INTEGER_LIMIT 9007199254740992.0
/* "\u0000": an escaped NUL would cut a name short where C strings end. */
#define JSON_ESCAPED_NUL "u0000"
#define JSON_ESCAPED_NUL_LENGTH 5
/* UTF-8 continuation bytes are 10xxxxxx. */
#define UTF8_CONTINUATION_MASK 0xC0U
#define UTF8_CONTINUATION 0x80U
/* C1 control characters, U+0080 to U+009F, in UTF-8. */
#define UTF8_C1_LEAD 0xC2U
#define UTF8_C1_FIRST 0x80U
#define UTF8_C1_LAST 0x9FU

/* ---- Fields ---- */

static int is_digit(char c) { return c >= '0' && c <= '9'; }

/* A JSON number that is a whole, non-negative value a double holds exactly. */
static int read_count(const cJSON *object, const char *name, uint64_t *out) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item)) {
        return 0;
    }
    const double value = item->valuedouble;
    if (!(value >= 0.0 && value < JSON_INTEGER_LIMIT) || value != (double)(uint64_t)value) {
        return 0;
    }
    *out = (uint64_t)value;
    return 1;
}

/*
 * The bytes of the control character text starts with: 1 for C0 (below ' ') and DEL, 2 for a C1
 * control (U+0080 to U+009F, which UTF-8 writes as C2 80 to C2 9F), 0 for anything else. text is
 * NUL-terminated, so reading the byte after a C2 stays inside it.
 */
static size_t control_length(const char *text) {
    const unsigned char byte = (unsigned char)text[0];
    if (byte < (unsigned char)' ' || byte == ASCII_DELETE) {
        return 1;
    }
    const unsigned char next = (unsigned char)text[1];
    return byte == UTF8_C1_LEAD && next >= UTF8_C1_FIRST && next <= UTF8_C1_LAST ? 2 : 0;
}

/* No control character, decoded from an escape such as "\u001b": a name is shown and logged. */
static int is_printable_text(const char *text) {
    for (const char *c = text; *c != '\0'; c++) {
        if (control_length(c) > 0) {
            return 0;
        }
    }
    return 1;
}

/* A JSON string copied whole into out; 0 when absent, not a string, too long, or holding a control
 * character. */
static int read_text(const cJSON *object, const char *name, char *out, size_t out_size) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        return 0;
    }
    const size_t length = strlen(item->valuestring);
    if (length >= out_size || !is_printable_text(item->valuestring)) {
        return 0;
    }
    memcpy(out, item->valuestring, length + 1);
    return 1;
}

/* Like read_text(), but null or absent leaves out empty. */
static int read_optional_text(const cJSON *object, const char *name, char *out, size_t out_size) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    out[0] = '\0';
    return item == NULL || cJSON_IsNull(item) || read_text(object, name, out, out_size);
}

static int is_control_byte(char c) {
    const unsigned char byte = (unsigned char)c;
    return byte < (unsigned char)' ' || byte == ASCII_DELETE;
}

/* The first byte of a UTF-8 character, or ASCII: a cut before it splits no character. */
static int starts_character(char c) {
    return ((unsigned char)c & UTF8_CONTINUATION_MASK) != UTF8_CONTINUATION;
}

/*
 * Copies text into out (out_size > sizeof SKIFF_ROMM_NAME_CUT_MARKER) in the form a list can show:
 * each control character replaced, and a text too long cut at a character boundary with the
 * marker after it. Returns what was wrong with it.
 */
static skiff_romm_name_status copy_display_name(const char *text, char *out, size_t out_size) {
    const size_t length = strlen(text);
    size_t kept = length;
    if (length >= out_size) {
        kept = out_size - sizeof SKIFF_ROMM_NAME_CUT_MARKER;
        while (kept > 0 && !starts_character(text[kept])) {
            kept--;
        }
    }
    int control = 0;
    for (size_t i = 0; i < length; i++) {
        control = control || control_length(text + i) > 0;
    }
    /* kept ends on a character boundary, so no control character straddles it; one '?' per control
     * character makes the copy no longer than kept. */
    size_t used = 0;
    for (size_t i = 0; i < kept;) {
        const size_t skip = control_length(text + i);
        if (skip > 0) {
            out[used++] = SKIFF_ROMM_NAME_REPLACEMENT;
            i += skip;
        } else {
            out[used++] = text[i++];
        }
    }
    out[used] = '\0';
    if (kept < length) {
        memcpy(out + used, SKIFF_ROMM_NAME_CUT_MARKER, sizeof SKIFF_ROMM_NAME_CUT_MARKER);
    }
    return control         ? SKIFF_ROMM_NAME_CONTROL_CHAR
           : kept < length ? SKIFF_ROMM_NAME_TOO_LONG
                           : SKIFF_ROMM_NAME_OK;
}

/*
 * A name RomM gives (a ROM's title or file name) into out in display form, with what was wrong
 * with it in *status (left alone when nothing was, so one status covers several names). 0 only for
 * a structural problem: absent or empty when required, or not a string (null counts as absent).
 */
static int read_name(const cJSON *object, const char *name, int required, char *out,
                     size_t out_size, skiff_romm_name_status *status) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    out[0] = '\0';
    if (item == NULL || cJSON_IsNull(item)) {
        return !required;
    }
    if (!cJSON_IsString(item) || item->valuestring == NULL ||
        (required && item->valuestring[0] == '\0')) {
        return 0;
    }
    const skiff_romm_name_status found = copy_display_name(item->valuestring, out, out_size);
    if (*status == SKIFF_ROMM_NAME_OK) {
        *status = found;
    }
    return 1;
}

/* RomM's crc_hash: hexadecimal, at most 8 digits; empty or null when RomM has none. */
static int read_crc32(const cJSON *object, const char *name, int *has, uint32_t *out) {
    char text[CRC32_HEX_DIGITS_MAX + 1];
    *has = 0;
    *out = 0;
    if (!read_optional_text(object, name, text, sizeof text)) {
        return 0;
    }
    const size_t length = strlen(text);
    if (length == 0) {
        return 1;
    }
    if (strspn(text, "0123456789abcdefABCDEF") != length) {
        return 0;
    }
    *out = (uint32_t)strtoul(text, NULL, HEX_BASE);
    *has = 1;
    return 1;
}

static int read_flag(const cJSON *object, const char *name) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(object, name));
}

static int parse_file(const cJSON *item, uint64_t rom_id, skiff_romm_file *out) {
    memset(out, 0, sizeof *out);
    uint64_t owner = 0;
    /* Only a file picked out of several needs its id: one Skiff cannot read stays 0. */
    if (cJSON_IsObject(item) && !read_count(item, "id", &out->id)) {
        out->id = 0;
    }
    /* A file listed under another ROM would download the wrong bytes under this one's name. */
    return cJSON_IsObject(item) && read_count(item, "rom_id", &owner) && owner == rom_id &&
           read_name(item, "file_name", 1, out->file_name, sizeof out->file_name,
                     &out->name_status) &&
           read_count(item, "file_size_bytes", &out->size) &&
           read_crc32(item, "crc_hash", &out->has_crc32, &out->crc32);
}

/* A file of a ROM whose own names are not usable is not downloadable either. */
static void take_rom_name_status(const skiff_romm_rom_summary *summary, skiff_romm_file *file) {
    if (file->name_status == SKIFF_ROMM_NAME_OK) {
        file->name_status = summary->name_status;
    }
}

/* The summary's only file, when the answer lists exactly one that reads as this ROM's. Anything
 * else leaves has_file 0 and keeps the ROM listed: one odd file must not refuse a page. */
static void read_only_file(const cJSON *item, skiff_romm_rom_summary *out) {
    const cJSON *files = cJSON_GetObjectItemCaseSensitive(item, "files");
    if (!cJSON_IsArray(files) || cJSON_GetArraySize(files) != 1) {
        return;
    }
    if (!parse_file(cJSON_GetArrayItem(files, 0), out->id, &out->file)) {
        memset(&out->file, 0, sizeof out->file);
        return;
    }
    take_rom_name_status(out, &out->file);
    out->has_file = 1;
}

/* save_target and save_target_layout: decoration for the saves layer, so anything Skiff would not
 * keep reads as no save ID rather than refusing the ROM. */
static void read_save_target(const cJSON *item, skiff_romm_rom_summary *out) {
    char layout[sizeof SAVE_LAYOUT_FOLDER_PREFIX + 1];
    const cJSON *layout_item = cJSON_GetObjectItemCaseSensitive(item, "save_target_layout");
    if (!read_text(item, "save_target", out->save_target, sizeof out->save_target) ||
        out->save_target[0] == '\0' || !cJSON_IsString(layout_item)) {
        out->save_target[0] = '\0';
        out->save_layout = SKIFF_ROMM_SAVE_LAYOUT_NONE;
        return;
    }
    out->save_layout = read_text(item, "save_target_layout", layout, sizeof layout) &&
                               strcmp(layout, SAVE_LAYOUT_FOLDER_PREFIX) == 0
                           ? SKIFF_ROMM_SAVE_LAYOUT_FOLDER_PREFIX
                           : SKIFF_ROMM_SAVE_LAYOUT_OTHER;
}

static int parse_summary(const cJSON *item, skiff_romm_rom_summary *out) {
    memset(out, 0, sizeof *out);
    if (!cJSON_IsObject(item) || !read_count(item, "id", &out->id) ||
        !read_count(item, "platform_id", &out->platform_id) ||
        !read_name(item, "name", 0, out->name, sizeof out->name, &out->name_status) ||
        !read_name(item, "fs_name", 1, out->fs_name, sizeof out->fs_name, &out->name_status) ||
        !read_count(item, "fs_size_bytes", &out->size) ||
        !read_crc32(item, "crc_hash", &out->has_crc32, &out->crc32)) {
        return 0;
    }
    out->multiple_files = read_flag(item, "has_multiple_files");
    read_only_file(item, out);
    read_save_target(item, out);
    return 1;
}

/* A segment of a path that a server resolves to the folder itself or the one above it. */
static int is_dot_segment(const char *segment, size_t length) {
    return (length == 1 && segment[0] == '.') ||
           (length == 2 && segment[0] == '.' && segment[1] == '.');
}

/*
 * A cover path Skiff will request: under SKIFF_ROMM_COVER_PREFIX, so a response cannot send it
 * elsewhere on the server or to another host; no "." or ".." segment before the query, which would
 * climb out of the prefix; no backslash, which some servers read as '/'; no control character; and
 * short enough for skiff_romm_rom.cover_path.
 */
static int is_cover_path(const char *path) {
    const size_t length = strlen(path);
    const size_t prefix_length = sizeof SKIFF_ROMM_COVER_PREFIX - 1;
    if (length <= prefix_length || length >= SKIFF_ROMM_COVER_PATH_MAX ||
        strncmp(path, SKIFF_ROMM_COVER_PREFIX, prefix_length) != 0 || strchr(path, '\\') != NULL ||
        !is_printable_text(path)) {
        return 0;
    }
    /* Only '?' ends the path: skiff_romm_cover_url() encodes a '#' as "%23", so what follows one is
     * still path and a request would climb with its ".." segments. */
    const size_t path_end = strcspn(path, "?");
    for (size_t start = 0; start < path_end;) {
        const size_t segment = strcspn(path + start, "/?");
        if (is_dot_segment(path + start, segment)) {
            return 0;
        }
        start += segment + 1;
    }
    return 1;
}

/* path_cover_small into out when it is a path is_cover_path() accepts, otherwise empty: a cover
 * never refuses its ROM. */
static void read_cover_path(const cJSON *object, char *out, size_t out_size) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, "path_cover_small");
    out[0] = '\0';
    if (cJSON_IsString(item) && item->valuestring != NULL && is_cover_path(item->valuestring) &&
        strlen(item->valuestring) < out_size) {
        memcpy(out, item->valuestring, strlen(item->valuestring) + 1);
    }
}

/* ---- Parsing whole responses ---- */

static int is_json_blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* What json_shape() found. */
typedef enum json_shape_result {
    JSON_SHAPE_OK,
    /* Not RomM's JSON: a NUL or a raw control character. */
    JSON_SHAPE_BAD,
    /* More values than SKIFF_ROMM_JSON_NODES_MAX: too large for the PSP, whatever it holds. */
    JSON_SHAPE_TOO_MANY_VALUES,
} json_shape_result;

/*
 * Checks a body before cJSON builds a tree from it: at most SKIFF_ROMM_JSON_NODES_MAX values (each
 * value but the first follows a ',' or opens its '[' or '{', so counting those outside strings
 * bounds them without parsing), no NUL anywhere, raw or escaped (it would cut a name short at the
 * C string's end), and no raw control character in a string.
 */
static json_shape_result json_shape(const char *json, size_t length) {
    size_t openings = 0;
    int in_string = 0;
    for (size_t i = 0; i < length; i++) {
        const char c = json[i];
        /* JSON has no raw C0 control characters inside a string and no NUL anywhere; a raw DEL is
         * refused with them, so only an escaped control character reaches a name. */
        if (c == '\0' || (in_string && is_control_byte(c))) {
            return JSON_SHAPE_BAD;
        }
        if (in_string) {
            if (c == '\\') {
                if (length - i > JSON_ESCAPED_NUL_LENGTH &&
                    memcmp(json + i + 1, JSON_ESCAPED_NUL, JSON_ESCAPED_NUL_LENGTH) == 0) {
                    return JSON_SHAPE_BAD;
                }
                i++;
            } else if (c == '"') {
                in_string = 0;
            }
        } else if (c == '"') {
            in_string = 1;
        } else if (c == ',' || c == '[' || c == '{') {
            if (++openings >= SKIFF_ROMM_JSON_NODES_MAX) {
                return JSON_SHAPE_TOO_MANY_VALUES;
            }
        }
    }
    return JSON_SHAPE_OK;
}

/* The whole body as one JSON value, followed by nothing but blanks. */
/* Wipes size bytes so the compiler cannot drop the stores. Does nothing for NULL. */
static void wipe(char *bytes, size_t size) {
    if (bytes == NULL) {
        return;
    }
    volatile char *target = bytes;
    for (size_t i = 0; i < size; i++) {
        target[i] = '\0';
    }
}

void skiff_romm_json_wipe_strings(cJSON *item) {
    /* Depth first without recursion: where to carry on at each level above the current one.
     * cJSON refuses trees nested deeper than CJSON_NESTING_LIMIT, so this always has room. */
    cJSON *resume[CJSON_NESTING_LIMIT + 1];
    size_t depth = 0;
    cJSON *current = item;
    while (current != NULL || depth > 0) {
        if (current == NULL) {
            current = resume[--depth];
            continue;
        }
        if (cJSON_IsString(current) && current->valuestring != NULL) {
            wipe(current->valuestring, strlen(current->valuestring));
        }
        if (current->child != NULL && depth < sizeof resume / sizeof resume[0]) {
            resume[depth++] = current->next;
            current = current->child;
        } else {
            current = current->next;
        }
    }
}

/* Frees a tree, first wiping its strings when it may hold a credential. */
static void delete_tree(cJSON *root, int secret) {
    if (secret) {
        skiff_romm_json_wipe_strings(root);
    }
    cJSON_Delete(root);
}

/* The whole body as one JSON value, followed by nothing but blanks; a refused tree holding a
 * credential is wiped before it is freed. *too_large (when not NULL) says a body was refused for
 * holding more values than SKIFF_ROMM_JSON_NODES_MAX. */
static cJSON *parse_json_tree(const char *json, size_t length, int secret, int *too_large) {
    if (json == NULL || length == 0) {
        return NULL;
    }
    const json_shape_result shape = json_shape(json, length);
    if (shape != JSON_SHAPE_OK) {
        if (too_large != NULL && shape == JSON_SHAPE_TOO_MANY_VALUES) {
            *too_large = 1;
        }
        return NULL;
    }
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(json, length, &end, 0);
    if (root == NULL || end == NULL || end < json || (size_t)(end - json) > length) {
        delete_tree(root, secret);
        return NULL;
    }
    for (const char *rest = end; rest < json + length; rest++) {
        if (!is_json_blank(*rest)) {
            delete_tree(root, secret);
            return NULL;
        }
    }
    return root;
}

static cJSON *parse_json(const char *json, size_t length) {
    return parse_json_tree(json, length, 0, NULL);
}

/* ---- Shared with src/romm/saves.c and collections.c (romm_internal.h) ---- */

cJSON *skiff_romm_parse_json(const char *json, size_t length) { return parse_json(json, length); }

cJSON *skiff_romm_parse_json_capped(const char *json, size_t length, int *too_large) {
    if (too_large != NULL) {
        *too_large = 0;
    }
    if (json != NULL && length > SKIFF_ROMM_BODY_MAX) {
        if (too_large != NULL) {
            *too_large = 1;
        }
        return NULL;
    }
    return parse_json_tree(json, length, 0, too_large);
}

int skiff_romm_read_count(const cJSON *object, const char *name, uint64_t *out) {
    return read_count(object, name, out);
}

int skiff_romm_read_text(const cJSON *object, const char *name, char *out, size_t out_size) {
    return read_text(object, name, out, out_size);
}

int skiff_romm_read_optional_text(const cJSON *object, const char *name, char *out,
                                  size_t out_size) {
    return read_optional_text(object, name, out, out_size);
}

int skiff_romm_read_display_name(const cJSON *object, const char *name, char *out,
                                 size_t out_size) {
    skiff_romm_name_status status = SKIFF_ROMM_NAME_OK;
    return read_name(object, name, 0, out, out_size, &status);
}

int skiff_romm_is_printable_text(const char *text) { return is_printable_text(text); }

size_t skiff_romm_control_length(const char *text) { return control_length(text); }

static int fill_rom_page(const cJSON *root, skiff_romm_rom_page *out) {
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (!cJSON_IsObject(root) || !cJSON_IsArray(items) || !read_count(root, "total", &out->total) ||
        !read_count(root, "offset", &out->offset)) {
        return 0;
    }
    const int count = cJSON_GetArraySize(items);
    if (count < 0 || (size_t)count > SKIFF_ROMM_PAGE_SIZE) {
        return 0;
    }
    out->count = (size_t)count;
    /* Past the total there is nothing to list. */
    if (out->offset > out->total || out->count > out->total - out->offset) {
        return 0;
    }
    for (int i = 0; i < count; i++) {
        read_cover_path(cJSON_GetArrayItem(items, i), out->covers[i], sizeof out->covers[i]);
        if (!parse_summary(cJSON_GetArrayItem(items, i), &out->items[i])) {
            return 0;
        }
    }
    return 1;
}

/* Validate each item against the requested platform or bounded platform set. */
static int on_platform(const skiff_romm_rom_page *page, const skiff_romm_list_query *query) {
    for (size_t i = 0; i < page->count; i++) {
        const uint64_t id = page->items[i].platform_id;
        int match = !query->system_count && id == query->platform_id;
        for (size_t j = 0; j < query->system_count; j++) {
            match |= query->systems[j] == id;
        }
        if (!match) {
            return 0;
        }
    }
    return 1;
}

skiff_err skiff_romm_parse_rom_page(const char *json, size_t length, skiff_romm_rom_page *out) {
    if (out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    cJSON *root = parse_json(json, length);
    const int ok = root != NULL && fill_rom_page(root, out);
    cJSON_Delete(root);
    if (!ok) {
        memset(out, 0, sizeof *out);
        return SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    return SKIFF_OK;
}

/* ---- Formats RomM converts downloads into ---- */

static const char *const FORMAT_NAMES[SKIFF_ROMM_FORMAT_COUNT] = {
    [SKIFF_ROMM_FORMAT_ISO] = "iso",
    [SKIFF_ROMM_FORMAT_CSO] = "cso",
    [SKIFF_ROMM_FORMAT_ZSO] = "zso",
    [SKIFF_ROMM_FORMAT_PBP] = "pbp",
};

const char *skiff_romm_format_name(skiff_romm_format format) {
    return format > SKIFF_ROMM_FORMAT_STORED && format < SKIFF_ROMM_FORMAT_COUNT
               ? FORMAT_NAMES[format]
               : NULL;
}

static unsigned format_bit(skiff_romm_format format) { return 1U << (unsigned)format; }

int skiff_romm_rom_offers(const skiff_romm_rom *rom, skiff_romm_format format) {
    return rom != NULL && skiff_romm_format_name(format) != NULL &&
           (rom->download_formats & format_bit(format)) != 0;
}

/* RomM 5.4's download_formats as skiff_romm_rom.download_formats: the names Skiff requests, out of
 * a list of names; anything else is 0. */
static unsigned read_download_formats(const cJSON *root) {
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, ROM_DOWNLOAD_FORMATS);
    if (!cJSON_IsArray(list)) {
        return 0;
    }
    unsigned formats = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, list) {
        if (!cJSON_IsString(item)) {
            return 0;
        }
        for (int f = SKIFF_ROMM_FORMAT_STORED + 1; f < SKIFF_ROMM_FORMAT_COUNT; f++) {
            if (strcmp(item->valuestring, FORMAT_NAMES[f]) == 0) {
                formats |= format_bit((skiff_romm_format)f);
            }
        }
    }
    return formats;
}

static int fill_rom(const cJSON *root, skiff_romm_rom *out) {
    const cJSON *files = cJSON_GetObjectItemCaseSensitive(root, "files");
    if (!parse_summary(root, &out->summary) || !cJSON_IsArray(files)) {
        return 0;
    }
    const int count = cJSON_GetArraySize(files);
    if (count < 0) {
        return 0;
    }
    out->file_count = (size_t)count;
    /* Every file is checked; the first SKIFF_ROMM_FILES_MAX are kept. */
    for (int i = 0; i < count; i++) {
        skiff_romm_file file;
        if (!parse_file(cJSON_GetArrayItem(files, i), out->summary.id, &file)) {
            return 0;
        }
        if (i < SKIFF_ROMM_FILES_MAX) {
            take_rom_name_status(&out->summary, &file);
            out->files[i] = file;
            out->stored_count++;
        }
    }
    read_cover_path(root, out->cover_path, sizeof out->cover_path);
    skiff_romm_read_metadata(root, &out->metadata);
    out->download_formats = read_download_formats(root);
    return 1;
}

skiff_err skiff_romm_parse_rom(const char *json, size_t length, skiff_romm_rom *out) {
    if (out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    cJSON *root = parse_json(json, length);
    const int ok = root != NULL && fill_rom(root, out);
    cJSON_Delete(root);
    if (!ok) {
        memset(out, 0, sizeof *out);
        return SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    return SKIFF_OK;
}

/* ---- The version policy ---- */

/* Reads a decimal number at *text, moving past it; 0 when there is none or it is too large. */
static int take_number(const char **text, int *out) {
    if (!is_digit(**text)) {
        return 0;
    }
    int64_t value = 0;
    while (is_digit(**text)) {
        value = value * DECIMAL_BASE + (**text - '0');
        if (value > INT32_MAX) {
            return 0;
        }
        (*text)++;
    }
    *out = (int)value;
    return 1;
}

/* "major.minor[.patch][anything]", e.g. "5.3.1" or "5.4.0-beta.1". */
static int parse_version(const char *text, skiff_romm_server *out) {
    const char *cursor = text;
    if (!take_number(&cursor, &out->major) || *cursor != '.') {
        return 0;
    }
    cursor++;
    if (!take_number(&cursor, &out->minor)) {
        return 0;
    }
    if (*cursor == '.') {
        cursor++;
        if (!take_number(&cursor, &out->patch)) {
            out->patch = 0;
        }
    }
    return 1;
}

int skiff_romm_server_syncs_saves(const skiff_romm_server *server) {
    if (server == NULL) {
        return 0;
    }
    return !server->version_known || server->major > SKIFF_ROMM_SAVES_MIN_MAJOR ||
           (server->major == SKIFF_ROMM_SAVES_MIN_MAJOR &&
            server->minor >= SKIFF_ROMM_SAVES_MIN_MINOR);
}

skiff_err skiff_romm_check_version(const char *version, skiff_romm_server *out) {
    if (out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    if (version == NULL || version[0] == '\0' || strlen(version) >= sizeof out->version ||
        !is_printable_text(version)) {
        return SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    memcpy(out->version, version, strlen(version) + 1);
    out->version_known = parse_version(version, out);
    if (!out->version_known) {
        out->major = 0;
        out->minor = 0;
        out->patch = 0;
        out->newer_than_tested = 1;
        return SKIFF_OK;
    }
    if (out->major < SKIFF_ROMM_MIN_MAJOR ||
        (out->major == SKIFF_ROMM_MIN_MAJOR && out->minor < SKIFF_ROMM_MIN_MINOR)) {
        return SKIFF_ERR_ROMM_UNSUPPORTED_VERSION;
    }
    out->newer_than_tested =
        out->major > SKIFF_ROMM_TESTED_MAJOR ||
        (out->major == SKIFF_ROMM_TESTED_MAJOR && out->minor > SKIFF_ROMM_TESTED_MINOR);
    return SKIFF_OK;
}

/* ---- Requests ---- */

/* Collects a JSON response in a buffer that grows up to SKIFF_ROMM_BODY_MAX. */
typedef struct body_sink {
    const skiff_http_response *response;
    /* Keep the body of an error status too: pairing reads its state from a 400's JSON. */
    int keep_errors;
    /* The body may hold a credential (pairing's device code or token): every copy of it is wiped
     * before its memory is given back. */
    int secret;
    /* The body was refused for being over SKIFF_ROMM_BODY_MAX. */
    int too_large;
    char *data;
    size_t used;
    size_t capacity;
} body_sink;

static int is_success(long status) {
    enum { FIRST_SUCCESS = 200, FIRST_REDIRECT = 300 };
    return status >= FIRST_SUCCESS && status < FIRST_REDIRECT;
}

/* The sink's buffer at capacity bytes; realloc() would leave a secret behind in the old block. */
static char *grow(const body_sink *sink, size_t capacity) {
    if (!sink->secret) {
        return realloc(sink->data, capacity);
    }
    char *grown = malloc(capacity);
    if (grown != NULL && sink->data != NULL) {
        memcpy(grown, sink->data, sink->used);
        wipe(sink->data, sink->capacity);
        free(sink->data);
    }
    return grown;
}

static skiff_err collect_body(void *ctx, const unsigned char *data, size_t size) {
    body_sink *sink = ctx;
    /* An error page is judged by its status alone, unless the caller reads it. */
    if (!sink->keep_errors && !is_success(sink->response->status)) {
        return SKIFF_OK;
    }
    if ((sink->response->has_content_length &&
         sink->response->content_length > SKIFF_ROMM_BODY_MAX) ||
        size > SKIFF_ROMM_BODY_MAX - sink->used) {
        sink->too_large = 1;
        return SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    if (sink->used + size > sink->capacity) {
        size_t capacity = sink->capacity == 0 ? BODY_INITIAL_BYTES : sink->capacity;
        while (capacity < sink->used + size) {
            capacity = capacity > SKIFF_ROMM_BODY_MAX / 2 ? SKIFF_ROMM_BODY_MAX : capacity * 2;
        }
        char *grown = grow(sink, capacity);
        if (grown == NULL) {
            return SKIFF_ERR_NO_MEMORY;
        }
        sink->data = grown;
        sink->capacity = capacity;
    }
    memcpy(sink->data + sink->used, data, size);
    sink->used += size;
    return SKIFF_OK;
}

/* Sends one request to base + path, with body (NULL for none) as a POST's body, and parses the
 * response body as JSON into *out (NULL when it is not JSON; free it with cJSON_Delete()). Bodies
 * of error statuses are read only with keep_errors. Returns the transport's error; the HTTP status
 * is left to the caller in *status. *too_large (when not NULL) says the body was refused for its
 * size or its number of values rather than for what it holds. */
static skiff_err send_json(skiff_romm_client *client, skiff_http_method method, const char *path,
                           const skiff_romm_body *body, int with_token, int keep_errors,
                           long *status, cJSON **out, int *too_large) {
    /* Only pairing reads error bodies, and only pairing's bodies hold credentials. */
    const int secret = keep_errors;
    *out = NULL;
    *status = 0;
    char url[SKIFF_ROMM_REQUEST_URL_MAX];
    const int written = snprintf(url, sizeof url, "%s%s", client->base_url, path);
    if (written < 0 || (size_t)written >= sizeof url) {
        return SKIFF_ERR_INVALID_ARG;
    }
    skiff_http_header authorization = {HEADER_AUTHORIZATION, client->authorization};
    const int send_token = with_token && client->authorization[0] != '\0';
    skiff_http_response response;
    body_sink sink = {&response, keep_errors, secret, 0, NULL, 0, 0};
    skiff_http_request request;
    memset(&request, 0, sizeof request);
    request.method = method;
    request.url = url;
    request.headers = send_token ? &authorization : NULL;
    request.header_count = send_token ? 1 : 0;
    if (body != NULL && body->json != NULL) {
        request.body = body->json;
        request.body_size = strlen(body->json);
        request.content_type = CONTENT_TYPE_JSON;
    } else if (body != NULL) {
        request.read_body = body->read;
        request.read_ctx = body->read_ctx;
        request.body_size = body->size;
        request.content_type = body->content_type;
    }
    request.long_transfer = body != NULL && body->long_transfer;
    request.on_body = collect_body;
    request.body_ctx = &sink;
    const skiff_err err = skiff_transport_perform(client->transport, &request, &response);
    *status = response.status;
    if (err == SKIFF_OK && (keep_errors || is_success(response.status))) {
        *out = parse_json_tree(sink.data, sink.used, secret, too_large);
    }
    if (too_large != NULL && sink.too_large) {
        *too_large = 1;
    }
    if (secret) {
        wipe(sink.data, sink.capacity);
    }
    free(sink.data);
    return err;
}

/* GETs base + path and parses the body as JSON into *out (free it with cJSON_Delete()); *too_large
 * as send_json() sets it. */
static skiff_err get_json_capped(skiff_romm_client *client, const char *path, int with_token,
                                 cJSON **out, int *too_large) {
    long status = 0;
    skiff_err err =
        send_json(client, SKIFF_HTTP_GET, path, NULL, with_token, 0, &status, out, too_large);
    if (err == SKIFF_OK) {
        err = skiff_http_status_error(status);
    }
    if (err == SKIFF_OK && *out == NULL) {
        err = SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    if (err != SKIFF_OK) {
        cJSON_Delete(*out);
        *out = NULL;
    }
    return err;
}

static skiff_err get_json(skiff_romm_client *client, const char *path, int with_token,
                          cJSON **out) {
    return get_json_capped(client, path, with_token, out, NULL);
}

skiff_err skiff_romm_get_json(skiff_romm_client *client, const char *path, cJSON **out,
                              int *too_large) {
    if (out != NULL) {
        *out = NULL;
    }
    if (too_large != NULL) {
        *too_large = 0;
    }
    if (client == NULL || client->transport == NULL || client->base_url[0] == '\0' ||
        path == NULL || strlen(path) > SKIFF_ROMM_REQUEST_PATH_MAX || out == NULL ||
        too_large == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    return get_json_capped(client, path, 1, out, too_large);
}

skiff_err skiff_romm_post_json(skiff_romm_client *client, const char *path, const char *json_body,
                               long *status, cJSON **out) {
    if (out != NULL) {
        *out = NULL;
    }
    if (status != NULL) {
        *status = 0;
    }
    if (client == NULL || client->transport == NULL || client->base_url[0] == '\0' ||
        path == NULL || json_body == NULL || status == NULL || out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    const skiff_romm_body body = {.json = json_body};
    return send_json(client, SKIFF_HTTP_POST, path, &body, 0, 1, status, out, NULL);
}

skiff_err skiff_romm_request_json(skiff_romm_client *client, skiff_http_method method,
                                  const char *path, const skiff_romm_body *body, long *status,
                                  cJSON **out) {
    if (out != NULL) {
        *out = NULL;
    }
    if (status != NULL) {
        *status = 0;
    }
    if (client == NULL || client->transport == NULL || client->base_url[0] == '\0' ||
        path == NULL || strlen(path) > SKIFF_ROMM_REQUEST_PATH_MAX || status == NULL ||
        out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    return send_json(client, method, path, body, 1, 0, status, out, NULL);
}

/* ---- The client ---- */

static int is_token_text(const char *token) {
    for (const char *c = token; *c != '\0'; c++) {
        const unsigned char byte = (unsigned char)*c;
        if (byte <= (unsigned char)' ' || byte >= ASCII_DELETE) {
            return 0;
        }
    }
    return 1;
}

skiff_err skiff_romm_client_init(skiff_romm_client *client, skiff_transport *transport,
                                 const char *base_url, const char *token) {
    if (client == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    memset(client, 0, sizeof *client);
    if (transport == NULL || base_url == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    size_t length = strlen(base_url);
    while (length > 0 && base_url[length - 1] == '/') {
        length--;
    }
    if (!skiff_http_url_scheme_valid(base_url) || length >= sizeof client->base_url) {
        return SKIFF_ERR_CONFIG_INVALID_VALUE;
    }
    if (token != NULL && token[0] != '\0') {
        const int written = snprintf(client->authorization, sizeof client->authorization,
                                     BEARER_PREFIX "%s", token);
        /* The same limit config.ini puts on a token. */
        if (strlen(token) >= SKIFF_CONFIG_TOKEN_MAX || !is_token_text(token) || written < 0 ||
            (size_t)written >= sizeof client->authorization) {
            skiff_romm_client_clear(client);
            return SKIFF_ERR_INVALID_ARG;
        }
    }
    memcpy(client->base_url, base_url, length);
    client->base_url[length] = '\0';
    client->transport = transport;
    return SKIFF_OK;
}

void skiff_romm_client_clear(skiff_romm_client *client) {
    if (client != NULL) {
        /* volatile, so the compiler cannot drop a wipe of memory that is not read again. */
        volatile char *secret = client->authorization;
        for (size_t i = 0; i < sizeof client->authorization; i++) {
            secret[i] = '\0';
        }
    }
}

size_t skiff_romm_auth_header(const skiff_romm_client *client, skiff_http_header *out) {
    if (client == NULL || out == NULL || client->authorization[0] == '\0') {
        return 0;
    }
    out->name = HEADER_AUTHORIZATION;
    out->value = client->authorization;
    return 1;
}

static int client_ready(const skiff_romm_client *client) {
    return client != NULL && client->transport != NULL && client->base_url[0] != '\0';
}

/* RomM 5.4's DEVICE_INSTALL.ENABLED, true or nothing: a missing key (RomM 5.3) or any other value
 * only means no sends, so it never refuses the heartbeat. */
static int read_installs_enabled(const cJSON *root) {
    const cJSON *install = cJSON_GetObjectItemCaseSensitive(root, HEARTBEAT_DEVICE_INSTALL);
    return cJSON_IsObject(install) &&
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(install, HEARTBEAT_ENABLED));
}

/* RomM 5.4's CONVERTO.ENABLED, read as DEVICE_INSTALL.ENABLED is: true or nothing. */
static int read_conversion_enabled(const cJSON *root) {
    const cJSON *converto = cJSON_GetObjectItemCaseSensitive(root, HEARTBEAT_CONVERTO);
    return cJSON_IsObject(converto) &&
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(converto, HEARTBEAT_ENABLED));
}

skiff_err skiff_romm_heartbeat(skiff_romm_client *client, skiff_romm_server *out) {
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    if (!client_ready(client) || out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    cJSON *root = NULL;
    skiff_err err = get_json(client, PATH_HEARTBEAT, 0, &root);
    if (err == SKIFF_OK) {
        const cJSON *system = cJSON_GetObjectItemCaseSensitive(root, "SYSTEM");
        const cJSON *version = cJSON_GetObjectItemCaseSensitive(system, "VERSION");
        err = cJSON_IsString(version) ? skiff_romm_check_version(version->valuestring, out)
                                      : SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    if (err == SKIFF_OK) {
        out->installs_enabled = read_installs_enabled(root);
        out->conversion_enabled = read_conversion_enabled(root);
    }
    cJSON_Delete(root);
    return err;
}

static int parse_platform(const cJSON *item, skiff_romm_platform *out) {
    memset(out, 0, sizeof *out);
    return cJSON_IsObject(item) && read_count(item, "id", &out->id) &&
           read_text(item, "slug", out->slug, sizeof out->slug) &&
           read_optional_text(item, "display_name", out->name, sizeof out->name) &&
           read_count(item, "rom_count", &out->rom_count);
}

/* The element of a platform array whose slug is slug, or NULL. */
static const cJSON *find_by_slug(const cJSON *platforms, const char *slug) {
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, platforms) {
        const cJSON *item_slug = cJSON_GetObjectItemCaseSensitive(item, "slug");
        if (cJSON_IsString(item_slug) && strcmp(item_slug->valuestring, slug) == 0) {
            return item;
        }
    }
    return NULL;
}

skiff_err skiff_romm_find_platforms(skiff_romm_client *client, const char *const *slugs,
                                    size_t count, skiff_romm_platform *out) {
    if (out != NULL && count > 0) {
        memset(out, 0, count * sizeof *out);
    }
    if (!client_ready(client) || slugs == NULL || count == 0 || out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < count; i++) {
        if (slugs[i] == NULL || slugs[i][0] == '\0') {
            return SKIFF_ERR_INVALID_ARG;
        }
    }
    cJSON *root = NULL;
    skiff_err err = get_json(client, PATH_PLATFORMS, 1, &root);
    if (err == SKIFF_OK && !cJSON_IsArray(root)) {
        err = SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    for (size_t i = 0; err == SKIFF_OK && i < count; i++) {
        const cJSON *match = find_by_slug(root, slugs[i]);
        if (match != NULL && (!parse_platform(match, &out[i]) || out[i].id == 0)) {
            err = SKIFF_ERR_ROMM_BAD_RESPONSE;
        }
    }
    cJSON_Delete(root);
    if (err != SKIFF_OK) {
        memset(out, 0, count * sizeof *out);
    }
    return err;
}

skiff_err skiff_romm_find_platform(skiff_romm_client *client, const char *slug,
                                   skiff_romm_platform *out) {
    if (out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    const skiff_err err = skiff_romm_find_platforms(client, &slug, 1, out);
    return err == SKIFF_OK && out->id == 0 ? SKIFF_ERR_ROMM_NOT_FOUND : err;
}

skiff_err skiff_romm_list_roms(skiff_romm_client *client, const skiff_romm_list_query *query,
                               uint64_t offset, size_t limit, skiff_romm_rom_page *out) {
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    if (!client_ready(client) || query == NULL || out == NULL || limit == 0 ||
        limit > SKIFF_ROMM_PAGE_SIZE) {
        return SKIFF_ERR_INVALID_ARG;
    }
    char filter[sizeof ROM_LIST_SMART_COLLECTION + DECIMAL_DIGITS_MAX];
    switch (query->filter) {
    case SKIFF_ROMM_LIST_ALL:
        filter[0] = '\0';
        break;
    case SKIFF_ROMM_LIST_FAVOURITES:
        snprintf(filter, sizeof filter, "%s", ROM_LIST_FAVOURITES);
        break;
    case SKIFF_ROMM_LIST_WITH_SAVES:
        snprintf(filter, sizeof filter, "%s", ROM_LIST_WITH_SAVES);
        break;
    case SKIFF_ROMM_LIST_COLLECTION:
    case SKIFF_ROMM_LIST_SMART_COLLECTION:
        /* RomM refuses id 0 (422): it is no collection. */
        if (query->collection_id == 0) {
            return SKIFF_ERR_INVALID_ARG;
        }
        snprintf(filter, sizeof filter, "%s%llu",
                 query->filter == SKIFF_ROMM_LIST_COLLECTION ? ROM_LIST_COLLECTION
                                                             : ROM_LIST_SMART_COLLECTION,
                 (unsigned long long)query->collection_id);
        break;
    default:
        return SKIFF_ERR_INVALID_ARG;
    }
    if (query->system_count > SKIFF_ROMM_SYSTEMS_MAX) {
        return SKIFF_ERR_INVALID_ARG;
    }
    char platforms[SKIFF_ROMM_SYSTEMS_MAX * 40];
    size_t used = 0;
    for (size_t i = 0; i < (query->system_count ? query->system_count : 1); i++) {
        const uint64_t id = query->system_count ? query->systems[i] : query->platform_id;
        if (query->system_count && !id) {
            return SKIFF_ERR_INVALID_ARG;
        }
        int n = snprintf(platforms + used, sizeof platforms - used, "%cplatform_ids=%llu",
                         i ? '&' : '?', (unsigned long long)id);
        if (n < 0 || (size_t)n >= sizeof platforms - used) {
            return SKIFF_ERR_BUFFER_TOO_SMALL;
        }
        used += (size_t)n;
    }
    char path[SKIFF_ROMM_REQUEST_PATH_MAX];
    const int written = snprintf(
        path, sizeof path, PATH_ROMS "%s&limit=%zu&offset=%llu" ROM_LIST_QUERY "%s%s", platforms,
        limit, (unsigned long long)offset, filter, query->with_files ? ROM_LIST_WITH_FILES : "");
    /* A path cut short would ask for another list. */
    if (written < 0 || (size_t)written >= sizeof path) {
        return SKIFF_ERR_INVALID_ARG;
    }
    cJSON *root = NULL;
    skiff_err err = get_json(client, path, 1, &root);
    /* The page must be the one asked for: never show another page's ROMs under this offset. */
    if (err == SKIFF_OK && (!fill_rom_page(root, out) || out->offset != offset ||
                            out->count > limit || !on_platform(out, query))) {
        err = SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    cJSON_Delete(root);
    if (err != SKIFF_OK) {
        memset(out, 0, sizeof *out);
    }
    return err;
}

skiff_err skiff_romm_get_rom(skiff_romm_client *client, uint64_t rom_id, skiff_romm_rom *out) {
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    if (!client_ready(client) || out == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    char path[SKIFF_ROMM_URL_MAX];
    snprintf(path, sizeof path, PATH_ROMS "/%llu", (unsigned long long)rom_id);
    cJSON *root = NULL;
    skiff_err err = get_json(client, path, 1, &root);
    /* A different ROM under this id would download the wrong file. */
    if (err == SKIFF_OK && (!fill_rom(root, out) || out->summary.id != rom_id)) {
        err = SKIFF_ERR_ROMM_BAD_RESPONSE;
    }
    cJSON_Delete(root);
    if (err != SKIFF_OK) {
        memset(out, 0, sizeof *out);
    }
    return err;
}

/* ---- URLs ---- */

static int is_unreserved(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || is_digit(c) ||
           (c != '\0' && strchr(UNRESERVED_SYMBOLS, c) != NULL);
}

/*
 * Appends text to the string in out (out_size > 0) with every byte that is neither unreserved nor
 * in kept percent-encoded. SKIFF_ERR_BUFFER_TOO_SMALL (out emptied) when the result does not fit.
 */
static skiff_err append_encoded(char *out, size_t out_size, const char *text, const char *kept) {
    size_t used = strlen(out);
    for (const char *c = text; *c != '\0'; c++) {
        const int plain = is_unreserved(*c) || strchr(kept, *c) != NULL;
        const size_t needed = plain ? 1 : 3;
        if (needed >= out_size - used) {
            out[0] = '\0';
            return SKIFF_ERR_BUFFER_TOO_SMALL;
        }
        if (plain) {
            out[used++] = *c;
        } else {
            const unsigned char byte = (unsigned char)*c;
            out[used++] = '%';
            out[used++] = HEX_DIGITS[byte >> 4];
            out[used++] = HEX_DIGITS[byte & 0x0F];
        }
    }
    out[used] = '\0';
    return SKIFF_OK;
}

/* Writes prefix into out, then text encoded as append_encoded() does. */
static skiff_err write_encoded(char *out, size_t out_size, const char *prefix, const char *text,
                               const char *kept) {
    const size_t used = strlen(prefix);
    if (used >= out_size) {
        out[0] = '\0';
        return SKIFF_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, prefix, used + 1);
    return append_encoded(out, out_size, text, kept);
}

skiff_err skiff_romm_append_encoded(char *out, size_t out_size, const char *text) {
    if (out == NULL || out_size == 0 || text == NULL || strlen(out) >= out_size) {
        return SKIFF_ERR_INVALID_ARG;
    }
    return append_encoded(out, out_size, text, "");
}

/* The download URL of file, with "&file_ids=<file_id>" after its format for a file_id but 0. */
static skiff_err content_url(const skiff_romm_client *client, uint64_t rom_id,
                             const skiff_romm_file *file, skiff_romm_format format,
                             uint64_t file_id, char *out, size_t out_size) {
    if (out != NULL && out_size > 0) {
        out[0] = '\0';
    }
    const char *format_name = skiff_romm_format_name(format);
    /* A name that is not OK is a display form: requesting it would ask RomM for another file. */
    if (!client_ready(client) || file == NULL || file->name_status != SKIFF_ROMM_NAME_OK ||
        file->file_name[0] == '\0' || out == NULL || out_size == 0 ||
        (format != SKIFF_ROMM_FORMAT_STORED && format_name == NULL)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    char prefix[SKIFF_ROMM_URL_MAX];
    snprintf(prefix, sizeof prefix, "%s" PATH_ROMS "/%llu/content/", client->base_url,
             (unsigned long long)rom_id);
    /* A '#', '?' or '/' in a file name must not end or split the path. */
    const skiff_err err = write_encoded(out, out_size, prefix, file->file_name, "");
    if (err != SKIFF_OK || format_name == NULL) {
        return err;
    }
    char member[sizeof CONTENT_FILE_QUERY + FILE_ID_TEXT_MAX] = "";
    if (file_id != 0) {
        snprintf(member, sizeof member, CONTENT_FILE_QUERY "%llu", (unsigned long long)file_id);
    }
    const size_t used = strlen(out);
    const size_t query = strlen(CONTENT_FORMAT_QUERY) + strlen(format_name) + strlen(member);
    if (query >= out_size - used) {
        out[0] = '\0';
        return SKIFF_ERR_BUFFER_TOO_SMALL;
    }
    snprintf(out + used, out_size - used, CONTENT_FORMAT_QUERY "%s%s", format_name, member);
    return SKIFF_OK;
}

skiff_err skiff_romm_content_url(const skiff_romm_client *client, uint64_t rom_id,
                                 const skiff_romm_file *file, skiff_romm_format format, char *out,
                                 size_t out_size) {
    return content_url(client, rom_id, file, format, 0, out, out_size);
}

skiff_err skiff_romm_member_url(const skiff_romm_client *client, uint64_t rom_id,
                                const skiff_romm_file *file, skiff_romm_format format, char *out,
                                size_t out_size) {
    if (file == NULL || file->id == 0 || skiff_romm_format_name(format) == NULL) {
        if (out != NULL && out_size > 0) {
            out[0] = '\0';
        }
        return SKIFF_ERR_INVALID_ARG;
    }
    return content_url(client, rom_id, file, format, file->id, out, out_size);
}

skiff_err skiff_romm_cover_url(const skiff_romm_client *client, const char *cover_path, char *out,
                               size_t out_size) {
    if (out != NULL && out_size > 0) {
        out[0] = '\0';
    }
    if (!client_ready(client) || cover_path == NULL || !is_cover_path(cover_path) || out == NULL ||
        out_size == 0) {
        return SKIFF_ERR_INVALID_ARG;
    }
    return write_encoded(out, out_size, client->base_url, cover_path, COVER_URL_SYMBOLS);
}

skiff_err skiff_romm_get_cover(skiff_romm_client *client, const char *cover_path,
                               unsigned char **out, size_t *size) {
    if (out != NULL) {
        *out = NULL;
    }
    if (size != NULL) {
        *size = 0;
    }
    if (!client_ready(client) || cover_path == NULL || out == NULL || size == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    char url[SKIFF_ROMM_COVER_URL_MAX];
    skiff_err err = skiff_romm_cover_url(client, cover_path, url, sizeof url);
    if (err != SKIFF_OK) {
        return err;
    }
    skiff_http_response response;
    body_sink sink = {&response, 0, 0, 0, NULL, 0, 0};
    skiff_http_request request;
    memset(&request, 0, sizeof request);
    request.method = SKIFF_HTTP_GET;
    request.url = url;
    request.on_body = collect_body;
    request.body_ctx = &sink;
    /* RomM's web server serves covers to anyone: the token stays off this request. */
    err = skiff_transport_perform(client->transport, &request, &response);
    if (err == SKIFF_OK) {
        err = skiff_http_status_error(response.status);
    }
    if (err == SKIFF_OK && sink.used == 0) {
        err = SKIFF_ERR_ROMM_COVER_DAMAGED;
    }
    if (err != SKIFF_OK) {
        free(sink.data);
        return err;
    }
    *out = (unsigned char *)sink.data;
    *size = sink.used;
    return SKIFF_OK;
}
