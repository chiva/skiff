#ifndef SKIFF_CONFIG_H
#define SKIFF_CONFIG_H

/*
 * PSP/GAME/Skiff/config.ini: the server, its certificates, the token and custom headers. The player
 * may edit it on a computer (docs/guide/04-connect-to-romm.md, 05-secure-connections.md) and Skiff
 * edits it too (pairing saves the token, Settings the address), so Skiff changes only the line of
 * the key it sets: comments, unknown keys and the player's order survive.
 *
 *   [skiff]    version     schema version; absent means 1
 *   [server]   url         http:// or https:// address of RomM
 *              ca_file     file name in the Skiff folder; empty for the bundled public CAs
 *                          (cacert.pem, SKIFF_APP_DEFAULT_CA_FILE), which a set one replaces
 *   [auth]     token       RomM client API token (pairing writes it, or the player pastes one)
 *              device_identifier   this PSP's name for itself in pairing: random hex, made once
 *              device_id   the id RomM gave this PSP when pairing was approved
 *              scopes      what RomM granted the token, comma-separated (pairing writes it); a
 *                          token without it (pasted by hand, or paired by an older Skiff) counts
 *                          as one that can only browse and download
 *   [mtls]     cert_file   client certificate and key, file names in the Skiff folder
 *              key_file
 *   [headers]  <name>      sent on every request (e.g. CF-Access-Client-Id)
 *   [ui]       library_view       cards (default), list or detailed
 *              start_offline      off by default
 *              reduced_motion     off by default
 *              details_view       classic (default), showcase or compact
 *              dynamic_backgrounds, artwork_prefetch    on by default
 *   [log]      level       error, warn, info or debug; info when unset
 *   [network]  profile     the Network Settings connection Skiff joins (1-10); Skiff saves the one
 *                          the player picked, so later launches join without asking
 *   [skiff]    romm_notice the newer RomM release line the player was already told about
 *   [downloads] from_romm  on or off: games sent to this PSP from RomM's web UI (Install on
 *                          device, RomM 5.4) are added to Downloads; on when unset
 *
 * Lines are "key = value"; '#' or ';' at the start of a line begins a comment. There are no inline
 * comments, because a token or header value may contain '#'. Section and key names ignore case.
 * An empty value means the setting is not set.
 */

#include <stddef.h>

#include "skiff/error.h"
#include "skiff/log.h"
#include "skiff/storage.h"
#include "skiff/transport.h"

#define SKIFF_CONFIG_FILE_NAME "config.ini"
#define SKIFF_CONFIG_VERSION 1
/* How much skiff.log records when [log] level is not set. */
#define SKIFF_CONFIG_DEFAULT_LOG_LEVEL SKIFF_LOG_INFO
/* A config.ini larger than this is not one Skiff or a player wrote: SKIFF_ERR_CONFIG_PARSE. */
#define SKIFF_CONFIG_TEXT_MAX 8192

/* The [auth] keys pairing writes (skiff/romm_pairing.h). */
#define SKIFF_CONFIG_SECTION_AUTH "auth"
#define SKIFF_CONFIG_KEY_TOKEN "token"
#define SKIFF_CONFIG_KEY_DEVICE_IDENTIFIER "device_identifier"
#define SKIFF_CONFIG_KEY_DEVICE_ID "device_id"
#define SKIFF_CONFIG_KEY_SCOPES "scopes"
/* The keys the app writes besides pairing's. */
#define SKIFF_CONFIG_SECTION_SKIFF "skiff"
#define SKIFF_CONFIG_SECTION_SERVER "server"
#define SKIFF_CONFIG_SECTION_NETWORK "network"
#define SKIFF_CONFIG_KEY_URL "url"
#define SKIFF_CONFIG_KEY_PROFILE "profile"
#define SKIFF_CONFIG_KEY_ROMM_NOTICE "romm_notice"
#define SKIFF_CONFIG_SECTION_DOWNLOADS "downloads"
#define SKIFF_CONFIG_KEY_FROM_ROMM "from_romm"
/* A switch's values (any case when read). */
#define SKIFF_CONFIG_ON "on"
#define SKIFF_CONFIG_OFF "off"
/* The PSP keeps up to 10 connections in Network Settings, numbered from 1. */
#define SKIFF_CONFIG_PROFILE_MAX 10

/* Buffer sizes, terminator included. A longer value is refused, never cut. */
#define SKIFF_CONFIG_URL_MAX 256
#define SKIFF_CONFIG_TOKEN_MAX 128
/* 32 hex digits from 16 random bytes, with room to spare. */
#define SKIFF_CONFIG_DEVICE_IDENTIFIER_MAX 64
/* RomM's device ids are UUIDs (36 characters). */
#define SKIFF_CONFIG_DEVICE_ID_MAX 64
/* Every scope Skiff asks for, comma-separated (93 characters), with room to spare. */
#define SKIFF_CONFIG_SCOPES_MAX 160
#define SKIFF_CONFIG_FILE_NAME_MAX 64
#define SKIFF_CONFIG_NAME_MAX 64
#define SKIFF_CONFIG_HEADER_VALUE_MAX 256
#define SKIFF_CONFIG_HEADERS_MAX 8
/* A RomM release line ("5.4"), or a version that is not one ("dev-1234"). */
#define SKIFF_CONFIG_NOTICE_MAX 32

typedef struct skiff_config_header {
    char name[SKIFF_CONFIG_NAME_MAX];
    char value[SKIFF_CONFIG_HEADER_VALUE_MAX];
} skiff_config_header;

/* Where a setting is, so the player can be told which one to fix. line is 1-based, 0 when the
 * problem is a setting that is missing. */
typedef struct skiff_config_issue {
    int line;
    char section[SKIFF_CONFIG_NAME_MAX];
    char key[SKIFF_CONFIG_NAME_MAX];
} skiff_config_issue;

typedef enum skiff_details_view {
    SKIFF_DETAILS_CLASSIC,
    SKIFF_DETAILS_SHOWCASE,
    SKIFF_DETAILS_COMPACT
} skiff_details_view;
typedef enum skiff_library_view { SKIFF_CARDS, SKIFF_LIST, SKIFF_DETAILED } skiff_library_view;
typedef struct skiff_config {
    skiff_library_view library_view;
    skiff_details_view details_view;
    int start_offline, reduced_motion, dynamic_backgrounds, artwork_prefetch;
    char server_url[SKIFF_CONFIG_URL_MAX];
    char ca_file[SKIFF_CONFIG_FILE_NAME_MAX];
    char token[SKIFF_CONFIG_TOKEN_MAX];
    char device_identifier[SKIFF_CONFIG_DEVICE_IDENTIFIER_MAX];
    char device_id[SKIFF_CONFIG_DEVICE_ID_MAX];
    char scopes[SKIFF_CONFIG_SCOPES_MAX];
    char cert_file[SKIFF_CONFIG_FILE_NAME_MAX];
    char key_file[SKIFF_CONFIG_FILE_NAME_MAX];
    skiff_config_header headers[SKIFF_CONFIG_HEADERS_MAX];
    size_t header_count;
    skiff_log_level log_level;
    /* 0 when Skiff has not saved one yet. */
    int network_profile;
    char romm_notice[SKIFF_CONFIG_NOTICE_MAX];
    /* 1 unless [downloads] from_romm is off: games sent from RomM's web UI are added. */
    int from_romm;
    /* Keys Skiff does not know are ignored (a newer Skiff may have written them), but a typo such
     * as "ca-file" would silently do nothing, so the first is kept for a log warning. */
    int unknown_count;
    skiff_config_issue first_unknown;
} skiff_config;

/*
 * Parses config.ini's text into out (an empty text gives an empty config, logging at
 * SKIFF_CONFIG_DEFAULT_LOG_LEVEL). On error out is empty and issue, when not NULL, names the line
 * and setting:
 *   - SKIFF_ERR_CONFIG_PARSE: text over SKIFF_CONFIG_TEXT_MAX or with a NUL byte, a line without
 *     '=', a section header without its ']' or name;
 *   - SKIFF_ERR_CONFIG_MISSING_KEY: cert_file without key_file or the reverse (the issue names the
 *     missing one);
 *   - SKIFF_ERR_CONFIG_INVALID_VALUE: a setting given twice, a value too long, a version other than
 *     SKIFF_CONFIG_VERSION, a log level other than skiff_log_level_name()'s, a URL without http://
 *     or https:// or with blanks, a token, device_identifier, device_id or scopes with blanks or
 *     control characters, a file name with a path in it, a header Skiff sets itself (Authorization,
 * Host, Range, If-Range), a header name that is not an HTTP token, an empty header value, or more
 *     than SKIFF_CONFIG_HEADERS_MAX headers, a network profile that is not a number from 1 to
 *     SKIFF_CONFIG_PROFILE_MAX, a romm_notice with blanks or control characters, or a from_romm
 *     other than on or off;
 *   - SKIFF_ERR_INVALID_ARG: NULL text with a non-zero length, or a NULL out.
 */
skiff_err skiff_config_parse(const char *text, size_t length, skiff_config *out,
                             skiff_config_issue *issue);

/* Points out[i] at config's headers, for skiff_curl_config.default_headers; returns how many, at
 * most capacity. The views live as long as config. */
size_t skiff_config_headers(const skiff_config *config, skiff_http_header *out, size_t capacity);

/* 1 when config's [auth] scopes names scope, whole, among its comma-separated scopes; 0 otherwise,
 * also without scopes (a token pasted by hand or paired by an older Skiff, which counts as one that
 * can only browse and download) and for a NULL or empty argument. */
int skiff_config_has_scope(const skiff_config *config, const char *scope);

/*
 * Writes text with key in section set to value into out (with its length in *out_length): the
 * key's line is rewritten in place (its first occurrence, keeping the key as written); a missing
 * key is added after the last setting of its section, a missing section at the end. Line endings
 * follow the text's first line (CRLF for a file saved on Windows). Returns SKIFF_ERR_INVALID_ARG
 * for a NULL argument, out overlapping text, section, key or value (out must be its own buffer), a
 * section or key that would not parse back (empty, blanks at either end, '=', '[', ']', a line
 * break, or a leading
 * '#' or ';'), a value with a line break or blanks at either end; SKIFF_ERR_BUFFER_TOO_SMALL if the
 * result does not fit. The result is parsed before it is returned, so it always loads back: when
 * skiff_config_parse() refuses it (a bad value for this key, or a damaged line elsewhere in text),
 * that error is returned with its issue and out is left empty. A client certificate and its key
 * cannot be set one at a time; players set them by hand.
 */
skiff_err skiff_config_set(const char *text, size_t length, const char *section, const char *key,
                           const char *value, char *out, size_t out_size, size_t *out_length,
                           skiff_config_issue *issue);

/*
 * Reads config.ini into text (text_size should be SKIFF_CONFIG_TEXT_MAX + 1) and terminates it.
 * First finishes or undoes a save cut short by a power loss (see skiff_config_save()): a .tmp file
 * is deleted; a .new file without config.ini becomes config.ini; a .new file beside config.ini is
 * deleted when it can be, and config.ini is read either way. No file at all is an empty config
 * (length 0). SKIFF_ERR_CONFIG_PARSE when the file does not fit, SKIFF_ERR_INVALID_ARG for a NULL
 * argument or a path too long for SKIFF_STORAGE_PATH_MAX, otherwise the storage's error
 * (skiff_storage_read_whole()).
 */
skiff_err skiff_config_load(skiff_storage *storage, const char *path, char *text, size_t text_size,
                            size_t *length);

/*
 * Replaces config.ini with text. FAT cannot replace a file in one step, so: write and sync
 * "<path>.tmp", rename it "<path>.new" (so a .new file is always complete) and sync the device,
 * remove config.ini, rename .new to config.ini and sync again. A power cut leaves the old file, or
 * a complete .new file the next load puts in place; a cut .tmp file is never used. A save first
 * finishes an earlier cut save the same way. Returns SKIFF_ERR_INVALID_ARG for a NULL argument, a
 * path too long or a text over SKIFF_CONFIG_TEXT_MAX (it could not be loaded back), otherwise the
 * storage's error; after a failure the next load still finds either the old settings or the new
 * ones, whole (skiff_storage_replace_whole()).
 */
skiff_err skiff_config_save(skiff_storage *storage, const char *path, const char *text,
                            size_t length);

#endif
