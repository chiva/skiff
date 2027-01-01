#include "skiff/config.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTION_SKIFF SKIFF_CONFIG_SECTION_SKIFF
#define SECTION_SERVER SKIFF_CONFIG_SECTION_SERVER
#define SECTION_NETWORK SKIFF_CONFIG_SECTION_NETWORK
#define SECTION_DOWNLOADS SKIFF_CONFIG_SECTION_DOWNLOADS
#define SECTION_AUTH SKIFF_CONFIG_SECTION_AUTH
#define SECTION_MTLS "mtls"
#define SECTION_HEADERS "headers"
#define SECTION_LOG "log"
#define KEY_VERSION "version"
#define KEY_URL SKIFF_CONFIG_KEY_URL
#define KEY_PROFILE SKIFF_CONFIG_KEY_PROFILE
#define KEY_ROMM_NOTICE SKIFF_CONFIG_KEY_ROMM_NOTICE
#define KEY_FROM_ROMM SKIFF_CONFIG_KEY_FROM_ROMM
#define KEY_CA_FILE "ca_file"
#define KEY_TOKEN SKIFF_CONFIG_KEY_TOKEN
#define KEY_DEVICE_IDENTIFIER SKIFF_CONFIG_KEY_DEVICE_IDENTIFIER
#define KEY_DEVICE_ID SKIFF_CONFIG_KEY_DEVICE_ID
#define KEY_SCOPES SKIFF_CONFIG_KEY_SCOPES
/* Between the scopes of [auth] scopes. */
#define SCOPES_SEPARATOR ","
#define KEY_CERT_FILE "cert_file"
#define KEY_KEY_FILE "key_file"
#define KEY_LEVEL "level"
/* Windows Notepad starts a UTF-8 file with it. */
#define UTF8_BOM "\xEF\xBB\xBF"
#define UTF8_BOM_LENGTH 3
#define DECIMAL_BASE 10
#define ASCII_DELETE 0x7F
#define EOL_LF "\n"
#define EOL_CRLF "\r\n"
/* Characters RFC 9110 allows in a header name besides letters and digits. */
#define HEADER_NAME_SYMBOLS "!#$%&'*+-.^_`|~"

/* Headers Skiff sets itself: the token goes in Authorization, and Host follows the server address.
 * Range and If-Range are refused by skiff_http_headers_valid(). */
static const char *const RESERVED_HEADERS[] = {"authorization", "host"};

typedef enum value_kind {
    VALUE_VERSION,
    VALUE_URL,
    VALUE_FILE_NAME,
    VALUE_TOKEN,
    VALUE_LOG_LEVEL,
    VALUE_PROFILE,
    /* on or off. */
    VALUE_VIEW,
    VALUE_DETAILS,
    VALUE_SWITCH,
} value_kind;

#define FIELD(name) offsetof(skiff_config, name), sizeof(((skiff_config *)NULL)->name)

typedef struct known_key {
    const char *section;
    const char *key;
    value_kind kind;
    /* Where the value goes in skiff_config; unused for the version, the log level, the profile
     * and the from_romm switch. */
    size_t offset;
    size_t size;
} known_key;

// clang-format off
static const known_key KNOWN_KEYS[] = {
    {SECTION_SKIFF, KEY_VERSION, VALUE_VERSION, 0, 0},
    {SECTION_SKIFF, KEY_ROMM_NOTICE, VALUE_TOKEN, FIELD(romm_notice)},
    {SECTION_SERVER, KEY_URL, VALUE_URL, FIELD(server_url)},
    {SECTION_SERVER, KEY_CA_FILE, VALUE_FILE_NAME, FIELD(ca_file)},
    {SECTION_AUTH, KEY_TOKEN, VALUE_TOKEN, FIELD(token)},
    {SECTION_AUTH, KEY_DEVICE_IDENTIFIER, VALUE_TOKEN, FIELD(device_identifier)},
    {SECTION_AUTH, KEY_DEVICE_ID, VALUE_TOKEN, FIELD(device_id)},
    {SECTION_AUTH, KEY_SCOPES, VALUE_TOKEN, FIELD(scopes)},
    {SECTION_MTLS, KEY_CERT_FILE, VALUE_FILE_NAME, FIELD(cert_file)},
    {SECTION_MTLS, KEY_KEY_FILE, VALUE_FILE_NAME, FIELD(key_file)},
    {SECTION_LOG, KEY_LEVEL, VALUE_LOG_LEVEL, 0, 0},
    {SECTION_NETWORK, KEY_PROFILE, VALUE_PROFILE, 0, 0},
    {SECTION_DOWNLOADS, KEY_FROM_ROMM, VALUE_SWITCH, FIELD(from_romm)},
    {"ui", "details_view", VALUE_DETAILS, 0, 0},
    {"ui", "library_view", VALUE_VIEW, 0, 0},
    {"ui", "start_offline", VALUE_SWITCH, FIELD(start_offline)},
    {"ui", "reduced_motion", VALUE_SWITCH, FIELD(reduced_motion)},
    {"ui", "dynamic_backgrounds", VALUE_SWITCH, FIELD(dynamic_backgrounds)},
    {"ui", "artwork_prefetch", VALUE_SWITCH, FIELD(artwork_prefetch)},
};
// clang-format on

enum { KNOWN_KEY_COUNT = sizeof KNOWN_KEYS / sizeof KNOWN_KEYS[0] };

/* A piece of the text, not terminated. */
typedef struct span {
    const char *data;
    size_t length;
} span;

static int is_blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static span trim(span s) {
    while (s.length > 0 && is_blank(s.data[0])) {
        s.data++;
        s.length--;
    }
    while (s.length > 0 && is_blank(s.data[s.length - 1])) {
        s.length--;
    }
    return s;
}

static int equals_ignoring_case(span s, const char *word) {
    if (strlen(word) != s.length) {
        return 0;
    }
    for (size_t i = 0; i < s.length; i++) {
        if (ascii_lower(s.data[i]) != ascii_lower(word[i])) {
            return 0;
        }
    }
    return 1;
}

static int spans_equal_ignoring_case(span a, span b) {
    if (a.length != b.length) {
        return 0;
    }
    for (size_t i = 0; i < a.length; i++) {
        if (ascii_lower(a.data[i]) != ascii_lower(b.data[i])) {
            return 0;
        }
    }
    return 1;
}

static int has_bom(span text) {
    return text.length >= UTF8_BOM_LENGTH && memcmp(text.data, UTF8_BOM, UTF8_BOM_LENGTH) == 0;
}

static span span_of(const char *text) {
    span s = {text, strlen(text)};
    return s;
}

/* Copies s into out, cut to fit: only for naming a setting in an issue. */
static void copy_cut(span s, char *out, size_t out_size) {
    const size_t length = s.length < out_size - 1 ? s.length : out_size - 1;
    memcpy(out, s.data, length);
    out[length] = '\0';
}

/* Copies s into out; 0 if it does not fit. */
static int copy_whole(span s, char *out, size_t out_size) {
    if (s.length >= out_size) {
        return 0;
    }
    memcpy(out, s.data, s.length);
    out[s.length] = '\0';
    return 1;
}

static int is_control(char c) {
    const unsigned char byte = (unsigned char)c;
    return byte < (unsigned char)' ' || byte == ASCII_DELETE;
}

/* Printable ASCII without blanks: what a URL or a token is made of. */
static int is_visible_ascii(span s) {
    for (size_t i = 0; i < s.length; i++) {
        const unsigned char byte = (unsigned char)s.data[i];
        if (byte <= (unsigned char)' ' || byte >= ASCII_DELETE) {
            return 0;
        }
    }
    return 1;
}

static int has_control(span s) {
    for (size_t i = 0; i < s.length; i++) {
        if (is_control(s.data[i])) {
            return 1;
        }
    }
    return 0;
}

/* A file in the Skiff folder: no folder of its own, no device ("ms0:"), not "." or "..". */
static int is_plain_file_name(span s) {
    return memchr(s.data, '/', s.length) == NULL && memchr(s.data, '\\', s.length) == NULL &&
           memchr(s.data, ':', s.length) == NULL && !has_control(s) &&
           !equals_ignoring_case(s, ".") && !equals_ignoring_case(s, "..");
}

static int is_header_name(span s) {
    for (size_t i = 0; i < s.length; i++) {
        const char c = s.data[i];
        const int alphanumeric =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alphanumeric && strchr(HEADER_NAME_SYMBOLS, c) == NULL) {
            return 0;
        }
    }
    return 1;
}

/* Tabs and printable characters, UTF-8 included: what a header value may hold. */
static int is_header_value(span s) {
    for (size_t i = 0; i < s.length; i++) {
        if (is_control(s.data[i]) && s.data[i] != '\t') {
            return 0;
        }
    }
    return 1;
}

typedef struct parser {
    skiff_config *config;
    skiff_config_issue *issue;
    span section;
    int line;
    /* One bit per KNOWN_KEYS entry already set. */
    unsigned seen;
} parser;

static skiff_err fail(parser *p, skiff_err err, span key) {
    if (p->issue != NULL) {
        p->issue->line = p->line;
        copy_cut(p->section, p->issue->section, sizeof p->issue->section);
        copy_cut(key, p->issue->key, sizeof p->issue->key);
    }
    return err;
}

static int parse_version(span value) {
    char digits[SKIFF_CONFIG_NAME_MAX];
    if (value.length == 0 || !copy_whole(value, digits, sizeof digits) ||
        strspn(digits, "0123456789") != value.length) {
        return 0;
    }
    errno = 0;
    const unsigned long version = strtoul(digits, NULL, DECIMAL_BASE);
    return errno == 0 && version == SKIFF_CONFIG_VERSION;
}

/* One of skiff_log_level_name()'s names; empty keeps the default. */
static int parse_log_level(span value, skiff_log_level *out) {
    char name[SKIFF_CONFIG_NAME_MAX];
    if (value.length == 0) {
        *out = SKIFF_CONFIG_DEFAULT_LOG_LEVEL;
        return 1;
    }
    return copy_whole(value, name, sizeof name) && skiff_log_level_from_name(name, out) == SKIFF_OK;
}

/* A Network Settings connection, 1 to SKIFF_CONFIG_PROFILE_MAX; empty leaves it unset (0). */
static int parse_profile(span value, int *out) {
    char digits[SKIFF_CONFIG_NAME_MAX];
    if (value.length == 0) {
        *out = 0;
        return 1;
    }
    if (!copy_whole(value, digits, sizeof digits) || strspn(digits, "0123456789") != value.length) {
        return 0;
    }
    errno = 0;
    const unsigned long profile = strtoul(digits, NULL, DECIMAL_BASE);
    if (errno != 0 || profile < 1 || profile > SKIFF_CONFIG_PROFILE_MAX) {
        return 0;
    }
    *out = (int)profile;
    return 1;
}

/* on or off, in any case; empty leaves the default (on). */
static int parse_switch(span value, int *out) {
    if (value.length == 0 || equals_ignoring_case(value, SKIFF_CONFIG_ON)) {
        *out = 1;
        return 1;
    }
    if (equals_ignoring_case(value, SKIFF_CONFIG_OFF)) {
        *out = 0;
        return 1;
    }
    return 0;
}

static int store_value(const known_key *known, span value, skiff_config *config) {
    if (known->kind == VALUE_SWITCH) {
        int enabled;
        if (!value.length) {
            return 1;
        }
        if (!parse_switch(value, &enabled)) {
            return 0;
        }
        memcpy((char *)config + known->offset, &enabled, sizeof enabled);
        return 1;
    }
    if (known->kind == VALUE_DETAILS) {
        if (equals_ignoring_case(value, "showcase")) {
            config->details_view = SKIFF_DETAILS_SHOWCASE;
        } else if (equals_ignoring_case(value, "compact")) {
            config->details_view = SKIFF_DETAILS_COMPACT;
        } else if (value.length && !equals_ignoring_case(value, "classic")) {
            return 0;
        }
        return 1;
    }
    if (known->kind == VALUE_VIEW) {
        if (equals_ignoring_case(value, "list")) {
            config->library_view = SKIFF_LIST;
        } else if (equals_ignoring_case(value, "detailed")) {
            config->library_view = SKIFF_DETAILED;
        } else if (value.length && !equals_ignoring_case(value, "cards")) {
            return 0;
        }
        return 1;
    }
    if (known->kind == VALUE_VERSION) {
        return parse_version(value);
    }
    if (known->kind == VALUE_PROFILE) {
        return parse_profile(value, &config->network_profile);
    }
    if (known->kind == VALUE_LOG_LEVEL) {
        return parse_log_level(value, &config->log_level);
    }
    char *field = (char *)config + known->offset;
    if (!copy_whole(value, field, known->size)) {
        return 0;
    }
    if (value.length == 0) {
        return 1;
    }
    switch (known->kind) {
    case VALUE_URL:
        return is_visible_ascii(value) && skiff_http_url_scheme_valid(field);
    case VALUE_TOKEN:
        return is_visible_ascii(value);
    case VALUE_FILE_NAME:
        return is_plain_file_name(value);
    case VALUE_VERSION:
    case VALUE_LOG_LEVEL:
    case VALUE_PROFILE:
    case VALUE_DETAILS:
    case VALUE_VIEW:
    case VALUE_SWITCH:
        break;
    }
    return 0;
}

static int is_reserved_header(span name) {
    for (size_t i = 0; i < sizeof RESERVED_HEADERS / sizeof RESERVED_HEADERS[0]; i++) {
        if (equals_ignoring_case(name, RESERVED_HEADERS[i])) {
            return 1;
        }
    }
    return 0;
}

static skiff_err add_header(parser *p, span name, span value) {
    skiff_config *config = p->config;
    for (size_t i = 0; i < config->header_count; i++) {
        if (spans_equal_ignoring_case(span_of(config->headers[i].name), name)) {
            return fail(p, SKIFF_ERR_CONFIG_INVALID_VALUE, name);
        }
    }
    if (config->header_count == SKIFF_CONFIG_HEADERS_MAX || !is_header_name(name) ||
        is_reserved_header(name) || value.length == 0 || !is_header_value(value)) {
        return fail(p, SKIFF_ERR_CONFIG_INVALID_VALUE, name);
    }
    skiff_config_header *header = &config->headers[config->header_count];
    if (!copy_whole(name, header->name, sizeof header->name) ||
        !copy_whole(value, header->value, sizeof header->value)) {
        return fail(p, SKIFF_ERR_CONFIG_INVALID_VALUE, name);
    }
    const skiff_http_header view = {header->name, header->value};
    if (!skiff_http_headers_valid(&view, 1)) {
        return fail(p, SKIFF_ERR_CONFIG_INVALID_VALUE, name);
    }
    config->header_count++;
    return SKIFF_OK;
}

static void note_unknown(parser *p, span key) {
    skiff_config *config = p->config;
    if (config->unknown_count == 0) {
        config->first_unknown.line = p->line;
        copy_cut(p->section, config->first_unknown.section, sizeof config->first_unknown.section);
        copy_cut(key, config->first_unknown.key, sizeof config->first_unknown.key);
    }
    config->unknown_count++;
}

static skiff_err parse_setting(parser *p, span key, span value) {
    if (equals_ignoring_case(p->section, SECTION_HEADERS)) {
        return add_header(p, key, value);
    }
    for (int i = 0; i < KNOWN_KEY_COUNT; i++) {
        const known_key *known = &KNOWN_KEYS[i];
        if (!equals_ignoring_case(p->section, known->section) ||
            !equals_ignoring_case(key, known->key)) {
            continue;
        }
        const unsigned bit = 1U << (unsigned)i;
        if ((p->seen & bit) != 0 || !store_value(known, value, p->config)) {
            return fail(p, SKIFF_ERR_CONFIG_INVALID_VALUE, key);
        }
        p->seen |= bit;
        return SKIFF_OK;
    }
    note_unknown(p, key);
    return SKIFF_OK;
}

static skiff_err parse_line(parser *p, span line) {
    const span none = {"", 0};
    if (line.length == 0 || line.data[0] == '#' || line.data[0] == ';') {
        return SKIFF_OK;
    }
    if (line.data[0] == '[') {
        span name = {line.data + 1, line.length - 1};
        if (line.length < 2 || line.data[line.length - 1] != ']') {
            return fail(p, SKIFF_ERR_CONFIG_PARSE, none);
        }
        name.length--;
        name = trim(name);
        if (name.length == 0 || name.length >= SKIFF_CONFIG_NAME_MAX) {
            return fail(p, SKIFF_ERR_CONFIG_PARSE, none);
        }
        p->section = name;
        return SKIFF_OK;
    }
    const char *equals = memchr(line.data, '=', line.length);
    if (equals == NULL) {
        return fail(p, SKIFF_ERR_CONFIG_PARSE, none);
    }
    const span key = trim((span){line.data, (size_t)(equals - line.data)});
    const span value = trim((span){equals + 1, line.length - (size_t)(equals - line.data) - 1});
    if (key.length == 0) {
        return fail(p, SKIFF_ERR_CONFIG_PARSE, none);
    }
    return parse_setting(p, key, value);
}

/* The client certificate is useless without its key and the other way round. */
static skiff_err check_mtls_pair(parser *p) {
    const skiff_config *config = p->config;
    const int has_cert = config->cert_file[0] != '\0';
    const int has_key = config->key_file[0] != '\0';
    if (has_cert == has_key) {
        return SKIFF_OK;
    }
    p->line = 0;
    p->section = span_of(SECTION_MTLS);
    return fail(p, SKIFF_ERR_CONFIG_MISSING_KEY, span_of(has_cert ? KEY_KEY_FILE : KEY_CERT_FILE));
}

/* An empty config: every setting unset, the log at its default level, switches on. */
static void reset(skiff_config *config) {
    memset(config, 0, sizeof *config);
    config->log_level = SKIFF_CONFIG_DEFAULT_LOG_LEVEL;
    config->from_romm = 1;
    config->dynamic_backgrounds = 1;
    config->artwork_prefetch = 1;
}

skiff_err skiff_config_parse(const char *text, size_t length, skiff_config *out,
                             skiff_config_issue *issue) {
    if (issue != NULL) {
        memset(issue, 0, sizeof *issue);
    }
    if (out == NULL || (text == NULL && length > 0)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    reset(out);
    parser p = {out, issue, {"", 0}, 0, 0};
    if (length > SKIFF_CONFIG_TEXT_MAX || (length > 0 && memchr(text, '\0', length) != NULL)) {
        return fail(&p, SKIFF_ERR_CONFIG_PARSE, (span){"", 0});
    }
    size_t position = has_bom((span){text, length}) ? UTF8_BOM_LENGTH : 0;
    skiff_err err = SKIFF_OK;
    while (err == SKIFF_OK && position < length) {
        const char *start = text + position;
        const char *newline = memchr(start, '\n', length - position);
        const size_t line_length = newline != NULL ? (size_t)(newline - start) : length - position;
        position += line_length + (newline != NULL ? 1 : 0);
        p.line++;
        err = parse_line(&p, trim((span){start, line_length}));
    }
    if (err == SKIFF_OK) {
        err = check_mtls_pair(&p);
    }
    if (err != SKIFF_OK) {
        reset(out);
    }
    return err;
}

size_t skiff_config_headers(const skiff_config *config, skiff_http_header *out, size_t capacity) {
    if (config == NULL || out == NULL) {
        return 0;
    }
    size_t count = 0;
    for (; count < config->header_count && count < capacity; count++) {
        out[count].name = config->headers[count].name;
        out[count].value = config->headers[count].value;
    }
    return count;
}

int skiff_config_has_scope(const skiff_config *config, const char *scope) {
    if (config == NULL || scope == NULL || scope[0] == '\0') {
        return 0;
    }
    const size_t length = strlen(scope);
    for (const char *start = config->scopes; *start != '\0';) {
        const size_t listed = strcspn(start, SCOPES_SEPARATOR);
        if (listed == length && strncmp(start, scope, length) == 0) {
            return 1;
        }
        start += listed;
        start += strspn(start, SCOPES_SEPARATOR);
    }
    return 0;
}

/* ---- Editing ---- */

/* A section or key that parses back as itself. */
static int is_settable_name(const char *name) {
    const span s = span_of(name);
    return s.length > 0 && trim(s).length == s.length && strpbrk(name, "=[]\r\n") == NULL &&
           name[0] != '#' && name[0] != ';';
}

static int is_settable_value(const char *value) {
    const span s = span_of(value);
    return strpbrk(value, "\r\n") == NULL && trim(s).length == s.length;
}

/* Where the edit goes, found in one pass over the lines. */
typedef struct edit_plan {
    const char *eol;
    int section_found;
    /* The key's line: from its start to the end of its value (before any CR). */
    int key_found;
    size_t key_line_start;
    size_t key_value_end;
    /* Where a new key goes: just after the section's last setting (or its header). */
    size_t insert_at;
    int insert_needs_eol;
} edit_plan;

static void plan_edit(span text, const char *section, const char *key, edit_plan *plan) {
    memset(plan, 0, sizeof *plan);
    const char *first_newline = memchr(text.data, '\n', text.length);
    plan->eol = first_newline != NULL && first_newline > text.data && first_newline[-1] == '\r'
                    ? EOL_CRLF
                    : EOL_LF;
    int in_section = 0;
    int left_first_instance = 0;
    size_t position = has_bom(text) ? UTF8_BOM_LENGTH : 0;
    while (position < text.length) {
        const char *start = text.data + position;
        const char *newline = memchr(start, '\n', text.length - position);
        const size_t line_length =
            newline != NULL ? (size_t)(newline - start) : text.length - position;
        const size_t next = position + line_length + (newline != NULL ? 1 : 0);
        const span line = trim((span){start, line_length});
        if (line.length >= 2 && line.data[0] == '[' && line.data[line.length - 1] == ']') {
            const int matches =
                equals_ignoring_case(trim((span){line.data + 1, line.length - 2}), section);
            left_first_instance = left_first_instance || (in_section && !matches);
            in_section = matches;
            if (matches && !plan->section_found) {
                plan->section_found = 1;
                plan->insert_at = next;
                plan->insert_needs_eol = newline == NULL;
            }
        } else if (in_section && line.length > 0 && line.data[0] != '#' && line.data[0] != ';') {
            const char *equals = memchr(line.data, '=', line.length);
            if (equals != NULL && !plan->key_found &&
                equals_ignoring_case(trim((span){line.data, (size_t)(equals - line.data)}), key)) {
                plan->key_found = 1;
                plan->key_line_start = position;
                plan->key_value_end = (size_t)(line.data - text.data) + line.length;
            }
            if (equals != NULL && !left_first_instance) {
                plan->insert_at = next;
                plan->insert_needs_eol = newline == NULL;
            }
        }
        position = next;
    }
}

typedef struct builder {
    char *out;
    size_t size;
    size_t used;
    int fits;
} builder;

static void put(builder *b, const char *data, size_t length) {
    if (!b->fits || length >= b->size - b->used) {
        b->fits = 0;
        return;
    }
    memcpy(b->out + b->used, data, length);
    b->used += length;
    b->out[b->used] = '\0';
}

static void put_text(builder *b, const char *text) { put(b, text, strlen(text)); }

static void put_setting(builder *b, const char *key, const char *value, const char *eol) {
    put_text(b, key);
    put_text(b, value[0] != '\0' ? " = " : " =");
    put_text(b, value);
    put_text(b, eol);
}

static int overlaps(const char *input, size_t input_size, const char *out, size_t out_size) {
    const uintptr_t input_start = (uintptr_t)input;
    const uintptr_t out_start = (uintptr_t)out;
    return input_size > 0 && input_start < out_start + out_size &&
           out_start < input_start + input_size;
}

skiff_err skiff_config_set(const char *text, size_t length, const char *section, const char *key,
                           const char *value, char *out, size_t out_size, size_t *out_length,
                           skiff_config_issue *issue) {
    if (issue != NULL) {
        memset(issue, 0, sizeof *issue);
    }
    if ((text == NULL && length > 0) || section == NULL || key == NULL || value == NULL ||
        out == NULL || out_size == 0 || out_length == NULL || !is_settable_name(section) ||
        !is_settable_name(key) || !is_settable_value(value)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    /* out is written while the inputs are still being read. */
    if ((text != NULL && overlaps(text, length, out, out_size)) ||
        overlaps(section, strlen(section) + 1, out, out_size) ||
        overlaps(key, strlen(key) + 1, out, out_size) ||
        overlaps(value, strlen(value) + 1, out, out_size)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    const span source = {text != NULL ? text : "", length};
    edit_plan plan;
    plan_edit(source, section, key, &plan);
    builder b = {out, out_size, 0, 1};
    out[0] = '\0';
    if (plan.key_found) {
        const char *line = source.data + plan.key_line_start;
        const char *equals = memchr(line, '=', plan.key_value_end - plan.key_line_start);
        const size_t through_equals = (size_t)(equals - source.data) + 1;
        put(&b, source.data, through_equals);
        if (value[0] != '\0') {
            put_text(&b, through_equals < plan.key_value_end && source.data[through_equals] != ' '
                             ? ""
                             : " ");
        }
        put_text(&b, value);
        put(&b, source.data + plan.key_value_end, source.length - plan.key_value_end);
    } else if (plan.section_found) {
        put(&b, source.data, plan.insert_at);
        if (plan.insert_needs_eol) {
            put_text(&b, plan.eol);
        }
        put_setting(&b, key, value, plan.eol);
        put(&b, source.data + plan.insert_at, source.length - plan.insert_at);
    } else {
        put(&b, source.data, source.length);
        if (source.length > 0 && source.data[source.length - 1] != '\n') {
            put_text(&b, plan.eol);
        }
        if (source.length > 0) {
            put_text(&b, plan.eol);
        }
        put_text(&b, "[");
        put_text(&b, section);
        put_text(&b, "]");
        put_text(&b, plan.eol);
        put_setting(&b, key, value, plan.eol);
    }
    if (!b.fits) {
        out[0] = '\0';
        return SKIFF_ERR_BUFFER_TOO_SMALL;
    }
    /* What is saved must load: an address without a scheme, a token with a blank or a header Skiff
     * sets itself is refused here, before it reaches the Memory Stick. */
    skiff_config parsed;
    const skiff_err err = skiff_config_parse(out, b.used, &parsed, issue);
    if (err != SKIFF_OK) {
        out[0] = '\0';
        return err;
    }
    *out_length = b.used;
    return SKIFF_OK;
}

/* ---- Loading and saving ---- */

skiff_err skiff_config_load(skiff_storage *storage, const char *path, char *text, size_t text_size,
                            size_t *length) {
    if (text == NULL || text_size == 0) {
        return SKIFF_ERR_INVALID_ARG;
    }
    text[0] = '\0';
    /* One byte is kept for the terminator. */
    const skiff_err err = skiff_storage_read_whole(storage, path, text, text_size - 1, length);
    if (err != SKIFF_OK) {
        text[0] = '\0';
        /* A file that does not fit is not one Skiff or a player wrote. */
        return err == SKIFF_ERR_BUFFER_TOO_SMALL ? SKIFF_ERR_CONFIG_PARSE : err;
    }
    text[*length] = '\0';
    return SKIFF_OK;
}

skiff_err skiff_config_save(skiff_storage *storage, const char *path, const char *text,
                            size_t length) {
    if (length > SKIFF_CONFIG_TEXT_MAX) {
        return SKIFF_ERR_INVALID_ARG;
    }
    return skiff_storage_replace_whole(storage, path, text, length);
}
