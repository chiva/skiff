/*
 * The RomM client (skiff/romm.h) against the fake transport replaying responses recorded from RomM
 * 5.4.0 (tests/fixtures/romm/): the version policy, the PSP platform, two pages of one ROM and the
 * empty page after them, the player's collections and a collection's games, a ROM's files, cover,
 * description and facts (which never refuse it), download URLs that survive any file name, and
 * cover URLs that only ever lead to RomM's own pictures. Every way a response can be wrong (a
 * proxy's login page, a cut or oversized body, a field that does not fit) is
 * SKIFF_ERR_ROMM_BAD_RESPONSE, never a half-filled result; collections too large for the caps have
 * their own error.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "skiff/romm.h"

#include "fake_transport.h"
#include "unity.h"

#define BASE_URL "https://romm.test"
#define TOKEN "rmm_0123456789abcdef"
#define PSP_PLATFORM_ID 1
#define PAYLOAD_ROM_ID 1
#define EXTRA_ROM_ID 2
#define PAYLOAD_NAME "Skiff Test Payload.iso"
#define EXTRA_NAME "Skiff Extra #2 (Caf\xC3\xA9 & Co+).iso"
#define PAYLOAD_CRC32 0xce22e2c3U
#define EXTRA_CRC32 0x18119276U
/* What skiff_romm_list_roms() sends after platform_ids, limit and offset; the recorder asks the
 * same (tests/integration/record-fixtures.sh), so a change on either side fails here. */
#define LIST_QUERY                                                                                 \
    "&order_by=name&order_dir=asc&with_char_index=false&with_filter_values=false"                  \
    "&with_rom_id_index=false&with_provider_metadata=false"
#define PAGE_PATH(offset) "/api/roms?platform_ids=1&limit=1&offset=" #offset LIST_QUERY
/* What it adds for the player's favourites with each ROM's files (the recorder asks the same). */
#define FAVOURITES_PAGE_PATH(offset) PAGE_PATH(offset) "&favorite=true&with_files=true"
#define JSON_OK "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n"
#define RAW_MAX 4096
/* A ROM's details listing more files than skiff_romm_rom keeps. */
#define MANY_FILES_MAX ((size_t)96 * (SKIFF_ROMM_FILES_MAX + 8))

static const skiff_romm_list_query ALL_ROMS = {.platform_id = PSP_PLATFORM_ID,
                                               .filter = SKIFF_ROMM_LIST_ALL};
static const skiff_romm_list_query FAVOURITES_WITH_FILES = {
    .platform_id = PSP_PLATFORM_ID, .filter = SKIFF_ROMM_LIST_FAVOURITES, .with_files = 1};

static fake_transport fake;
static skiff_romm_client client;

void setUp(void) {
    fake_transport_init(&fake);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_client_init(&client, &fake.base, BASE_URL, TOKEN));
}

void tearDown(void) { skiff_transport_destroy(&fake.base); }

static void serve_fixture(const char *path, const char *fixture) {
    TEST_ASSERT_NOT_NULL(fake_transport_add_fixture(&fake, path, fixture));
}

static fake_route *serve_raw(const char *path, const char *raw) {
    fake_route *route = fake_transport_add_raw(&fake, path, raw, strlen(raw));
    TEST_ASSERT_NOT_NULL(route);
    return route;
}

/* A 200 JSON response whose body is a ROM page holding item. */
static void serve_page_item(const char *item) {
    char raw[RAW_MAX];
    snprintf(raw, sizeof raw, JSON_OK "{\"items\":[%s],\"total\":1,\"limit\":1,\"offset\":0}",
             item);
    serve_raw(PAGE_PATH(0), raw);
}

static skiff_err list_first_page(skiff_romm_rom_page *page) {
    const skiff_err err = skiff_romm_list_roms(&client, &ALL_ROMS, 0, 1, page);
    TEST_PRINTF("list -> %s, %zu item(s) of %llu", skiff_err_name(err), page->count,
                (unsigned long long)page->total);
    return err;
}

/* ---- The version policy ---- */

typedef struct version_case {
    const char *version;
    skiff_err expected;
    int known;
    int newer;
} version_case;

static void test_the_version_policy(void) {
    static const version_case CASES[] = {
        {"5.3.1", SKIFF_OK, 1, 0},
        {"5.3.0", SKIFF_OK, 1, 0},
        {"5.3", SKIFF_OK, 1, 0},
        {"5.3.2-beta.1", SKIFF_OK, 1, 0},
        {"5.4.0", SKIFF_OK, 1, 0},
        {"5.4.1-beta.1", SKIFF_OK, 1, 0},
        {"5.5.0", SKIFF_OK, 1, 0},
        {"5.6.0-alpha.1", SKIFF_OK, 1, 0},
        {"5.6.0", SKIFF_OK, 1, 0},
        {"5.6.1", SKIFF_OK, 1, 0},
        {"5.7.0", SKIFF_OK, 1, 1},
        {"5.10.0", SKIFF_OK, 1, 1},
        {"6.0.0", SKIFF_OK, 1, 1},
        {"5.2.9", SKIFF_ERR_ROMM_UNSUPPORTED_VERSION, 1, 0},
        {"4.8.1", SKIFF_ERR_ROMM_UNSUPPORTED_VERSION, 1, 0},
        {"development", SKIFF_OK, 0, 1},
        {"5", SKIFF_OK, 0, 1},
        {"99999999999.0", SKIFF_OK, 0, 1},
        {"", SKIFF_ERR_ROMM_BAD_RESPONSE, 0, 0},
        {"5.3\x1b[2J", SKIFF_ERR_ROMM_BAD_RESPONSE, 0, 0},
        {"5.3.1\x7f", SKIFF_ERR_ROMM_BAD_RESPONSE, 0, 0},
        {"5.3.1-a-version-string-longer-than-the-field", SKIFF_ERR_ROMM_BAD_RESPONSE, 0, 0},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        skiff_romm_server server;
        const skiff_err err = skiff_romm_check_version(CASES[i].version, &server);
        TEST_PRINTF("'%s' -> %s, known %d (%d.%d.%d), newer than tested %d", CASES[i].version,
                    skiff_err_name(err), server.version_known, server.major, server.minor,
                    server.patch, server.newer_than_tested);
        TEST_ASSERT_EQUAL_STRING(skiff_err_name(CASES[i].expected), skiff_err_name(err));
        TEST_ASSERT_EQUAL_INT(CASES[i].known, server.version_known);
        TEST_ASSERT_EQUAL_INT(CASES[i].newer, server.newer_than_tested);
    }
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, skiff_romm_check_version(NULL, &server));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_check_version("5.3.1", NULL));
}

static void test_save_sync_needs_romm_5_4(void) {
    static const struct {
        const char *version;
        int syncs;
    } CASES[] = {
        {"5.3.1", 0},  {"5.3.9", 0}, {"5.4.0", 1},       {"5.4.0-beta.1", 1},
        {"5.10.0", 1}, {"6.0.0", 1}, {"development", 1},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        skiff_romm_server server;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_check_version(CASES[i].version, &server));
        TEST_PRINTF("RomM '%s' syncs saves: %d", CASES[i].version,
                    skiff_romm_server_syncs_saves(&server));
        TEST_ASSERT_EQUAL_INT(CASES[i].syncs, skiff_romm_server_syncs_saves(&server));
    }
    TEST_ASSERT_EQUAL_INT(0, skiff_romm_server_syncs_saves(NULL));
}

static void test_heartbeat_reads_the_recorded_version_without_the_token(void) {
    serve_fixture("/api/heartbeat", "romm/heartbeat.http");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_heartbeat(&client, &server));
    TEST_ASSERT_EQUAL_STRING("5.4.0", server.version);
    TEST_ASSERT_EQUAL_INT(0, server.newer_than_tested);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, server.installs_enabled, "DEVICE_INSTALL.ENABLED is true");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, server.conversion_enabled, "CONVERTO.ENABLED is false");
    TEST_PRINTF("request headers: '%s'", fake.log[0].headers);
    TEST_ASSERT_NULL(strstr(fake.log[0].headers, TOKEN));
}

static void test_a_recorded_heartbeat_with_conversion_on(void) {
    serve_fixture("/api/heartbeat", "romm/heartbeat-conversion.http");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_heartbeat(&client, &server));
    TEST_PRINTF("RomM %s, conversion enabled %d", server.version, server.conversion_enabled);
    TEST_ASSERT_EQUAL_STRING("5.4.0", server.version);
    TEST_ASSERT_EQUAL_INT(1, server.conversion_enabled);
}

/* RomM 5.3 has no CONVERTO; only a true says RomM may convert, and nothing there ever refuses the
 * heartbeat. */
static void test_a_heartbeat_says_whether_romm_converts(void) {
    static const struct {
        const char *extra;
        int enabled;
    } CASES[] = {
        {"", 0},
        {",\"CONVERTO\":{\"ENABLED\":true}", 1},
        {",\"CONVERTO\":{\"ENABLED\":false}", 0},
        {",\"CONVERTO\":{\"ENABLED\":\"true\"}", 0},
        {",\"CONVERTO\":{}", 0},
        {",\"CONVERTO\":null", 0},
        {",\"CONVERTO\":true", 0},
        {",\"DEVICE_INSTALL\":{\"ENABLED\":true}", 0},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char raw[RAW_MAX];
        snprintf(raw, sizeof raw, JSON_OK "{\"SYSTEM\":{\"VERSION\":\"5.4.0\"}%s}", CASES[i].extra);
        skiff_transport_destroy(&fake.base);
        fake_transport_init(&fake);
        serve_raw("/api/heartbeat", raw);
        skiff_romm_server server;
        const skiff_err err = skiff_romm_heartbeat(&client, &server);
        TEST_PRINTF("heartbeat '%s' -> %s, conversion enabled %d", CASES[i].extra,
                    skiff_err_name(err), server.conversion_enabled);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, err);
        TEST_ASSERT_EQUAL_INT(CASES[i].enabled, server.conversion_enabled);
    }
}

/* RomM 5.3 has no DEVICE_INSTALL; 5.4 can turn it off. Only a true turns sends on, and nothing
 * there ever refuses the heartbeat. */
static void test_a_heartbeat_says_whether_romm_takes_sends(void) {
    static const struct {
        const char *extra;
        int enabled;
    } CASES[] = {
        {"", 0},
        {",\"DEVICE_INSTALL\":{\"ENABLED\":true,\"EXCLUDED_PLATFORM_SLUGS\":[\"win\"]}", 1},
        {",\"DEVICE_INSTALL\":{\"ENABLED\":false}", 0},
        {",\"DEVICE_INSTALL\":{\"ENABLED\":\"true\"}", 0},
        {",\"DEVICE_INSTALL\":{\"ENABLED\":1}", 0},
        {",\"DEVICE_INSTALL\":{}", 0},
        {",\"DEVICE_INSTALL\":null", 0},
        {",\"DEVICE_INSTALL\":[true]", 0},
        {",\"DEVICE_INSTALL\":true", 0},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char raw[RAW_MAX];
        snprintf(raw, sizeof raw, JSON_OK "{\"SYSTEM\":{\"VERSION\":\"5.4.0\"}%s}", CASES[i].extra);
        skiff_transport_destroy(&fake.base);
        fake_transport_init(&fake);
        serve_raw("/api/heartbeat", raw);
        skiff_romm_server server;
        const skiff_err err = skiff_romm_heartbeat(&client, &server);
        TEST_PRINTF("heartbeat '%s' -> %s, installs enabled %d", CASES[i].extra,
                    skiff_err_name(err), server.installs_enabled);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, err);
        TEST_ASSERT_EQUAL_STRING("5.4.0", server.version);
        TEST_ASSERT_EQUAL_INT(CASES[i].enabled, server.installs_enabled);
    }
    TEST_PRINTF("a version Skiff refuses says nothing about sends");
    skiff_transport_destroy(&fake.base);
    fake_transport_init(&fake);
    serve_raw("/api/heartbeat", JSON_OK "{\"SYSTEM\":{\"VERSION\":\"5.0.2\"},\"DEVICE_INSTALL\":"
                                        "{\"ENABLED\":true}}");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_UNSUPPORTED_VERSION,
                          skiff_romm_heartbeat(&client, &server));
    TEST_ASSERT_EQUAL_INT(0, server.installs_enabled);
}

static void test_an_old_server_is_refused_and_still_named(void) {
    serve_raw("/api/heartbeat", JSON_OK "{\"SYSTEM\":{\"VERSION\":\"5.0.2\"}}");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_UNSUPPORTED_VERSION,
                          skiff_romm_heartbeat(&client, &server));
    TEST_ASSERT_EQUAL_STRING("5.0.2", server.version);
}

static void test_a_heartbeat_with_an_escaped_control_is_a_bad_response(void) {
    serve_raw("/api/heartbeat", JSON_OK "{\"SYSTEM\":{\"VERSION\":\"5.3\\u001b[2J\"}}");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, skiff_romm_heartbeat(&client, &server));
    TEST_ASSERT_EQUAL_STRING("", server.version);
}

static void test_a_heartbeat_without_a_version_is_a_bad_response(void) {
    serve_raw("/api/heartbeat", JSON_OK "{\"SYSTEM\":{\"VERSION\":5.3}}");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, skiff_romm_heartbeat(&client, &server));
    TEST_ASSERT_EQUAL_STRING("", server.version);
}

/* ---- Platforms ---- */

static void test_the_psp_platform_is_found_with_the_token(void) {
    serve_fixture("/api/platforms", "romm/platforms.http");
    skiff_romm_platform platform;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_find_platform(&client, "psp", &platform));
    TEST_PRINTF("platform %llu '%s' with %llu ROMs", (unsigned long long)platform.id, platform.name,
                (unsigned long long)platform.rom_count);
    TEST_ASSERT_EQUAL_UINT64(PSP_PLATFORM_ID, platform.id);
    TEST_ASSERT_EQUAL_STRING("psp", platform.slug);
    TEST_ASSERT_EQUAL_STRING("PlayStation Portable", platform.name);
    TEST_ASSERT_EQUAL_UINT64(2, platform.rom_count);
    TEST_ASSERT_NOT_NULL(strstr(fake.log[0].headers, "Authorization: Bearer " TOKEN "\n"));
}

static void test_a_missing_platform_is_not_found(void) {
    serve_fixture("/api/platforms", "romm/platforms.http");
    skiff_romm_platform platform;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_NOT_FOUND,
                          skiff_romm_find_platform(&client, "n64", &platform));
    TEST_ASSERT_EQUAL_UINT64(0, platform.id);
}

static void test_several_platforms_are_found_with_one_request(void) {
    serve_raw("/api/platforms",
              JSON_OK "[{\"id\":3,\"slug\":\"psx\",\"display_name\":\"PlayStation\","
                      "\"rom_count\":4},{\"id\":1,\"slug\":\"psp\",\"rom_count\":2}]");
    static const char *const SLUGS[] = {"psp", "ps2", "psx"};
    skiff_romm_platform platforms[3];
    memset(platforms, 0xAB, sizeof platforms);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_find_platforms(&client, SLUGS, 3, platforms));
    TEST_ASSERT_EQUAL_size_t(1, fake.log_count);
    TEST_ASSERT_EQUAL_UINT64(1, platforms[0].id);
    TEST_PRINTF("one RomM does not have: zeroed, and no error");
    TEST_ASSERT_EQUAL_UINT64(0, platforms[1].id);
    TEST_ASSERT_EQUAL_STRING("", platforms[1].slug);
    TEST_ASSERT_EQUAL_UINT64(3, platforms[2].id);
    TEST_ASSERT_EQUAL_STRING("PlayStation", platforms[2].name);
    TEST_ASSERT_EQUAL_UINT64(4, platforms[2].rom_count);

    TEST_PRINTF("bad arguments");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_find_platforms(&client, NULL, 3, platforms));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_find_platforms(&client, SLUGS, 0, platforms));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_find_platforms(&client, SLUGS, 3, NULL));
    static const char *const WITH_EMPTY[] = {"psp", ""};
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_find_platforms(&client, WITH_EMPTY, 2, platforms));
    TEST_ASSERT_EQUAL_UINT64(0, platforms[0].id);
}

static void test_a_platform_with_the_id_of_none_is_a_bad_response(void) {
    serve_raw("/api/platforms", JSON_OK "[{\"id\":0,\"slug\":\"psp\",\"rom_count\":2}]");
    static const char *const SLUGS[] = {"psp", "psx"};
    skiff_romm_platform platforms[2];
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_find_platforms(&client, SLUGS, 2, platforms));
}

static void test_a_rejected_token_is_a_romm_refusal(void) {
    serve_fixture("/api/platforms", "romm/roms-unauthorized.http");
    skiff_romm_platform platform;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_UNAUTHORIZED,
                          skiff_romm_find_platform(&client, "psp", &platform));
}

static void test_a_platform_list_that_is_not_an_array_is_a_bad_response(void) {
    serve_raw("/api/platforms", JSON_OK "{\"detail\":\"oops\"}");
    skiff_romm_platform platform;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_find_platform(&client, "psp", &platform));
}

static void test_a_psp_platform_with_a_bad_field_is_a_bad_response(void) {
    serve_raw("/api/platforms", JSON_OK "[{\"slug\":\"psp\",\"id\":-1,\"rom_count\":1}]");
    skiff_romm_platform platform;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_find_platform(&client, "psp", &platform));
    TEST_ASSERT_EQUAL_STRING("", platform.slug);
}

/* ---- ROM pages ---- */

static void test_two_pages_of_one_rom_then_an_empty_page(void) {
    serve_fixture(PAGE_PATH(0), "romm/roms-page-0.http");
    serve_fixture(PAGE_PATH(1), "romm/roms-page-1.http");
    serve_fixture(PAGE_PATH(2), "romm/roms-page-2.http");
    skiff_romm_rom_page page;

    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &ALL_ROMS, 0, 1, &page));
    TEST_PRINTF("page 0: '%s' (%s), %llu bytes, CRC-32 %lx", page.items[0].name,
                page.items[0].fs_name, (unsigned long long)page.items[0].size,
                (unsigned long)page.items[0].crc32);
    TEST_ASSERT_EQUAL_UINT64(2, page.total);
    TEST_ASSERT_EQUAL_size_t(1, page.count);
    TEST_ASSERT_EQUAL_UINT64(EXTRA_ROM_ID, page.items[0].id);
    TEST_ASSERT_EQUAL_STRING(EXTRA_NAME, page.items[0].fs_name);
    TEST_ASSERT_EQUAL_STRING("Skiff Extra #2", page.items[0].name);
    TEST_ASSERT_TRUE(page.items[0].has_crc32);
    TEST_ASSERT_EQUAL_HEX32(EXTRA_CRC32, page.items[0].crc32);
    TEST_ASSERT_FALSE(page.items[0].multiple_files);

    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &ALL_ROMS, 1, 1, &page));
    TEST_ASSERT_EQUAL_UINT64(1, page.offset);
    TEST_ASSERT_EQUAL_STRING(PAYLOAD_NAME, page.items[0].fs_name);
    TEST_ASSERT_EQUAL_UINT64(4096, page.items[0].size);
    TEST_ASSERT_EQUAL_HEX32(PAYLOAD_CRC32, page.items[0].crc32);

    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &ALL_ROMS, 2, 1, &page));
    TEST_ASSERT_EQUAL_size_t(0, page.count);
    TEST_ASSERT_EQUAL_UINT64(2, page.total);
}

static void test_another_page_than_the_one_asked_for_is_refused(void) {
    serve_fixture(PAGE_PATH(0), "romm/roms-page-1.http");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
    TEST_ASSERT_EQUAL_size_t(0, page.count);
}

static void test_a_page_longer_than_asked_is_refused(void) {
    char raw[RAW_MAX];
    snprintf(raw, sizeof raw, JSON_OK "{\"items\":[%s,%s],\"total\":2,\"limit\":1,\"offset\":0}",
             "{\"id\":1,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}",
             "{\"id\":2,\"platform_id\":1,\"fs_name\":\"b.iso\",\"fs_size_bytes\":1}");
    serve_raw(PAGE_PATH(0), raw);
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
}

static void test_page_limits_are_checked(void) {
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_list_roms(&client, &ALL_ROMS, 0, 0, &page));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_list_roms(&client, &ALL_ROMS, 0, SKIFF_ROMM_PAGE_SIZE + 1, &page));
    TEST_ASSERT_EQUAL_size_t(0, fake.request_count);
}

static void test_favourites_list_with_their_files_then_end(void) {
    serve_fixture(FAVOURITES_PAGE_PATH(0), "romm/roms-favorites-page-0.http");
    serve_fixture(FAVOURITES_PAGE_PATH(1), "romm/roms-favorites-page-1.http");
    skiff_romm_rom_page page;

    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_list_roms(&client, &FAVOURITES_WITH_FILES, 0, 1, &page));
    TEST_PRINTF("favourites page 0: %zu of %llu, '%s', file '%s' %llu bytes CRC-32 %lx", page.count,
                (unsigned long long)page.total, page.items[0].fs_name, page.items[0].file.file_name,
                (unsigned long long)page.items[0].file.size,
                (unsigned long)page.items[0].file.crc32);
    TEST_ASSERT_EQUAL_UINT64(1, page.total);
    TEST_ASSERT_EQUAL_size_t(1, page.count);
    TEST_ASSERT_EQUAL_UINT64(PAYLOAD_ROM_ID, page.items[0].id);
    TEST_ASSERT_TRUE(page.items[0].has_file);
    TEST_ASSERT_EQUAL_STRING(PAYLOAD_NAME, page.items[0].file.file_name);
    TEST_ASSERT_EQUAL_UINT64(4096, page.items[0].file.size);
    TEST_ASSERT_TRUE(page.items[0].file.has_crc32);
    TEST_ASSERT_EQUAL_HEX32(PAYLOAD_CRC32, page.items[0].file.crc32);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, page.items[0].file.name_status);

    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_list_roms(&client, &FAVOURITES_WITH_FILES, 1, 1, &page));
    TEST_ASSERT_EQUAL_size_t(0, page.count);
    TEST_ASSERT_EQUAL_UINT64(1, page.total);
}

static void test_a_list_asks_only_for_what_its_query_wants(void) {
    const skiff_romm_list_query favourites = {.platform_id = PSP_PLATFORM_ID,
                                              .filter = SKIFF_ROMM_LIST_FAVOURITES};
    const skiff_romm_list_query all_with_files = {
        .platform_id = PSP_PLATFORM_ID, .filter = SKIFF_ROMM_LIST_ALL, .with_files = 1};
    const char *empty = JSON_OK "{\"items\":[],\"total\":0,\"limit\":1,\"offset\":0}";
    serve_raw(PAGE_PATH(0) "&favorite=true", empty);
    serve_raw(PAGE_PATH(0) "&with_files=true", empty);
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &favourites, 0, 1, &page));
    TEST_PRINTF("a player without favourites gets an empty list: %llu",
                (unsigned long long)page.total);
    TEST_ASSERT_EQUAL_UINT64(0, page.total);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &all_with_files, 0, 1, &page));
    TEST_ASSERT_EQUAL_size_t(2, fake.request_count);
    TEST_ASSERT_EQUAL_STRING(PAGE_PATH(0) "&favorite=true", fake.log[0].url + strlen(BASE_URL));
    TEST_ASSERT_EQUAL_STRING(PAGE_PATH(0) "&with_files=true", fake.log[1].url + strlen(BASE_URL));
}

static void test_the_roms_with_saves_list_asks_for_has_saves(void) {
    const skiff_romm_list_query with_saves = {.platform_id = PSP_PLATFORM_ID,
                                              .filter = SKIFF_ROMM_LIST_WITH_SAVES};
    serve_raw(PAGE_PATH(0) "&has_saves=true",
              JSON_OK "{\"items\":[],\"total\":0,\"limit\":1,\"offset\":0}");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &with_saves, 0, 1, &page));
    TEST_ASSERT_EQUAL_size_t(1, fake.request_count);
    TEST_PRINTF("asked %s", fake.log[0].url + strlen(BASE_URL));
    TEST_ASSERT_EQUAL_STRING(PAGE_PATH(0) "&has_saves=true", fake.log[0].url + strlen(BASE_URL));
}

/* A list item of ROM 1 with save_target and save_target_layout as JSON values (NULL: absent). */
#define SAVE_FIELDS_MAX 256
static void item_with_save_target(const char *target, const char *layout, char *out, size_t size) {
    char fields[SAVE_FIELDS_MAX] = "";
    if (target != NULL) {
        snprintf(fields + strlen(fields), sizeof fields - strlen(fields), ",\"save_target\":%s",
                 target);
    }
    if (layout != NULL) {
        snprintf(fields + strlen(fields), sizeof fields - strlen(fields),
                 ",\"save_target_layout\":%s", layout);
    }
    snprintf(out, size,
             "{\"id\":1,\"platform_id\":1,\"name\":\"Game\",\"fs_name\":\"Game.iso\","
             "\"fs_size_bytes\":10%s}",
             fields);
}

static void test_a_roms_save_id_is_read_and_never_refuses_it(void) {
    static const struct {
        const char *target;
        const char *layout;
        const char *expected;
        skiff_romm_save_layout expected_layout;
    } CASES[] = {
        {"\"ULUS10064\"", "\"folder-prefix\"", "ULUS10064", SKIFF_ROMM_SAVE_LAYOUT_FOLDER_PREFIX},
        {"\"SKIF00002\"", "\"folder-exact\"", "SKIF00002", SKIFF_ROMM_SAVE_LAYOUT_OTHER},
        {"\"SKIF00002\"", "\"some-future-layout\"", "SKIF00002", SKIFF_ROMM_SAVE_LAYOUT_OTHER},
        {"\"SKIF00002\"", "null", "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"\"SKIF00002\"", NULL, "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"null", "null", "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {NULL, NULL, "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"\"\"", "\"folder-prefix\"", "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"42", "\"folder-prefix\"", "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"\"ULUS\\u000710064\"", "\"folder-prefix\"", "", SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"\"ULUS10064ULUS10064ULUS10064ULUS10064\"", "\"folder-prefix\"", "",
         SKIFF_ROMM_SAVE_LAYOUT_NONE},
        {"\"SKIF00002\"", "7", "SKIF00002", SKIFF_ROMM_SAVE_LAYOUT_NONE},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char item[RAW_MAX];
        item_with_save_target(CASES[i].target, CASES[i].layout, item, sizeof item);
        char page_json[2 * RAW_MAX];
        snprintf(page_json, sizeof page_json,
                 "{\"items\":[%s],\"total\":1,\"limit\":1,\"offset\":0}", item);
        skiff_romm_rom_page page;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                              skiff_romm_parse_rom_page(page_json, strlen(page_json), &page));
        const skiff_romm_rom_summary *rom = &page.items[0];
        TEST_PRINTF(
            "save_target %s, layout %s -> '%s', %d", CASES[i].target ? CASES[i].target : "-",
            CASES[i].layout ? CASES[i].layout : "-", rom->save_target, (int)rom->save_layout);
        if (CASES[i].expected_layout == SKIFF_ROMM_SAVE_LAYOUT_NONE) {
            TEST_ASSERT_EQUAL_STRING("", rom->save_target);
        } else {
            TEST_ASSERT_EQUAL_STRING(CASES[i].expected, rom->save_target);
        }
        TEST_ASSERT_EQUAL_INT(CASES[i].expected_layout, rom->save_layout);
        TEST_ASSERT_EQUAL_STRING("Game.iso", rom->fs_name);
    }
    TEST_PRINTF("a ROM's details carry it too");
    char item[RAW_MAX];
    item_with_save_target("\"ULUS10064\"", "\"folder-prefix\"", item, sizeof item);
    item[strlen(item) - 1] = '\0';
    char rom_json[2 * RAW_MAX];
    snprintf(rom_json, sizeof rom_json,
             "%s,\"files\":[{\"rom_id\":1,\"file_name\":\"Game.iso\",\"file_size_bytes\":10}]}",
             item);
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(rom_json, strlen(rom_json), &rom));
    TEST_ASSERT_EQUAL_STRING("ULUS10064", rom.summary.save_target);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_SAVE_LAYOUT_FOLDER_PREFIX, rom.summary.save_layout);
    TEST_PRINTF("the recorded ROMs are files RomM could not read a save ID from");
    serve_fixture("/api/roms/1", "romm/rom.http");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, PAYLOAD_ROM_ID, &rom));
    TEST_ASSERT_EQUAL_STRING("", rom.summary.save_target);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_SAVE_LAYOUT_NONE, rom.summary.save_layout);
}

static void test_a_favourite_of_another_platform_is_refused(void) {
    serve_raw(FAVOURITES_PAGE_PATH(0),
              JSON_OK "{\"items\":[{\"id\":9,\"platform_id\":2,\"fs_name\":\"a.iso\","
                      "\"fs_size_bytes\":1,\"files\":[]}],\"total\":1,\"limit\":1,\"offset\":0}");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_list_roms(&client, &FAVOURITES_WITH_FILES, 0, 1, &page));
    TEST_ASSERT_EQUAL_size_t(0, page.count);
}

typedef struct listed_file_case {
    const char *what;
    const char *item;
    int has_file;
    skiff_romm_name_status file_status;
} listed_file_case;

static void test_a_listed_file_is_kept_only_when_it_is_the_roms_only_one(void) {
#define ITEM_HEAD "{\"id\":5,\"platform_id\":1,\"fs_name\":\"Game.iso\",\"fs_size_bytes\":4,"
#define ITEM_BAD_NAME                                                                              \
    "{\"id\":5,\"platform_id\":1,\"fs_name\":\"G\\u0007.iso\",\"fs_size_bytes\":4,"
#define GOOD_FILE "{\"rom_id\":5,\"file_name\":\"Game.iso\",\"file_size_bytes\":4}"
    static const listed_file_case CASES[] = {
        {"no files listed", ITEM_HEAD "\"files\":[]}", 0, SKIFF_ROMM_NAME_OK},
        {"no files field", ITEM_HEAD "\"crc_hash\":null}", 0, SKIFF_ROMM_NAME_OK},
        {"one file", ITEM_HEAD "\"files\":[" GOOD_FILE "]}", 1, SKIFF_ROMM_NAME_OK},
        {"two files", ITEM_HEAD "\"files\":[" GOOD_FILE "," GOOD_FILE "]}", 0, SKIFF_ROMM_NAME_OK},
        {"a file of another ROM",
         ITEM_HEAD "\"files\":[{\"rom_id\":6,\"file_name\":\"Game.iso\",\"file_size_bytes\":4}]}",
         0, SKIFF_ROMM_NAME_OK},
        {"a file without a size",
         ITEM_HEAD "\"files\":[{\"rom_id\":5,\"file_name\":\"Game.iso\"}]}", 0, SKIFF_ROMM_NAME_OK},
        {"files that are not an array", ITEM_HEAD "\"files\":{}}", 0, SKIFF_ROMM_NAME_OK},
        {"a file name with a control character",
         ITEM_HEAD
         "\"files\":[{\"rom_id\":5,\"file_name\":\"G\\u0007.iso\",\"file_size_bytes\":4}]}",
         1, SKIFF_ROMM_NAME_CONTROL_CHAR},
        {"a clean file of a ROM with an unusable name", ITEM_BAD_NAME "\"files\":[" GOOD_FILE "]}",
         1, SKIFF_ROMM_NAME_CONTROL_CHAR},
    };
#undef ITEM_HEAD
#undef ITEM_BAD_NAME
#undef GOOD_FILE
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char json[RAW_MAX];
        snprintf(json, sizeof json, "{\"items\":[%s],\"total\":1,\"offset\":0}", CASES[i].item);
        skiff_romm_rom_page page;
        const skiff_err err = skiff_romm_parse_rom_page(json, strlen(json), &page);
        TEST_PRINTF("%s -> %s, has_file %d, file status %d", CASES[i].what, skiff_err_name(err),
                    page.items[0].has_file, (int)page.items[0].file.name_status);
        TEST_ASSERT_EQUAL_INT_MESSAGE(SKIFF_OK, err, CASES[i].what);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(1, page.count, CASES[i].what);
        TEST_ASSERT_EQUAL_INT_MESSAGE(CASES[i].has_file, page.items[0].has_file, CASES[i].what);
        TEST_ASSERT_EQUAL_INT_MESSAGE(CASES[i].file_status, page.items[0].file.name_status,
                                      CASES[i].what);
        if (!CASES[i].has_file) {
            TEST_ASSERT_EQUAL_STRING_MESSAGE("", page.items[0].file.file_name, CASES[i].what);
        }
    }
}

typedef struct item_case {
    const char *why;
    const char *item;
    skiff_err expected;
} item_case;

static void test_every_field_is_checked_before_a_rom_is_shown(void) {
    const item_case cases[] = {
        {"minimal", "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}",
         SKIFF_OK},
        {"name and crc null",
         "{\"id\":7,\"platform_id\":1,\"name\":null,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1,"
         "\"crc_hash\":null}",
         SKIFF_OK},
        {"crc empty",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1,\"crc_hash\":\"\"}",
         SKIFF_OK},
        {"crc without leading zeros",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1,\"crc_hash\":"
         "\"abc\"}",
         SKIFF_OK},
        {"4 GiB - 1 bytes",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":4294967295}",
         SKIFF_OK},
        {"no id", "{\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}", SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"id as text", "{\"id\":\"7\",\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"no fs_name", "{\"id\":7,\"platform_id\":1,\"fs_size_bytes\":1}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"empty fs_name", "{\"id\":7,\"platform_id\":1,\"fs_name\":\"\",\"fs_size_bytes\":1}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"negative size", "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":-1}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"fractional size",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1.5}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"size past 2^53",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1e300}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"id 2^53 + 1, which a double reads as 2^53",
         "{\"id\":9007199254740993,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"fs_name with an escaped NUL",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\\u0000.txt\",\"fs_size_bytes\":1}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"an escaped backslash before u0000 is just text",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a\\\\u0000.iso\",\"fs_size_bytes\":1}",
         SKIFF_OK},
        {"crc not hex",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1,\"crc_hash\":"
         "\"xyz\"}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
        {"crc of nine digits",
         "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1,\"crc_hash\":"
         "\"123456789\"}",
         SKIFF_ERR_ROMM_BAD_RESPONSE},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        tearDown();
        setUp();
        serve_page_item(cases[i].item);
        skiff_romm_rom_page page;
        const skiff_err err = list_first_page(&page);
        TEST_PRINTF("%s -> %s", cases[i].why, skiff_err_name(err));
        TEST_ASSERT_EQUAL_STRING_MESSAGE(skiff_err_name(cases[i].expected), skiff_err_name(err),
                                         cases[i].why);
        if (err == SKIFF_OK) {
            TEST_ASSERT_EQUAL_UINT64(7, page.items[0].id);
        } else {
            TEST_ASSERT_EQUAL_size_t(0, page.count);
            TEST_ASSERT_EQUAL_UINT64(0, page.items[0].id);
        }
    }
}

/* ---- Names that cannot be used as they are ---- */

#define ROM_ITEM(id, fs_name)                                                                      \
    "{\"id\":" #id ",\"platform_id\":1,\"name\":\"Game " #id "\",\"fs_name\":\"" fs_name "\","     \
    "\"fs_size_bytes\":" #id "}"

static void assert_usable(const skiff_romm_rom_summary *rom, uint64_t id, const char *fs_name) {
    TEST_ASSERT_EQUAL_UINT64(id, rom->id);
    TEST_ASSERT_EQUAL_STRING(fs_name, rom->fs_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, rom->name_status);
}

static void test_a_rom_with_a_control_character_is_listed_but_not_downloadable(void) {
    static const char page_json[] = "{\"items\":[" ROM_ITEM(1, "a.iso") "," ROM_ITEM(
        2, "b\\u001b[2Jc\\td.iso") "," ROM_ITEM(3, "e.iso") "],\"total\":3,\"offset\":0}";
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_rom_page(page_json, sizeof page_json - 1, &page));
    TEST_PRINTF("middle ROM shows as '%s', status %d", page.items[1].fs_name,
                page.items[1].name_status);
    TEST_ASSERT_EQUAL_size_t(3, page.count);
    assert_usable(&page.items[0], 1, "a.iso");
    TEST_ASSERT_EQUAL_UINT64(2, page.items[1].id);
    TEST_ASSERT_EQUAL_STRING("b?[2Jc?d.iso", page.items[1].fs_name);
    TEST_ASSERT_EQUAL_STRING("Game 2", page.items[1].name);
    TEST_ASSERT_EQUAL_UINT64(2, page.items[1].size);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, page.items[1].name_status);
    assert_usable(&page.items[2], 3, "e.iso");
}

static void test_a_title_with_a_control_character_marks_its_rom(void) {
    static const char page_json[] =
        "{\"items\":[{\"id\":4,\"platform_id\":1,\"name\":\"Bad\\u0007Title\",\"fs_name\":"
        "\"ok.iso\",\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_rom_page(page_json, sizeof page_json - 1, &page));
    TEST_ASSERT_EQUAL_STRING("Bad?Title", page.items[0].name);
    TEST_ASSERT_EQUAL_STRING("ok.iso", page.items[0].fs_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, page.items[0].name_status);
}

static void test_a_file_with_a_control_character_is_listed_but_not_downloadable(void) {
    static const char rom_json[] =
        "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Folder\",\"fs_size_bytes\":3,\"files\":["
        "{\"rom_id\":3,\"file_name\":\"one.bin\",\"file_size_bytes\":1},"
        "{\"rom_id\":3,\"file_name\":\"tw\\u000ao.bin\",\"file_size_bytes\":1},"
        "{\"rom_id\":3,\"file_name\":\"three.bin\",\"file_size_bytes\":1}]}";
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(rom_json, sizeof rom_json - 1, &rom));
    TEST_ASSERT_EQUAL_size_t(3, rom.stored_count);
    TEST_ASSERT_EQUAL_STRING("one.bin", rom.files[0].file_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, rom.files[0].name_status);
    TEST_ASSERT_EQUAL_STRING("tw?o.bin", rom.files[1].file_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, rom.files[1].name_status);
    TEST_ASSERT_EQUAL_STRING("three.bin", rom.files[2].file_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, rom.files[2].name_status);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, rom.summary.name_status);
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_content_url(&client, 3, &rom.files[1],
                                                 SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_content_url(&client, 3, &rom.files[2],
                                                 SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
}

/* A ROM page of one item whose fs_name is `name`. */
static void parse_with_fs_name(const char *name, skiff_romm_rom_page *page) {
    static char json[RAW_MAX];
    snprintf(json, sizeof json,
             "{\"items\":[{\"id\":5,\"platform_id\":1,\"fs_name\":\"%s\",\"fs_size_bytes\":1}],"
             "\"total\":1,\"offset\":0}",
             name);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom_page(json, strlen(json), page));
}

static void test_a_clean_file_of_a_rom_with_an_unusable_name_gets_no_url(void) {
    static const char rom_json[] =
        "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Fold\\u001ber\",\"fs_size_bytes\":1,"
        "\"files\":[{\"rom_id\":3,\"file_name\":\"clean.iso\",\"file_size_bytes\":1}]}";
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(rom_json, sizeof rom_json - 1, &rom));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, rom.summary.name_status);
    TEST_ASSERT_EQUAL_STRING("clean.iso", rom.files[0].file_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, rom.files[0].name_status);
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_content_url(&client, 3, &rom.files[0],
                                                 SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
}

static void test_c1_control_characters_count_as_one_control_each(void) {
    static const char page_json[] =
        "{\"items\":[{\"id\":5,\"platform_id\":1,\"name\":\"x\\u0085y\",\"fs_name\":"
        "\"a\\u009b2J\xC2\x85"
        "b.iso\",\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_rom_page(page_json, sizeof page_json - 1, &page));
    TEST_PRINTF("escaped and raw C1 controls show as '%s' / '%s'", page.items[0].name,
                page.items[0].fs_name);
    TEST_ASSERT_EQUAL_STRING("x?y", page.items[0].name);
    TEST_ASSERT_EQUAL_STRING("a?2J?b.iso", page.items[0].fs_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, page.items[0].name_status);

    static const char rom_json[] =
        "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Folder\",\"fs_size_bytes\":1,\"files\":["
        "{\"rom_id\":3,\"file_name\":\"f\\u009b.iso\",\"file_size_bytes\":1}]}";
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(rom_json, sizeof rom_json - 1, &rom));
    TEST_ASSERT_EQUAL_STRING("f?.iso", rom.files[0].file_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, rom.files[0].name_status);
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_content_url(&client, 3, &rom.files[0],
                                                 SKIFF_ROMM_FORMAT_STORED, url, sizeof url));

    TEST_PRINTF("U+00A0 and U+00E9 share the C2/C3 lead bytes but are text");
    static const char text_json[] =
        "{\"items\":[{\"id\":5,\"platform_id\":1,\"fs_name\":\"a\\u00a0b\\u00e9.iso\","
        "\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_rom_page(text_json, sizeof text_json - 1, &page));
    TEST_ASSERT_EQUAL_STRING("a\xC2\xA0"
                             "b\xC3\xA9.iso",
                             page.items[0].fs_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, page.items[0].name_status);

    TEST_PRINTF("strict fields refuse a C1 control");
    skiff_romm_server server;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_check_version("5.3\xC2\x9b", &server));
}

static void test_a_raw_delete_byte_in_a_name_is_still_refused(void) {
    static const char page_json[] = "{\"items\":[{\"id\":5,\"platform_id\":1,\"fs_name\":"
                                    "\"a\x7f.iso\",\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom_page(page_json, sizeof page_json - 1, &page));
}

static void test_an_overlong_name_is_cut_at_a_character_with_a_marker(void) {
    enum { FIELD = SKIFF_ROMM_FILE_NAME_MAX };
    char name[FIELD + 8];
    skiff_romm_rom_page page;

    TEST_PRINTF("a name that just fits is kept whole");
    memset(name, 'a', FIELD - 1);
    name[FIELD - 1] = '\0';
    parse_with_fs_name(name, &page);
    TEST_ASSERT_EQUAL_STRING(name, page.items[0].fs_name);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_OK, page.items[0].name_status);

    TEST_PRINTF("one byte more is cut, with the marker in its last byte");
    memset(name, 'a', FIELD);
    name[FIELD] = '\0';
    parse_with_fs_name(name, &page);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_TOO_LONG, page.items[0].name_status);
    TEST_ASSERT_EQUAL_size_t(FIELD - 1, strlen(page.items[0].fs_name));
    TEST_ASSERT_EQUAL_STRING(SKIFF_ROMM_NAME_CUT_MARKER, page.items[0].fs_name + FIELD - 2);

    TEST_PRINTF("a two-byte 'e acute' across the cut is dropped whole, never split");
    memset(name, 'a', FIELD - 3);
    memcpy(name + FIELD - 3, "\xC3\xA9xyz", 6);
    parse_with_fs_name(name, &page);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_TOO_LONG, page.items[0].name_status);
    TEST_ASSERT_EQUAL_size_t(FIELD - 2, strlen(page.items[0].fs_name));
    TEST_ASSERT_EQUAL_CHAR('a', page.items[0].fs_name[FIELD - 4]);
    TEST_ASSERT_EQUAL_STRING(SKIFF_ROMM_NAME_CUT_MARKER, page.items[0].fs_name + FIELD - 3);

    TEST_PRINTF("too long and a control character: the control character is reported");
    memset(name, 'a', FIELD + 2);
    memcpy(name, "\\u0001", 6);
    name[FIELD + 2] = '\0';
    parse_with_fs_name(name, &page);
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, page.items[0].name_status);
    TEST_ASSERT_EQUAL_CHAR(SKIFF_ROMM_NAME_REPLACEMENT, page.items[0].fs_name[0]);
}

static void test_an_overlong_file_name_is_listed_but_not_downloadable(void) {
    char json[RAW_MAX];
    char name[SKIFF_ROMM_FILE_NAME_MAX + 1];
    memset(name, 'f', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    snprintf(json, sizeof json,
             "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Folder\",\"fs_size_bytes\":1,\"files\":["
             "{\"rom_id\":3,\"file_name\":\"%s\",\"file_size_bytes\":1}]}",
             name);
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(json, strlen(json), &rom));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_TOO_LONG, rom.files[0].name_status);
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_content_url(&client, 3, &rom.files[0],
                                                 SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
}

static void test_structural_problems_still_refuse_the_page(void) {
    static const char *const BROKEN[] = {
        "{\"items\":[" ROM_ITEM(1, "a.iso") ",{\"id\":2,\"platform_id\":1,\"fs_name\":7,"
                                            "\"fs_size_bytes\":1}],\"total\":2,\"offset\":0}",
        "{\"items\":[" ROM_ITEM(1, "a.iso") ",{\"id\":2,\"platform_id\":1,\"fs_name\":\"\","
                                            "\"fs_size_bytes\":1}],\"total\":2,\"offset\":0}",
        "{\"items\":[" ROM_ITEM(1,
                                "a.iso") ",{\"id\":2,\"platform_id\":1,\"fs_name\":\"b\\u0000"
                                         "c.iso\",\"fs_size_bytes\":1}],\"total\":2,\"offset\":0}",
        "{\"items\":[" ROM_ITEM(1, "a.iso") ",{\"platform_id\":1,\"fs_name\":\"b.iso\","
                                            "\"fs_size_bytes\":1}],\"total\":2,\"offset\":0}",
    };
    for (size_t i = 0; i < sizeof BROKEN / sizeof BROKEN[0]; i++) {
        skiff_romm_rom_page page;
        TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                              skiff_romm_parse_rom_page(BROKEN[i], strlen(BROKEN[i]), &page));
        TEST_ASSERT_EQUAL_size_t(0, page.count);
    }
}

static void test_a_rom_of_another_platform_is_refused(void) {
    serve_page_item("{\"id\":7,\"platform_id\":2,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
    TEST_ASSERT_EQUAL_size_t(0, page.count);
}

static void test_a_page_beyond_its_total_is_refused(void) {
    serve_raw(PAGE_PATH(0), JSON_OK "{\"items\":[{\"id\":7,\"platform_id\":1,\"fs_name\":"
                                    "\"a.iso\",\"fs_size_bytes\":1}],\"total\":0,\"offset\":0}");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
    static const char past_the_end[] = "{\"items\":[],\"total\":1,\"offset\":2}";
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom_page(past_the_end, sizeof past_the_end - 1, &page));
}

static void test_a_file_of_another_rom_past_the_kept_ones_is_refused_too(void) {
    char json[MANY_FILES_MAX] =
        "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Folder\",\"fs_size_bytes\":20,"
        "\"files\":[";
    for (size_t i = 0; i <= SKIFF_ROMM_FILES_MAX; i++) {
        char file[96];
        /* The file after the last one kept belongs to ROM 4. */
        snprintf(file, sizeof file,
                 "%s{\"rom_id\":%d,\"file_name\":\"part%zu.bin\",\"file_size_bytes\":1}",
                 i == 0 ? "" : ",", i == SKIFF_ROMM_FILES_MAX ? 4 : 3, i);
        const size_t used = strlen(json);
        TEST_ASSERT_LESS_THAN_size_t(sizeof json - 4, used + strlen(file));
        memcpy(json + used, file, strlen(file) + 1);
    }
    memcpy(json + strlen(json), "]}", 3);
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom(json, strlen(json), &rom));
    TEST_ASSERT_EQUAL_size_t(0, rom.stored_count);
}

static void test_control_characters_in_a_string_are_refused(void) {
    static const char with_nul[] =
        "{\"items\":[{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\0x\","
        "\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    static const char with_newline[] =
        "{\"items\":[{\"id\":7,\"platform_id\":1,\"fs_name\":"
        "\"a.iso\nx\",\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    static const char nul_after[] = "{\"items\":[],\"total\":0,\"offset\":0}\0";
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom_page(with_nul, sizeof with_nul - 1, &page));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom_page(with_newline, sizeof with_newline - 1, &page));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom_page(nul_after, sizeof nul_after - 1, &page));
    TEST_PRINTF(
        "an escaped control character is not structure: the ROM is listed, not downloadable");
    static const char *const ESCAPED[] = {"\\u000a", "\\u000D", "\\u001b", "\\u001f",
                                          "\\u007f", "\\n",     "\\t"};
    for (size_t i = 0; i < sizeof ESCAPED / sizeof ESCAPED[0]; i++) {
        char item[RAW_MAX];
        snprintf(item, sizeof item,
                 "{\"items\":[{\"id\":7,\"platform_id\":1,\"fs_name\":\"a%s.iso\","
                 "\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}",
                 ESCAPED[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom_page(item, strlen(item), &page));
        TEST_PRINTF("fs_name with %s shows as '%s'", ESCAPED[i], page.items[0].fs_name);
        TEST_ASSERT_EQUAL_STRING("a?.iso", page.items[0].fs_name);
        TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_NAME_CONTROL_CHAR, page.items[0].name_status);
    }
    TEST_PRINTF("an escaped non-ASCII character is text");
    static const char accented[] =
        "{\"items\":[{\"id\":7,\"platform_id\":1,\"fs_name\":"
        "\"caf\\u00e9.iso\",\"fs_size_bytes\":1}],\"total\":1,\"offset\":0}";
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_rom_page(accented, sizeof accented - 1, &page));
    TEST_ASSERT_EQUAL_STRING("caf\xC3\xA9.iso", page.items[0].fs_name);
    TEST_PRINTF("blanks between values are not inside a string");
    static const char spaced[] = "{\n\t\"items\": [],\r\n\"total\": 0, \"offset\": 0}";
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom_page(spaced, sizeof spaced - 1, &page));
}

static void test_a_file_of_another_rom_is_refused(void) {
    static const char json[] = "{\"id\":3,\"platform_id\":1,\"fs_name\":\"a.iso\","
                               "\"fs_size_bytes\":1,\"files\":[{\"rom_id\":4,\"file_name\":"
                               "\"a.iso\",\"file_size_bytes\":1}]}";
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom(json, sizeof json - 1, &rom));
    TEST_ASSERT_EQUAL_size_t(0, rom.file_count);
}

static void test_the_largest_exact_id_is_accepted(void) {
    serve_page_item(
        "{\"id\":9007199254740991,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1}");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_first_page(&page));
    TEST_ASSERT_EQUAL_UINT64(9007199254740991ULL, page.items[0].id);
}

static void test_valid_json_followed_by_junk_is_refused(void) {
    serve_raw(PAGE_PATH(0), JSON_OK "{\"items\":[],\"total\":0,\"offset\":0}<html>login</html>");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
    tearDown();
    setUp();
    serve_raw(PAGE_PATH(0), JSON_OK "{\"items\":[],\"total\":0,\"offset\":0}{\"items\":[]}");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
    tearDown();
    setUp();
    serve_raw(PAGE_PATH(0), JSON_OK "{\"items\":[],\"total\":0,\"offset\":0}\r\n\t ");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_first_page(&page));
}

/* A ROM page padded with an array of `values` zeros, which cJSON would turn into that many nodes.
 */
static char *padded_page(size_t values) {
    static const char head[] = "{\"items\":[],\"total\":0,\"offset\":0,\"pad\":[";
    const size_t length = sizeof head - 1 + 2 * values + 2;
    char *json = malloc(length + 1);
    TEST_ASSERT_NOT_NULL(json);
    memcpy(json, head, sizeof head - 1);
    size_t used = sizeof head - 1;
    for (size_t i = 0; i < values; i++) {
        json[used++] = '0';
        json[used++] = i + 1 < values ? ',' : ']';
    }
    json[used++] = '}';
    json[used] = '\0';
    return json;
}

static void test_a_body_of_too_many_tiny_values_is_refused_before_parsing(void) {
    skiff_romm_rom_page page;
    /* The page itself opens '{' and '[' and has 3 commas before "pad" opens its '['. */
    const size_t fixed_openings = 6;
    char *json = padded_page(SKIFF_ROMM_JSON_NODES_MAX - fixed_openings);
    TEST_PRINTF("%zu bytes holding %d values: just under the limit", strlen(json),
                SKIFF_ROMM_JSON_NODES_MAX - (int)fixed_openings);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom_page(json, strlen(json), &page));
    free(json);
    json = padded_page(SKIFF_ROMM_JSON_NODES_MAX - fixed_openings + 1);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_rom_page(json, strlen(json), &page));
    free(json);
}

static void test_a_crc_without_leading_zeros_keeps_its_value(void) {
    serve_page_item(
        "{\"id\":7,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":4294967295,"
        "\"crc_hash\":\"abc\"}");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_first_page(&page));
    TEST_ASSERT_EQUAL_HEX32(0xabcU, page.items[0].crc32);
    TEST_ASSERT_EQUAL_UINT64(4294967295ULL, page.items[0].size);
}

/* ---- What is not RomM's JSON ---- */

static void test_a_proxy_login_page_is_a_bad_response(void) {
    serve_raw(PAGE_PATH(0), "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                            "<!DOCTYPE html><html><body>Sign in to continue</body></html>");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
}

static void test_a_cut_response_is_a_bad_response(void) {
    serve_raw(PAGE_PATH(0),
              JSON_OK "{\"items\":[{\"id\":1,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_si");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
}

static void test_an_empty_body_is_a_bad_response(void) {
    serve_raw(PAGE_PATH(0), JSON_OK);
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));
}

static void test_a_connection_lost_mid_body_keeps_its_error(void) {
    fake_route *route = fake_transport_add_fixture(&fake, PAGE_PATH(0), "romm/roms-page-0.http");
    TEST_ASSERT_NOT_NULL(route);
    route->fail_after_bytes = 100;
    route->fail_mid_body = SKIFF_ERR_NET_CONNECTION_LOST;
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_NET_CONNECTION_LOST, list_first_page(&page));
}

static void test_a_server_error_is_a_romm_server_error(void) {
    serve_raw(PAGE_PATH(0), "HTTP/1.1 500 Internal Server Error\r\nContent-Type: text/plain\r\n"
                            "\r\nInternal Server Error");
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_SERVER, list_first_page(&page));
}

static void test_an_unreachable_server_keeps_the_network_error(void) {
    fake_route *route = serve_raw(PAGE_PATH(0), JSON_OK "{}");
    route->fail_before_response = SKIFF_ERR_NET_CONNECT;
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_NET_CONNECT, list_first_page(&page));
}

/* A 200 response whose body is `bytes` long: valid JSON padded with blanks. */
static char *oversized_response(size_t bytes, int with_length) {
    char header[128];
    const int header_length =
        with_length ? snprintf(header, sizeof header,
                               "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", bytes)
                    : snprintf(header, sizeof header, "HTTP/1.1 200 OK\r\n\r\n");
    char *raw = malloc((size_t)header_length + bytes + 1);
    TEST_ASSERT_NOT_NULL(raw);
    memcpy(raw, header, (size_t)header_length);
    memset(raw + header_length, ' ', bytes);
    static const char json[] = "{\"items\":[],\"total\":0,\"offset\":0}";
    memcpy(raw + header_length, json, sizeof json - 1);
    raw[(size_t)header_length + bytes] = '\0';
    return raw;
}

static void test_a_body_past_the_cap_is_refused_not_cut(void) {
    char *raw = oversized_response(SKIFF_ROMM_BODY_MAX + 1, 0);
    serve_raw(PAGE_PATH(0), raw);
    free(raw);
    skiff_romm_rom_page page;
    TEST_PRINTF("a body of %zu bytes without Content-Length", SKIFF_ROMM_BODY_MAX + 1);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));

    tearDown();
    setUp();
    raw = oversized_response(SKIFF_ROMM_BODY_MAX + 1, 1);
    serve_raw(PAGE_PATH(0), raw);
    free(raw);
    TEST_PRINTF("and one that announces its size is refused at the first chunk");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_first_page(&page));

    tearDown();
    setUp();
    raw = oversized_response(SKIFF_ROMM_BODY_MAX, 0);
    serve_raw(PAGE_PATH(0), raw);
    free(raw);
    TEST_PRINTF("exactly the cap is read and parsed");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_first_page(&page));
    TEST_ASSERT_EQUAL_size_t(0, page.count);
}

/* ---- Collections ---- */

#define PATH_COLLECTIONS "/api/collections"
#define PATH_SMART_COLLECTIONS "/api/collections/smart"
/* A collection item as RomM 5.4 sends one, the fields Skiff reads first, then the ROM ids and
 * covers it skips. */
#define COLLECTION(id, name, count, smart, favourite)                                              \
    "{\"id\":" #id ",\"name\":" name ",\"rom_count\":" #count ",\"is_smart\":" smart               \
    ",\"is_favorite\":" favourite ",\"is_virtual\":false,\"is_public\":true,\"rom_ids\":[1,2],"    \
    "\"path_covers_small\":[\"/assets/romm/resources/roms/1/1/cover/small.png?ts=x\"]}"
#define REGULAR(id, name, count) COLLECTION(id, "\"" name "\"", count, "false", "false")
#define SMART(id, name, count) COLLECTION(id, "\"" name "\"", count, "true", "false")

static skiff_romm_collection_list collections;

/* RomM's two lists: regular holds the regular list's items, smart the smart list's. */
static void serve_collections(const char *regular, const char *smart) {
    static char raw[RAW_MAX];
    snprintf(raw, sizeof raw, JSON_OK "[%s]", regular);
    serve_raw(PATH_COLLECTIONS, raw);
    snprintf(raw, sizeof raw, JSON_OK "[%s]", smart);
    serve_raw(PATH_SMART_COLLECTIONS, raw);
}

static skiff_err list_collections(void) {
    const skiff_err err = skiff_romm_list_collections(&client, &collections);
    TEST_PRINTF("collections -> %s, %zu", skiff_err_name(err), collections.count);
    for (size_t i = 0; i < collections.count; i++) {
        TEST_PRINTF("  %llu%s '%s', %llu ROMs", (unsigned long long)collections.items[i].id,
                    collections.items[i].smart ? " (smart)" : "", collections.items[i].name,
                    (unsigned long long)collections.items[i].rom_count);
    }
    return err;
}

static void test_collections_list_regular_then_smart_without_favourites(void) {
    serve_collections(COLLECTION(1, "\"Favorites\"", 3, "false",
                                 "true") "," REGULAR(5, "Shelf", 34) "," REGULAR(3, "Empty", 0),
                      SMART(2, "Smart", 15));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_collections());
    TEST_ASSERT_EQUAL_size_t(2, fake.request_count);
    TEST_ASSERT_EQUAL_STRING(PATH_COLLECTIONS, fake.log[0].url + strlen(BASE_URL));
    TEST_ASSERT_EQUAL_STRING(PATH_SMART_COLLECTIONS, fake.log[1].url + strlen(BASE_URL));
    TEST_ASSERT_EQUAL_size_t(3, collections.count);
    TEST_ASSERT_EQUAL_UINT64(5, collections.items[0].id);
    TEST_ASSERT_EQUAL_STRING("Shelf", collections.items[0].name);
    TEST_ASSERT_EQUAL_UINT64(34, collections.items[0].rom_count);
    TEST_ASSERT_FALSE(collections.items[0].smart);
    TEST_ASSERT_EQUAL_UINT64(0, collections.items[1].rom_count);
    TEST_ASSERT_EQUAL_UINT64(2, collections.items[2].id);
    TEST_ASSERT_TRUE(collections.items[2].smart);
    TEST_PRINTF("the token is sent: listing collections needs collections.read");
    TEST_ASSERT_EQUAL_INT(SKIFF_HTTP_GET, fake.log[0].method);
}

static void test_the_recorded_collections_and_their_games(void) {
    serve_fixture(PATH_COLLECTIONS, "romm/collections.http");
    serve_fixture(PATH_SMART_COLLECTIONS, "romm/collections-smart.http");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_collections());
    TEST_PRINTF("the seed's shelves in RomM's order, the viewer's public one, then the smart one; "
                "the favourites left out");
    TEST_ASSERT_EQUAL_size_t(4, collections.count);
    TEST_ASSERT_EQUAL_STRING("Skiff Empty Shelf", collections.items[0].name);
    TEST_ASSERT_EQUAL_UINT64(0, collections.items[0].rom_count);
    TEST_ASSERT_EQUAL_STRING("Skiff Shelf", collections.items[1].name);
    TEST_ASSERT_EQUAL_UINT64(2, collections.items[1].id);
    TEST_ASSERT_EQUAL_UINT64(2, collections.items[1].rom_count);
    TEST_ASSERT_EQUAL_STRING("Skiff Viewer Shelf", collections.items[2].name);
    TEST_ASSERT_EQUAL_STRING("Skiff Smart Shelf", collections.items[3].name);
    TEST_ASSERT_TRUE(collections.items[3].smart);
    TEST_ASSERT_EQUAL_UINT64(1, collections.items[3].id);

    TEST_PRINTF("each one's games, a page of one: the shelf starts with the extra ROM");
    serve_fixture(PAGE_PATH(0) "&collection_id=2", "romm/roms-collection-page-0.http");
    serve_fixture(PAGE_PATH(0) "&smart_collection_id=1", "romm/roms-smart-collection-page-0.http");
    const skiff_romm_list_query shelf = {.platform_id = PSP_PLATFORM_ID,
                                         .filter = SKIFF_ROMM_LIST_COLLECTION,
                                         .collection_id = collections.items[1].id};
    const skiff_romm_list_query smart = {.platform_id = PSP_PLATFORM_ID,
                                         .filter = SKIFF_ROMM_LIST_SMART_COLLECTION,
                                         .collection_id = collections.items[3].id};
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &shelf, 0, 1, &page));
    TEST_ASSERT_EQUAL_UINT64(2, page.total);
    TEST_ASSERT_EQUAL_UINT64(EXTRA_ROM_ID, page.items[0].id);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &smart, 0, 1, &page));
    TEST_ASSERT_EQUAL_UINT64(1, page.total);
    TEST_ASSERT_EQUAL_STRING(EXTRA_NAME, page.items[0].fs_name);
}

static void test_a_token_without_collections_read_is_forbidden(void) {
    serve_fixture(PATH_COLLECTIONS, "romm/collections-forbidden.http");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_FORBIDDEN, list_collections());
    TEST_ASSERT_EQUAL_size_t(0, collections.count);
    TEST_ASSERT_EQUAL_size_t(1, fake.request_count);
}

static void test_a_failed_smart_list_empties_the_whole_list(void) {
    serve_raw(PATH_COLLECTIONS, JSON_OK "[" REGULAR(5, "Shelf", 1) "]");
    serve_raw(PATH_SMART_COLLECTIONS, "HTTP/1.1 500 Internal Server Error\r\n\r\n");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_SERVER, list_collections());
    TEST_ASSERT_EQUAL_size_t(0, collections.count);
}

typedef struct collection_case {
    const char *what;
    const char *item;
} collection_case;

static void test_every_field_of_a_collection_is_checked(void) {
    static const collection_case CASES[] = {
        {"not an object", "[]"},
        {"no id", "{\"name\":\"a\",\"rom_count\":1,\"is_smart\":false}"},
        {"id 0", COLLECTION(0, "\"a\"", 1, "false", "false")},
        {"negative id", COLLECTION(-1, "\"a\"", 1, "false", "false")},
        {"id as text", "{\"id\":\"5\",\"name\":\"a\",\"rom_count\":1,\"is_smart\":false}"},
        {"no count", "{\"id\":5,\"name\":\"a\",\"is_smart\":false}"},
        {"fractional count", COLLECTION(5, "\"a\"", 1.5, "false", "false")},
        {"name not a string", COLLECTION(5, "7", 1, "false", "false")},
        {"no kind", "{\"id\":5,\"name\":\"a\",\"rom_count\":1}"},
        {"kind not a boolean", COLLECTION(5, "\"a\"", 1, "0", "false")},
        {"a smart one in the regular list", COLLECTION(5, "\"a\"", 1, "true", "false")},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        tearDown();
        setUp();
        char regular[RAW_MAX];
        snprintf(regular, sizeof regular, REGULAR(1, "Kept", 1) ",%s", CASES[i].item);
        serve_collections(regular, "");
        TEST_PRINTF("%s: %s", CASES[i].what, CASES[i].item);
        TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_collections());
        TEST_ASSERT_EQUAL_size_t(0, collections.count);
    }
    TEST_PRINTF("a regular one in the smart list is refused too");
    tearDown();
    setUp();
    serve_collections("", REGULAR(5, "a", 1));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_collections());
    TEST_PRINTF("and a list that is not an array");
    tearDown();
    setUp();
    serve_raw(PATH_COLLECTIONS, JSON_OK "{\"items\":[]}");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, list_collections());
}

static void test_a_collection_name_is_only_shown(void) {
    serve_collections(COLLECTION(1, "null", 1, "false", "false") "," REGULAR(
                          2, "Bad\\u0007Name", 1) "," REGULAR(3, "Caf\\u00e9", 1),
                      COLLECTION(4, "\"\"", 1, "true", "false"));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_collections());
    TEST_PRINTF("no name is listed empty (the screen names it); a control character is shown as ?");
    TEST_ASSERT_EQUAL_size_t(4, collections.count);
    TEST_ASSERT_EQUAL_STRING("", collections.items[0].name);
    TEST_ASSERT_EQUAL_STRING("Bad?Name", collections.items[1].name);
    TEST_ASSERT_EQUAL_STRING("Caf\xC3\xA9", collections.items[2].name);
    TEST_ASSERT_EQUAL_STRING("", collections.items[3].name);

    TEST_PRINTF("a name too long for the PSP (RomM allows 400 characters) is cut, with a marker");
    char name[SKIFF_ROMM_NAME_MAX + 16];
    memset(name, 'a', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    char json[RAW_MAX];
    snprintf(json, sizeof json, "[{\"id\":9,\"name\":\"%s\",\"rom_count\":1,\"is_smart\":false}]",
             name);
    memset(&collections, 0, sizeof collections);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_collections(json, strlen(json), 0, &collections));
    TEST_ASSERT_EQUAL_size_t(1, collections.count);
    const size_t length = strlen(collections.items[0].name);
    TEST_ASSERT_EQUAL_size_t(SKIFF_ROMM_NAME_MAX - 1, length);
    TEST_ASSERT_EQUAL_STRING(SKIFF_ROMM_NAME_CUT_MARKER, collections.items[0].name + length - 1);
}

static void test_favourites_and_virtual_collections_are_left_out(void) {
    serve_collections(
        COLLECTION(1, "\"Favorites\"", 3, "false", "true") "," REGULAR(
            8, "Genre", 900) ",{\"id\":7,\"name\":\"v\",\"rom_count\":2,\"is_smart\":false,"
                             "\"is_virtual\":true}",
        "");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_collections());
    TEST_ASSERT_EQUAL_size_t(1, collections.count);
    TEST_ASSERT_EQUAL_UINT64(8, collections.items[0].id);
}

/* A JSON array of count regular collections, ids from 1. */
static char *many_collections(size_t count) {
    enum { ITEM_MAX = 96 };
    char *json = malloc(count * ITEM_MAX + 3);
    TEST_ASSERT_NOT_NULL(json);
    size_t used = 0;
    json[used++] = '[';
    for (size_t i = 0; i < count; i++) {
        used += (size_t)snprintf(json + used, ITEM_MAX,
                                 "%s{\"id\":%zu,\"name\":\"c\",\"rom_count\":1,\"is_smart\":false}",
                                 i > 0 ? "," : "", i + 1);
    }
    json[used++] = ']';
    json[used] = '\0';
    return json;
}

/* Serves body (a JSON text of any size) at path. */
static void serve_json(const char *path, const char *body) {
    const size_t size = sizeof JSON_OK + strlen(body);
    char *raw = malloc(size);
    TEST_ASSERT_NOT_NULL(raw);
    snprintf(raw, size, JSON_OK "%s", body);
    serve_raw(path, raw);
    free(raw);
}

static void test_more_collections_than_a_list_keeps_are_refused_whole(void) {
    char *json = many_collections(SKIFF_ROMM_COLLECTIONS_MAX);
    memset(&collections, 0, sizeof collections);
    TEST_PRINTF("%d collections: every one kept", SKIFF_ROMM_COLLECTIONS_MAX);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_collections(json, strlen(json), 0, &collections));
    TEST_ASSERT_EQUAL_size_t(SKIFF_ROMM_COLLECTIONS_MAX, collections.count);

    TEST_PRINTF("the room counts both lists: one smart one more is too many, and nothing is kept");
    serve_json(PATH_COLLECTIONS, json);
    serve_json(PATH_SMART_COLLECTIONS, "[" SMART(1, "s", 1) "]");
    free(json);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_COLLECTIONS_TOO_LARGE, list_collections());
    TEST_ASSERT_EQUAL_size_t(0, collections.count);

    json = many_collections(SKIFF_ROMM_COLLECTIONS_MAX + 1);
    memset(&collections, 0, sizeof collections);
    TEST_PRINTF("one more in one list: refused, never cut");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_COLLECTIONS_TOO_LARGE,
                          skiff_romm_parse_collections(json, strlen(json), 0, &collections));
    TEST_ASSERT_EQUAL_size_t(0, collections.count);
    free(json);
}

/* A 200 response of bytes body bytes ("[]" and blanks), announcing its size or not. */
static void serve_oversized_collections(size_t bytes, int with_length) {
    char header[128];
    const int header_length =
        with_length ? snprintf(header, sizeof header,
                               "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", bytes)
                    : snprintf(header, sizeof header, "HTTP/1.1 200 OK\r\n\r\n");
    char *raw = malloc((size_t)header_length + bytes + 1);
    TEST_ASSERT_NOT_NULL(raw);
    memcpy(raw, header, (size_t)header_length);
    memset(raw + header_length, ' ', bytes);
    raw[header_length] = '[';
    raw[header_length + 1] = ']';
    raw[(size_t)header_length + bytes] = '\0';
    serve_raw(PATH_COLLECTIONS, raw);
    free(raw);
}

static void test_collections_past_the_caps_are_refused_with_their_own_error(void) {
    for (int with_length = 0; with_length <= 1; with_length++) {
        tearDown();
        setUp();
        TEST_PRINTF("a body over SKIFF_ROMM_BODY_MAX, %s Content-Length",
                    with_length ? "with" : "without");
        serve_oversized_collections(SKIFF_ROMM_BODY_MAX + 1, with_length);
        TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_COLLECTIONS_TOO_LARGE, list_collections());
        TEST_ASSERT_EQUAL_size_t(0, collections.count);
    }
    tearDown();
    setUp();
    TEST_PRINTF("exactly the cap is read and parsed");
    serve_oversized_collections(SKIFF_ROMM_BODY_MAX, 0);
    serve_raw(PATH_SMART_COLLECTIONS, JSON_OK "[]");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, list_collections());

    TEST_PRINTF("more values than SKIFF_ROMM_JSON_NODES_MAX: the ROM ids a large shelf sends");
    enum { HEAD_MAX = 128 };
    const size_t values = SKIFF_ROMM_JSON_NODES_MAX;
    char *json = malloc(2 * values + HEAD_MAX);
    TEST_ASSERT_NOT_NULL(json);
    size_t used = (size_t)snprintf(
        json, HEAD_MAX,
        "[{\"id\":1,\"name\":\"c\",\"rom_count\":%zu,\"is_smart\":false,\"rom_ids\":[", values);
    for (size_t i = 0; i < values; i++) {
        json[used++] = '1';
        json[used++] = i + 1 < values ? ',' : ']';
    }
    json[used++] = '}';
    json[used++] = ']';
    json[used] = '\0';
    memset(&collections, 0, sizeof collections);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_COLLECTIONS_TOO_LARGE,
                          skiff_romm_parse_collections(json, used, 0, &collections));
    TEST_PRINTF("the same over the network");
    tearDown();
    setUp();
    serve_json(PATH_COLLECTIONS, json);
    free(json);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_COLLECTIONS_TOO_LARGE, list_collections());

    TEST_PRINTF("a length over the cap given to the parser, and a body that is not JSON");
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_ROMM_COLLECTIONS_TOO_LARGE,
        skiff_romm_parse_collections("[]", SKIFF_ROMM_BODY_MAX + 1, 0, &collections));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_collections("[x]", 3, 0, &collections));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_parse_collections(NULL, 0, 0, &collections));
}

static void test_parsing_collections_appends_and_checks_its_room(void) {
    memset(&collections, 0, sizeof collections);
    static const char regular[] = "[" REGULAR(5, "a", 1) "]";
    static const char smart[] = "[" SMART(5, "b", 2) "]";
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_romm_parse_collections(regular, sizeof regular - 1, 0, &collections));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_parse_collections(smart, sizeof smart - 1, 1, &collections));
    TEST_PRINTF("the same id in both lists: two collections, told apart by their kind");
    TEST_ASSERT_EQUAL_size_t(2, collections.count);
    TEST_ASSERT_FALSE(collections.items[0].smart);
    TEST_ASSERT_TRUE(collections.items[1].smart);
    TEST_PRINTF("a refused list leaves the count as it was");
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_ROMM_BAD_RESPONSE,
        skiff_romm_parse_collections(regular, sizeof regular - 1, 1, &collections));
    TEST_ASSERT_EQUAL_size_t(2, collections.count);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_parse_collections(regular, sizeof regular - 1, 0, NULL));
    collections.count = SKIFF_ROMM_COLLECTIONS_MAX + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_parse_collections(
                                                     regular, sizeof regular - 1, 0, &collections));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_list_collections(&client, NULL));
    skiff_romm_client empty;
    memset(&empty, 0, sizeof empty);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_list_collections(&empty, &collections));
    TEST_ASSERT_EQUAL_size_t(0, collections.count);
    TEST_ASSERT_EQUAL_size_t(0, fake.request_count);
}

static void test_a_collections_games_list_with_its_filter(void) {
    const skiff_romm_list_query shelf = {
        .platform_id = PSP_PLATFORM_ID, .filter = SKIFF_ROMM_LIST_COLLECTION, .collection_id = 5};
    const skiff_romm_list_query smart = {.platform_id = PSP_PLATFORM_ID,
                                         .filter = SKIFF_ROMM_LIST_SMART_COLLECTION,
                                         .collection_id = 2,
                                         .with_files = 1};
    const char *empty = JSON_OK "{\"items\":[],\"total\":0,\"limit\":1,\"offset\":0}";
    serve_raw(PAGE_PATH(0) "&collection_id=5", empty);
    serve_raw(PAGE_PATH(0) "&smart_collection_id=2&with_files=true", empty);
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &shelf, 0, 1, &page));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_list_roms(&client, &smart, 0, 1, &page));
    TEST_ASSERT_EQUAL_STRING(PAGE_PATH(0) "&collection_id=5", fake.log[0].url + strlen(BASE_URL));
    TEST_ASSERT_EQUAL_STRING(PAGE_PATH(0) "&smart_collection_id=2&with_files=true",
                             fake.log[1].url + strlen(BASE_URL));
    TEST_PRINTF("the largest ids fit the request");
    const skiff_romm_list_query largest = {.platform_id = UINT64_MAX,
                                           .filter = SKIFF_ROMM_LIST_SMART_COLLECTION,
                                           .collection_id = UINT64_MAX,
                                           .with_files = 1};
    (void)skiff_romm_list_roms(&client, &largest, UINT64_MAX, 1, &page);
    TEST_PRINTF("%s", fake.log[2].url);
    TEST_ASSERT_NOT_NULL(
        strstr(fake.log[2].url, "&smart_collection_id=18446744073709551615&with_files=true"));
    TEST_PRINTF("a collection filter without a collection is refused");
    const skiff_romm_list_query no_collection = {.platform_id = PSP_PLATFORM_ID,
                                                 .filter = SKIFF_ROMM_LIST_COLLECTION};
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_list_roms(&client, &no_collection, 0, 1, &page));
    TEST_ASSERT_EQUAL_size_t(3, fake.request_count);
}

/* ---- One ROM ---- */

static void test_a_rom_comes_with_its_files(void) {
    serve_fixture("/api/roms/2", "romm/rom-extra.http");
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, EXTRA_ROM_ID, &rom));
    TEST_PRINTF("ROM %llu: %zu file(s), first '%s' %llu bytes CRC-32 %lx",
                (unsigned long long)rom.summary.id, rom.file_count, rom.files[0].file_name,
                (unsigned long long)rom.files[0].size, (unsigned long)rom.files[0].crc32);
    TEST_ASSERT_EQUAL_size_t(1, rom.file_count);
    TEST_ASSERT_EQUAL_STRING(EXTRA_NAME, rom.files[0].file_name);
    TEST_ASSERT_EQUAL_UINT64(1536, rom.files[0].size);
    TEST_ASSERT_TRUE(rom.files[0].has_crc32);
    TEST_ASSERT_EQUAL_HEX32(EXTRA_CRC32, rom.files[0].crc32);
    TEST_PRINTF("its summary carries the only file too, as a list with files gives it");
    TEST_ASSERT_TRUE(rom.summary.has_file);
    TEST_ASSERT_EQUAL_STRING(EXTRA_NAME, rom.summary.file.file_name);
    TEST_ASSERT_EQUAL_UINT64(1536, rom.summary.file.size);
    TEST_ASSERT_EQUAL_STRING("/api/roms/2", fake.log[0].url + strlen(BASE_URL));
}

static void test_another_rom_under_the_id_is_refused(void) {
    serve_fixture("/api/roms/2", "romm/rom.http");
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                          skiff_romm_get_rom(&client, EXTRA_ROM_ID, &rom));
    TEST_ASSERT_EQUAL_size_t(0, rom.file_count);
}

static void test_a_rom_with_many_files_counts_them_all(void) {
    char json[MANY_FILES_MAX] =
        "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Folder\",\"fs_size_bytes\":20,"
        "\"has_multiple_files\":true,\"files\":[";
    const size_t files = SKIFF_ROMM_FILES_MAX + 4;
    for (size_t i = 0; i < files; i++) {
        char file[96];
        snprintf(file, sizeof file,
                 "%s{\"rom_id\":3,\"file_name\":\"part%zu.bin\",\"file_size_bytes\":1}",
                 i == 0 ? "" : ",", i);
        const size_t used = strlen(json);
        TEST_ASSERT_LESS_THAN_size_t(sizeof json - 4, used + strlen(file));
        memcpy(json + used, file, strlen(file) + 1);
    }
    memcpy(json + strlen(json), "]}", 3);
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(json, strlen(json), &rom));
    TEST_ASSERT_EQUAL_size_t(files, rom.file_count);
    TEST_ASSERT_EQUAL_size_t(SKIFF_ROMM_FILES_MAX, rom.stored_count);
    TEST_ASSERT_TRUE(rom.summary.multiple_files);
    TEST_ASSERT_FALSE(rom.summary.has_file);
    char last[32];
    snprintf(last, sizeof last, "part%d.bin", SKIFF_ROMM_FILES_MAX - 1);
    TEST_ASSERT_EQUAL_STRING(last, rom.files[SKIFF_ROMM_FILES_MAX - 1].file_name);
    TEST_PRINTF("a file without an id Skiff can read keeps 0, which RomM gives no file");
    TEST_ASSERT_EQUAL_UINT64(0, rom.files[0].id);
    TEST_ASSERT_FALSE(rom.files[0].has_crc32);
}

#define ROM_HEAD "{\"id\":3,\"platform_id\":1,\"fs_name\":\"a.iso\",\"fs_size_bytes\":1"

static void test_a_rom_without_files_or_with_a_broken_file_is_refused(void) {
    static const char *const BROKEN[] = {
        ROM_HEAD "}",
        ROM_HEAD ",\"files\":[{\"rom_id\":3,\"file_name\":\"\",\"file_size_bytes\":1}]}",
        ROM_HEAD ",\"files\":[{\"rom_id\":3,\"file_name\":\"a\"}]}",
    };
    for (size_t i = 0; i < sizeof BROKEN / sizeof BROKEN[0]; i++) {
        skiff_romm_rom rom;
        TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE,
                              skiff_romm_parse_rom(BROKEN[i], strlen(BROKEN[i]), &rom));
    }
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_BAD_RESPONSE, skiff_romm_parse_rom_page(NULL, 0, &page));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_parse_rom_page("{}", 2, NULL));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_parse_rom("{}", 2, NULL));
}

/* ---- Download URLs ---- */

typedef struct url_case {
    const char *file_name;
    const char *expected_tail;
} url_case;

/* A file whose name RomM serves it under, as skiff_romm_get_rom() fills it. */
static skiff_romm_file file_named(const char *name) {
    skiff_romm_file file;
    memset(&file, 0, sizeof file);
    snprintf(file.file_name, sizeof file.file_name, "%s", name);
    return file;
}

static void test_download_urls_encode_every_reserved_byte(void) {
    static const url_case CASES[] = {
        {PAYLOAD_NAME, "Skiff%20Test%20Payload.iso"},
        {EXTRA_NAME, "Skiff%20Extra%20%232%20%28Caf%C3%A9%20%26%20Co%2B%29.iso"},
        {"a/b?c=d", "a%2Fb%3Fc%3Dd"},
        {"..", ".."},
        {"AZaz09-._~", "AZaz09-._~"},
        {"100%", "100%25"},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char url[SKIFF_ROMM_CONTENT_URL_MAX];
        char expected[SKIFF_ROMM_CONTENT_URL_MAX];
        snprintf(expected, sizeof expected, BASE_URL "/api/roms/7/content/%s",
                 CASES[i].expected_tail);
        const skiff_romm_file file = file_named(CASES[i].file_name);
        TEST_ASSERT_EQUAL_INT(
            SKIFF_OK,
            skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
        TEST_PRINTF("'%s' -> %s", CASES[i].file_name, url);
        TEST_ASSERT_EQUAL_STRING(expected, url);
    }
}

static void test_a_download_url_that_does_not_fit_is_refused(void) {
    const char *expected = BASE_URL "/api/roms/7/content/a%20b";
    const skiff_romm_file file = file_named("a b");
    char url[64];
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_BUFFER_TOO_SMALL,
        skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_STORED, url, strlen(expected)));
    TEST_ASSERT_EQUAL_STRING("", url);
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_BUFFER_TOO_SMALL,
        skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_STORED, url, 8));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_STORED, url,
                                                 strlen(expected) + 1));
    TEST_ASSERT_EQUAL_STRING(expected, url);
    const skiff_romm_file unnamed = file_named("");
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_content_url(&client, 7, &unnamed, SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_content_url(NULL, 7, &file, SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_content_url(&client, 7, NULL, SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
}

static void test_a_file_of_several_is_named_by_its_id_after_the_format(void) {
    skiff_romm_file sheet = file_named("Game (USA).cue");
    sheet.id = 48;
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_member_url(&client, 7, &sheet, SKIFF_ROMM_FORMAT_PBP,
                                                          url, sizeof url));
    TEST_PRINTF("%s", url);
    static const char EXPECTED[] =
        BASE_URL "/api/roms/7/content/Game%20%28USA%29.cue?format=pbp&file_ids=48";
    TEST_ASSERT_EQUAL_STRING(EXPECTED, url);
    TEST_PRINTF("the ROM's only file is asked for without one");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_content_url(&client, 7, &sheet,
                                                           SKIFF_ROMM_FORMAT_PBP, url, sizeof url));
    TEST_ASSERT_EQUAL_STRING(BASE_URL "/api/roms/7/content/Game%20%28USA%29.cue?format=pbp", url);
    TEST_PRINTF("the largest id fits");
    sheet.id = UINT64_MAX;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_member_url(&client, 7, &sheet, SKIFF_ROMM_FORMAT_PBP,
                                                          url, sizeof url));
    TEST_ASSERT_NOT_NULL(strstr(url, "&file_ids=18446744073709551615"));
    TEST_PRINTF("a buffer one byte short, the stored file, no id, NULL");
    sheet.id = 48;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_BUFFER_TOO_SMALL,
        skiff_romm_member_url(&client, 7, &sheet, SKIFF_ROMM_FORMAT_PBP, url, sizeof EXPECTED - 1));
    TEST_ASSERT_EQUAL_STRING("", url);
    memcpy(url, "untouched", sizeof "untouched");
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_member_url(&client, 7, &sheet, SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
    TEST_ASSERT_EQUAL_STRING("", url);
    sheet.id = 0;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_member_url(&client, 7, &sheet, SKIFF_ROMM_FORMAT_PBP, url, sizeof url));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_member_url(&client, 7, NULL, SKIFF_ROMM_FORMAT_PBP, url, sizeof url));
}

static void test_a_roms_files_keep_their_ids(void) {
    static const char JSON[] =
        "{\"id\":3,\"platform_id\":7,\"fs_name\":\"Game\",\"fs_size_bytes\":700,"
        "\"has_multiple_files\":true,\"files\":["
        "{\"id\":46,\"rom_id\":3,\"file_name\":\"Game (Track 1).bin\",\"file_size_bytes\":600},"
        "{\"id\":-1,\"rom_id\":3,\"file_name\":\"Game (Track 2).bin\",\"file_size_bytes\":99},"
        "{\"id\":48,\"rom_id\":3,\"file_name\":\"Game.cue\",\"file_size_bytes\":1}]}";
    static skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(JSON, sizeof JSON - 1, &rom));
    TEST_ASSERT_EQUAL_size_t(3, rom.stored_count);
    TEST_ASSERT_EQUAL_UINT64(46, rom.files[0].id);
    TEST_PRINTF("an id Skiff cannot read is none: the file is still listed");
    TEST_ASSERT_EQUAL_UINT64(0, rom.files[1].id);
    TEST_ASSERT_EQUAL_STRING("Game (Track 2).bin", rom.files[1].file_name);
    TEST_ASSERT_EQUAL_UINT64(48, rom.files[2].id);
    TEST_ASSERT_EQUAL_STRING("Game.cue", rom.files[2].file_name);
}

static void test_a_file_that_is_not_downloadable_gets_no_url(void) {
    static const skiff_romm_name_status UNUSABLE[] = {SKIFF_ROMM_NAME_CONTROL_CHAR,
                                                      SKIFF_ROMM_NAME_TOO_LONG};
    for (size_t i = 0; i < sizeof UNUSABLE / sizeof UNUSABLE[0]; i++) {
        skiff_romm_file file = file_named("a?.iso");
        file.name_status = UNUSABLE[i];
        char url[SKIFF_ROMM_CONTENT_URL_MAX] = "untouched";
        TEST_ASSERT_EQUAL_INT(
            SKIFF_ERR_INVALID_ARG,
            skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_STORED, url, sizeof url));
        TEST_ASSERT_EQUAL_STRING("", url);
    }
}

static void test_the_longest_file_name_fits_the_content_url_buffer(void) {
    char long_base[SKIFF_CONFIG_URL_MAX];
    memset(long_base, 'h', sizeof long_base - 1);
    memcpy(long_base, "https://", 8);
    long_base[sizeof long_base - 1] = '\0';
    skiff_romm_client wide;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_client_init(&wide, &fake.base, long_base, NULL));
    skiff_romm_file file = file_named("");
    memset(file.file_name, '#', sizeof file.file_name - 1);
    file.file_name[sizeof file.file_name - 1] = '\0';
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_content_url(&wide, UINT64_MAX, &file, SKIFF_ROMM_FORMAT_STORED,
                                                 url, sizeof url));
}

/* ---- Covers ---- */

#define COVER_PREFIX SKIFF_ROMM_COVER_PREFIX
/* What RomM gives for an uploaded cover: a path on the server with a raw space in its "?ts="
 * (tests/integration/seed.py uploads synthetic artwork for the recorded payload ROM). */
#define COVER_PATH COVER_PREFIX "roms/1/2/cover/small.png?ts=2026-10-09 23:02:27"

/* A ROM's details JSON whose path_cover_small is cover_json, a JSON value or NULL for none. */
static void rom_with_cover(const char *cover_json, char *json, size_t json_size) {
    snprintf(
        json, json_size,
        ROM_HEAD "%s%s,\"files\":[{\"rom_id\":3,\"file_name\":\"a.iso\","
                 "\"file_size_bytes\":1}]}",
        cover_json == NULL ? "" : ",\"path_cover_small\":", cover_json == NULL ? "" : cover_json);
}

static void test_a_rom_names_its_small_cover(void) {
    serve_fixture("/api/roms/1", "romm/rom.http");
    serve_fixture("/api/roms/2", "romm/rom-extra.http");
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, PAYLOAD_ROM_ID, &rom));
    TEST_PRINTF("ROM 1 cover '%s'", rom.cover_path);
    TEST_ASSERT_EQUAL_STRING_LEN(COVER_PREFIX "roms/1/1/cover/small.png?ts=", rom.cover_path,
                                 strlen(COVER_PREFIX "roms/1/1/cover/small.png?ts="));
    TEST_ASSERT_NOT_NULL(strchr(rom.cover_path, ' '));
    TEST_PRINTF("the extra ROM has none");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, EXTRA_ROM_ID, &rom));
    TEST_ASSERT_EQUAL_STRING("", rom.cover_path);
}

static void test_a_cover_path_skiff_would_not_request_is_no_cover(void) {
    char too_long[SKIFF_ROMM_COVER_PATH_MAX + 8] = "\"" COVER_PREFIX;
    const size_t start = strlen(too_long);
    memset(too_long + start, 'a', SKIFF_ROMM_COVER_PATH_MAX - start + 1);
    memcpy(too_long + SKIFF_ROMM_COVER_PATH_MAX + 1, "\"", 2);
    const char *const NONE[] = {
        NULL,
        "null",
        "\"\"",
        "42",
        "[\"" COVER_PREFIX "x.png\"]",
        "\"https://example.invalid/" COVER_PREFIX "x.png\"",
        "\"//example.invalid" COVER_PREFIX "x.png\"",
        "\"/api/roms/1/content/a.iso\"",
        "\"/assets/romm/resources\"",
        "\"" COVER_PREFIX "\"",
        "\"" COVER_PREFIX "../../api/roms\"",
        "\"" COVER_PREFIX "roms/..\"",
        "\"" COVER_PREFIX "roms/./1/small.png\"",
        "\"" COVER_PREFIX "a#/../../api/heartbeat\"",
        "\"" COVER_PREFIX "a#b/..\"",
        "\"" COVER_PREFIX "roms\\\\1\\\\small.png\"",
        "\"" COVER_PREFIX "small.png\\u0007\"",
        "\"" COVER_PREFIX "small.png?ts=\\u009b\"",
        too_long,
    };
    for (size_t i = 0; i < sizeof NONE / sizeof NONE[0]; i++) {
        char json[RAW_MAX];
        rom_with_cover(NONE[i], json, sizeof json);
        skiff_romm_rom rom;
        memset(&rom, 'x', sizeof rom);
        TEST_PRINTF("cover %s", NONE[i] == NULL ? "(absent)" : NONE[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(json, strlen(json), &rom));
        TEST_ASSERT_EQUAL_STRING("", rom.cover_path);
        TEST_ASSERT_EQUAL_size_t(1, rom.file_count);
    }
}

static void test_a_cover_path_keeps_dots_that_climb_nowhere(void) {
    const char *const KEPT[] = {
        COVER_PATH,
        COVER_PREFIX "roms/1/2/cover/small.png?ts=a/../b",
        COVER_PREFIX "roms/1/2/cover/...png",
        COVER_PREFIX "roms/1/2/cover/.hidden.png",
    };
    for (size_t i = 0; i < sizeof KEPT / sizeof KEPT[0]; i++) {
        char cover_json[SKIFF_ROMM_COVER_PATH_MAX + 2];
        snprintf(cover_json, sizeof cover_json, "\"%s\"", KEPT[i]);
        char json[RAW_MAX];
        rom_with_cover(cover_json, json, sizeof json);
        skiff_romm_rom rom;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_parse_rom(json, strlen(json), &rom));
        TEST_PRINTF("kept '%s'", rom.cover_path);
        TEST_ASSERT_EQUAL_STRING(KEPT[i], rom.cover_path);
    }
}

typedef struct cover_url_case {
    const char *path;
    const char *expected_tail;
} cover_url_case;

static void test_cover_urls_encode_what_a_request_line_cannot_carry(void) {
    static const cover_url_case CASES[] = {
        {COVER_PATH, COVER_PREFIX "roms/1/2/cover/small.png?ts=2026-10-09%2023:02:27"},
        {COVER_PREFIX "a.png?ts=2026-10-09 23:02:27+00:00&v=1",
         COVER_PREFIX "a.png?ts=2026-10-09%2023:02:27%2B00:00&v=1"},
        {COVER_PREFIX "Caf\xC3\xA9 #1 100%.png", COVER_PREFIX "Caf%C3%A9%20%231%20100%25.png"},
        {COVER_PREFIX "AZaz09-._~/?=&:", COVER_PREFIX "AZaz09-._~/?=&:"},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char url[SKIFF_ROMM_COVER_URL_MAX];
        TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                              skiff_romm_cover_url(&client, CASES[i].path, url, sizeof url));
        TEST_PRINTF("'%s' -> %s", CASES[i].path, url);
        TEST_ASSERT_EQUAL_STRING_LEN(BASE_URL, url, strlen(BASE_URL));
        TEST_ASSERT_EQUAL_STRING(CASES[i].expected_tail, url + strlen(BASE_URL));
    }
}

static void test_a_cover_url_is_refused_when_it_would_lead_elsewhere_or_not_fit(void) {
    static const char *const REFUSED[] = {
        "",
        "/api/heartbeat",
        "//example.invalid" COVER_PREFIX "a.png",
        COVER_PREFIX "../api/heartbeat",
        COVER_PREFIX "a#/../../api/heartbeat",
        COVER_PREFIX "a\\b.png",
        COVER_PREFIX "a\x01.png",
    };
    char url[SKIFF_ROMM_COVER_URL_MAX];
    for (size_t i = 0; i < sizeof REFUSED / sizeof REFUSED[0]; i++) {
        snprintf(url, sizeof url, "untouched");
        TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                              skiff_romm_cover_url(&client, REFUSED[i], url, sizeof url));
        TEST_ASSERT_EQUAL_STRING("", url);
    }
    const char *expected = BASE_URL COVER_PREFIX "a%20b.png";
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_BUFFER_TOO_SMALL,
        skiff_romm_cover_url(&client, COVER_PREFIX "a b.png", url, strlen(expected)));
    TEST_ASSERT_EQUAL_STRING("", url);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_BUFFER_TOO_SMALL,
                          skiff_romm_cover_url(&client, COVER_PREFIX "a b.png", url, 4));
    TEST_ASSERT_EQUAL_STRING("", url);
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_romm_cover_url(&client, COVER_PREFIX "a b.png", url, strlen(expected) + 1));
    TEST_ASSERT_EQUAL_STRING(expected, url);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_cover_url(NULL, COVER_PATH, url, sizeof url));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_cover_url(&client, NULL, url, sizeof url));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_cover_url(&client, COVER_PATH, NULL, sizeof url));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_cover_url(&client, COVER_PATH, url, 0));
}

static void test_the_longest_cover_path_fits_the_cover_url_buffer(void) {
    char long_base[SKIFF_CONFIG_URL_MAX];
    memset(long_base, 'h', sizeof long_base - 1);
    memcpy(long_base, "https://", 8);
    long_base[sizeof long_base - 1] = '\0';
    skiff_romm_client wide;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_client_init(&wide, &fake.base, long_base, NULL));
    char path[SKIFF_ROMM_COVER_PATH_MAX];
    memset(path, ' ', sizeof path - 1);
    memcpy(path, COVER_PREFIX, strlen(COVER_PREFIX));
    path[sizeof path - 1] = '\0';
    char url[SKIFF_ROMM_COVER_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_cover_url(&wide, path, url, sizeof url));
    TEST_PRINTF("longest cover URL: %zu of %d bytes", strlen(url) + 1, SKIFF_ROMM_COVER_URL_MAX);
}

static void test_a_cover_is_fetched_without_the_token(void) {
    static const char raw[] = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n\r\n\x89PNG-bytes";
    TEST_ASSERT_NOT_NULL(fake_transport_add_raw(
        &fake, COVER_PREFIX "roms/1/2/cover/small.png?ts=2026-10-09%2023:02:27", raw,
        sizeof raw - 1));
    unsigned char *bytes = NULL;
    size_t size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_cover(&client, COVER_PATH, &bytes, &size));
    TEST_PRINTF("GET %s: %zu bytes, headers '%s'", fake.log[0].url, size, fake.log[0].headers);
    TEST_ASSERT_EQUAL_size_t(10, size);
    TEST_ASSERT_EQUAL_MEMORY("\x89PNG-bytes", bytes, size);
    TEST_ASSERT_NULL(strstr(fake.log[0].headers, "Authorization"));
    free(bytes);
}

static void test_a_cover_that_is_missing_empty_or_too_large_is_refused(void) {
    static const char missing[] = "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n<html>";
    static const char empty[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    static const char large[] = "HTTP/1.1 200 OK\r\nContent-Length: 600000\r\n\r\nxxxx";
    const struct {
        const char *raw;
        size_t size;
        skiff_err expected;
    } CASES[] = {
        {missing, sizeof missing - 1, SKIFF_ERR_ROMM_NOT_FOUND},
        {empty, sizeof empty - 1, SKIFF_ERR_ROMM_COVER_DAMAGED},
        {large, sizeof large - 1, SKIFF_ERR_ROMM_BAD_RESPONSE},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char path[64];
        snprintf(path, sizeof path, COVER_PREFIX "case%zu.png", i);
        TEST_ASSERT_NOT_NULL(fake_transport_add_raw(&fake, path, CASES[i].raw, CASES[i].size));
        unsigned char *bytes = (unsigned char *)"untouched";
        size_t size = 99;
        const skiff_err err = skiff_romm_get_cover(&client, path, &bytes, &size);
        TEST_PRINTF("case %zu -> %s", i, skiff_err_name(err));
        TEST_ASSERT_EQUAL_INT(CASES[i].expected, err);
        TEST_ASSERT_NULL(bytes);
        TEST_ASSERT_EQUAL_size_t(0, size);
    }
    unsigned char *bytes = NULL;
    size_t size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_get_cover(&client, "/api/heartbeat", &bytes, &size));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_get_cover(NULL, COVER_PATH, &bytes, &size));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_get_cover(&client, NULL, &bytes, &size));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_get_cover(&client, COVER_PATH, NULL, &size));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_get_cover(&client, COVER_PATH, &bytes, NULL));
}

/* ---- The client ---- */

static void test_the_client_checks_its_settings(void) {
    skiff_romm_client other;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_CONFIG_INVALID_VALUE,
                          skiff_romm_client_init(&other, &fake.base, "romm.test", TOKEN));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_client_init(&other, &fake.base, BASE_URL, "rmm with space"));
    TEST_ASSERT_EQUAL_STRING("", other.authorization);
    char long_token[SKIFF_CONFIG_TOKEN_MAX + 1];
    memset(long_token, 't', sizeof long_token - 1);
    long_token[sizeof long_token - 1] = '\0';
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_client_init(&other, &fake.base, BASE_URL, long_token));
    long_token[sizeof long_token - 2] = '\0';
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_client_init(&other, &fake.base, BASE_URL, long_token));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_client_init(&other, NULL, BASE_URL, TOKEN));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_client_init(NULL, &fake.base, BASE_URL, TOKEN));
    TEST_PRINTF("trailing slashes are dropped, so paths never start with '//'");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_romm_client_init(&other, &fake.base, BASE_URL "/romm//", NULL));
    TEST_ASSERT_EQUAL_STRING(BASE_URL "/romm", other.base_url);
    skiff_http_header header;
    TEST_ASSERT_EQUAL_size_t(0, skiff_romm_auth_header(&other, &header));
}

static void test_the_token_header_is_offered_and_wiped(void) {
    skiff_http_header header;
    TEST_ASSERT_EQUAL_size_t(1, skiff_romm_auth_header(&client, &header));
    TEST_ASSERT_EQUAL_STRING("Authorization", header.name);
    TEST_ASSERT_EQUAL_STRING("Bearer " TOKEN, header.value);
    TEST_ASSERT_TRUE(skiff_http_headers_valid(&header, 1));
    skiff_romm_client_clear(&client);
    for (size_t i = 0; i < sizeof client.authorization; i++) {
        TEST_ASSERT_EQUAL_CHAR('\0', client.authorization[i]);
    }
    TEST_ASSERT_EQUAL_size_t(0, skiff_romm_auth_header(&client, &header));
    skiff_romm_client_clear(NULL);
}

static void test_requests_refuse_bad_arguments(void) {
    skiff_romm_server server;
    skiff_romm_platform platform;
    skiff_romm_rom rom;
    skiff_romm_client empty;
    memset(&empty, 0, sizeof empty);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_heartbeat(&empty, &server));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_heartbeat(&client, NULL));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_find_platform(&client, "", &platform));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_find_platform(&client, "psp", NULL));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_get_rom(NULL, 1, &rom));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_romm_list_roms(&client, &ALL_ROMS, 0, 1, NULL));
    skiff_romm_rom_page page;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_romm_list_roms(&client, NULL, 0, 1, &page));
    TEST_ASSERT_EQUAL_size_t(0, fake.request_count);
}

/* ---- A ROM's description and facts ---- */

#define METADATA_ROM_HEAD                                                                          \
    "{\"id\":7,\"platform_id\":1,\"name\":\"Example Quest\",\"fs_name\":\"Example Quest.iso\","    \
    "\"fs_size_bytes\":4,\"files\":[{\"rom_id\":7,\"file_name\":\"Example Quest.iso\","            \
    "\"file_size_bytes\":4}]"
#define METADATA_JSON_MAX (16 * SKIFF_ROMM_DESCRIPTION_MAX)

/* A ROM's details with fields (JSON members, "" for none) after its names and files: it must
 * parse whatever its metadata holds, with its files and names as they were. */
static void parse_with_metadata(const char *fields, skiff_romm_rom *rom) {
    static char json[METADATA_JSON_MAX];
    const int written = snprintf(json, sizeof json, METADATA_ROM_HEAD "%s%s}",
                                 fields[0] != '\0' ? "," : "", fields);
    TEST_ASSERT_TRUE_MESSAGE(written > 0 && (size_t)written < sizeof json, "test JSON too long");
    const skiff_err err = skiff_romm_parse_rom(json, (size_t)written, rom);
    if (err != SKIFF_OK) {
        TEST_PRINTF("refused (%d): %s", (int)err, json);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(SKIFF_OK, err, "metadata must never refuse a ROM");
    TEST_ASSERT_EQUAL_UINT64(7, rom->summary.id);
    TEST_ASSERT_EQUAL_STRING("Example Quest", rom->summary.name);
    TEST_ASSERT_EQUAL_size_t(1, rom->stored_count);
    TEST_ASSERT_EQUAL_STRING("Example Quest.iso", rom->files[0].file_name);
}

/* The description a summary (a JSON value) becomes. */
static const char *description_of(const char *summary_json) {
    static skiff_romm_rom rom;
    static char fields[METADATA_JSON_MAX];
    snprintf(fields, sizeof fields, "\"summary\":%s", summary_json);
    parse_with_metadata(fields, &rom);
    return rom.metadata.description;
}

static void print_metadata(const skiff_romm_rom_metadata *m) {
    TEST_PRINTF("year %d, rating %u, players '%s', %zu genre(s) '%s' '%s'", m->release_year,
                m->rating, m->players, m->genre_count, m->genre_count > 0 ? m->genres[0] : "",
                m->genre_count > 1 ? m->genres[1] : "");
    TEST_PRINTF("developer '%s', publisher '%s', %zu region(s), %zu language(s)", m->developer,
                m->publisher, m->region_count, m->language_count);
    TEST_PRINTF("description (%zu bytes): '%s'", strlen(m->description), m->description);
}

static void test_a_rom_reads_its_description_and_facts(void) {
    skiff_romm_rom rom;
    parse_with_metadata(
        "\"summary\":\"A young pilot must defend the colony.\\n\\nWaves of ships \\u2014 and a "
        "\\u201ctruth\\u201d \\u2026\",\"regions\":[\"USA\",\"Europe\"],\"languages\":["
        "\"English\",\"Spanish\"],\"metadatum\":{\"rom_id\":7,\"genres\":[\"Action\","
        "\"Role-playing (RPG)\",\"Shooter\"],\"franchises\":[],\"collections\":[],\"companies\":["
        "\"Pub Co.\",\"Studio X\"],\"publishers\":[\"Pub Co.\"],\"developers\":[\"Studio X\"],"
        "\"game_modes\":[],\"age_ratings\":[],\"player_count\":\"1-2\",\"first_release_date\":"
        "852076800000,\"average_rating\":82.4}",
        &rom);
    const skiff_romm_rom_metadata *m = &rom.metadata;
    print_metadata(m);
    TEST_ASSERT_EQUAL_STRING("A young pilot must defend the colony.\n\n"
                             "Waves of ships - and a \"truth\" ...",
                             m->description);
    TEST_ASSERT_EQUAL_INT(1997, m->release_year);
    TEST_ASSERT_EQUAL_UINT(82, m->rating);
    TEST_ASSERT_EQUAL_STRING("1-2", m->players);
    TEST_ASSERT_EQUAL_size_t(SKIFF_ROMM_GENRES_MAX, m->genre_count);
    TEST_ASSERT_EQUAL_STRING("Action", m->genres[0]);
    TEST_ASSERT_EQUAL_STRING("Role-playing (RPG)", m->genres[1]);
    TEST_ASSERT_EQUAL_STRING("Studio X", m->developer);
    TEST_ASSERT_EQUAL_STRING("Pub Co.", m->publisher);
    TEST_ASSERT_EQUAL_size_t(2, m->region_count);
    TEST_ASSERT_EQUAL_STRING("USA", m->regions[0]);
    TEST_ASSERT_EQUAL_STRING("Europe", m->regions[1]);
    TEST_ASSERT_EQUAL_size_t(2, m->language_count);
    TEST_ASSERT_EQUAL_STRING("English", m->languages[0]);
    TEST_ASSERT_EQUAL_STRING("Spanish", m->languages[1]);
}

/* ---- Formats RomM converts downloads into ---- */

static void test_format_names_are_the_ones_romm_knows(void) {
    TEST_ASSERT_NULL(skiff_romm_format_name(SKIFF_ROMM_FORMAT_STORED));
    TEST_ASSERT_EQUAL_STRING("iso", skiff_romm_format_name(SKIFF_ROMM_FORMAT_ISO));
    TEST_ASSERT_EQUAL_STRING("cso", skiff_romm_format_name(SKIFF_ROMM_FORMAT_CSO));
    TEST_ASSERT_EQUAL_STRING("zso", skiff_romm_format_name(SKIFF_ROMM_FORMAT_ZSO));
    TEST_ASSERT_EQUAL_STRING("pbp", skiff_romm_format_name(SKIFF_ROMM_FORMAT_PBP));
    TEST_ASSERT_NULL(skiff_romm_format_name(SKIFF_ROMM_FORMAT_COUNT));
}

static void test_a_recorded_chd_is_offered_as_iso_cso_and_zso(void) {
    serve_fixture("/api/roms/5", "romm/rom-convert.http");
    skiff_romm_rom rom;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, 5, &rom));
    TEST_PRINTF("%s: download formats 0x%x", rom.files[0].file_name, rom.download_formats);
    TEST_ASSERT_EQUAL_STRING("Skiff Convert Disc.chd", rom.files[0].file_name);
    TEST_ASSERT_TRUE(skiff_romm_rom_offers(&rom, SKIFF_ROMM_FORMAT_ISO));
    TEST_ASSERT_TRUE(skiff_romm_rom_offers(&rom, SKIFF_ROMM_FORMAT_CSO));
    TEST_ASSERT_TRUE(skiff_romm_rom_offers(&rom, SKIFF_ROMM_FORMAT_ZSO));
    TEST_ASSERT_FALSE(skiff_romm_rom_offers(&rom, SKIFF_ROMM_FORMAT_STORED));
    TEST_ASSERT_FALSE(skiff_romm_rom_offers(&rom, SKIFF_ROMM_FORMAT_COUNT));
    TEST_ASSERT_FALSE(skiff_romm_rom_offers(NULL, SKIFF_ROMM_FORMAT_CSO));
    TEST_PRINTF("RomM without conversion offers nothing");
    serve_fixture("/api/roms/1", "romm/rom.http");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, PAYLOAD_ROM_ID, &rom));
    TEST_ASSERT_EQUAL_UINT(0, rom.download_formats);
}

/* download_formats is a hint for the details screen: anything odd in it leaves it empty or keeps
 * only the names Skiff requests, and never refuses the ROM. */
static void test_download_formats_never_refuse_a_rom(void) {
    static const struct {
        const char *field;
        unsigned expected;
    } CASES[] = {
        {"", 0},
        {",\"download_formats\":[]", 0},
        {",\"download_formats\":[\"cso\",\"rvz\",\"chd\"]", 1U << SKIFF_ROMM_FORMAT_CSO},
        {",\"download_formats\":[\"zso\",\"zso\"]", 1U << SKIFF_ROMM_FORMAT_ZSO},
        {",\"download_formats\":[\"CSO\"]", 0},
        {",\"download_formats\":[\"cso\",1]", 0},
        {",\"download_formats\":\"cso\"", 0},
        {",\"download_formats\":{\"cso\":\"cso\"}", 0},
        {",\"download_formats\":null", 0},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        char rom_json[RAW_MAX];
        snprintf(rom_json, sizeof rom_json,
                 "{\"id\":3,\"platform_id\":1,\"fs_name\":\"Game.chd\",\"fs_size_bytes\":1,"
                 "\"files\":[{\"rom_id\":3,\"file_name\":\"Game.chd\",\"file_size_bytes\":1}]%s}",
                 CASES[i].field);
        skiff_romm_rom rom;
        const skiff_err err = skiff_romm_parse_rom(rom_json, strlen(rom_json), &rom);
        TEST_PRINTF("'%s' -> %s, formats 0x%x", CASES[i].field, skiff_err_name(err),
                    rom.download_formats);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, err);
        TEST_ASSERT_EQUAL_UINT(CASES[i].expected, rom.download_formats);
    }
}

static void test_a_download_url_asks_for_a_format(void) {
    const skiff_romm_file file = file_named("Game (EU).chd");
    char url[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_CSO,
                                                           url, sizeof url));
    TEST_PRINTF("%s", url);
    TEST_ASSERT_EQUAL_STRING(BASE_URL "/api/roms/7/content/Game%20%28EU%29.chd?format=cso", url);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_ISO,
                                                           url, sizeof url));
    TEST_ASSERT_EQUAL_STRING(BASE_URL "/api/roms/7/content/Game%20%28EU%29.chd?format=iso", url);

    TEST_PRINTF("the query must fit too, or there is no URL");
    const char *expected = BASE_URL "/api/roms/7/content/Game%20%28EU%29.chd?format=zso";
    char small[SKIFF_ROMM_CONTENT_URL_MAX];
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_BUFFER_TOO_SMALL,
        skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_ZSO, small, strlen(expected)));
    TEST_ASSERT_EQUAL_STRING("", small);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_ZSO,
                                                           small, strlen(expected) + 1));
    TEST_ASSERT_EQUAL_STRING(expected, small);

    TEST_PRINTF("a format Skiff does not know is refused");
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_romm_content_url(&client, 7, &file, SKIFF_ROMM_FORMAT_COUNT, url, sizeof url));
    TEST_ASSERT_EQUAL_STRING("", url);
}

static void test_the_recorded_roms_carry_the_seeds_metadata_or_none(void) {
    serve_fixture("/api/roms/1", "romm/rom.http");
    serve_fixture("/api/roms/2", "romm/rom-extra.http");
    skiff_romm_rom rom;
    const skiff_romm_rom_metadata *m = &rom.metadata;
    TEST_PRINTF("the payload: the description and facts tests/integration/seed.py entered, sent "
                "with raw UTF-8 punctuation");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, PAYLOAD_ROM_ID, &rom));
    print_metadata(m);
    TEST_ASSERT_EQUAL_STRING_LEN("Skiff Test Payload is not a game", m->description, 32);
    TEST_ASSERT_NOT_NULL(strstr(m->description, "so Skiff's details screen"));
    TEST_ASSERT_NOT_NULL(strstr(m->description, "show.\n\nThis second paragraph"));
    TEST_ASSERT_NOT_NULL(strstr(m->description, "on a PSP - four or five"));
    TEST_ASSERT_NOT_NULL(strstr(m->description, "Its \"quotes\", its dash and its ellipsis..."));
    TEST_ASSERT_EQUAL_INT(2010, m->release_year);
    TEST_ASSERT_EQUAL_size_t(2, m->genre_count);
    TEST_ASSERT_EQUAL_STRING("Puzzle", m->genres[0]);
    TEST_ASSERT_EQUAL_STRING("Simulator", m->genres[1]);
    TEST_ASSERT_EQUAL_STRING("Skiff Test Studio", m->developer);
    TEST_ASSERT_EQUAL_STRING("Skiff Test Publishing", m->publisher);
    TEST_PRINTF("RomM's default player_count \"1\" and its null rating are not shown");
    TEST_ASSERT_EQUAL_STRING("", m->players);
    TEST_ASSERT_EQUAL_UINT(0, m->rating);
    TEST_PRINTF("the extra ROM: summary null, metadatum empty but for player_count \"1\"");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_romm_get_rom(&client, EXTRA_ROM_ID, &rom));
    print_metadata(m);
    TEST_ASSERT_EQUAL_STRING("", m->description);
    TEST_ASSERT_EQUAL_INT(0, m->release_year);
    TEST_ASSERT_EQUAL_UINT(0, m->rating);
    TEST_ASSERT_EQUAL_STRING("", m->players);
    TEST_ASSERT_EQUAL_size_t(0, m->genre_count);
    TEST_ASSERT_EQUAL_STRING("", m->developer);
    TEST_ASSERT_EQUAL_STRING("", m->publisher);
    TEST_ASSERT_EQUAL_size_t(0, m->region_count);
    TEST_ASSERT_EQUAL_size_t(0, m->language_count);
}

typedef struct description_case {
    const char *what;
    const char *summary_json;
    const char *expected;
} description_case;

static void test_a_description_keeps_its_paragraphs_and_drops_control_characters(void) {
    static const description_case CASES[] = {
        {"absent", "null", ""},
        {"not a string", "42", ""},
        {"an array", "[\"text\"]", ""},
        {"blank", "\" \\n\\t \\r\\n \"", ""},
        {"plain", "\"One line.\"", "One line."},
        {"paragraphs kept", "\"First.\\nSecond.\\n\\nThird.\"", "First.\nSecond.\n\nThird."},
        {"empty lines collapsed to one", "\"a\\n\\n\\n\\n\\nb\"", "a\n\nb"},
        {"blank lines between paragraphs", "\"a\\n \\n\\t\\n b\"", "a\n\nb"},
        {"blanks around the text trimmed", "\"\\n\\n  Lead.  \\n\\n\"", "Lead."},
        {"CRLF is one break", "\"a\\r\\nb\"", "a\nb"},
        {"tabs and carriage returns are spaces", "\"tab\\there\\rand\"", "tab here and"},
        {"spaces collapsed", "\"a  \\t  b\"", "a b"},
        {"C0 controls dropped", "\"a\\u0007b\\u001b[31mred\"", "ab[31mred"},
        {"DEL and C1 controls dropped", "\"a\\u007fb\\u0085c\\u009bd\"", "abcd"},
        {"typographic quotes",
         "\"\\u201cQuoted\\u201d \\u2018it\\u2019s\\u2019 \\u201eLow\\u201f\"",
         "\"Quoted\" 'it's' \"Low\""},
        {"dashes and minus", "\"a\\u2013b\\u2014c\\u2010d\\u2011e\\u2212f\\u2015g\\u2012h\"",
         "a-b-c-d-e-f-g-h"},
        {"ellipsis and bullet", "\"Wait\\u2026 \\u2022 item\"", "Wait... - item"},
        {"primes", "\"5\\u2032 9\\u2033\"", "5' 9\""},
        {"spaces", "\"a\\u00a0b\\u2009c\\u202fd\\u2003e\"", "a b c d e"},
        {"invisible characters dropped", "\"soft\\u00adhy\\u200bphen\\ufeff\\u200c\\u200d\"",
         "softhyphen"},
        {"line and paragraph separators", "\"a\\u2028b\\u2029c\"", "a\nb\nc"},
        {"Latin-1 kept", "\"Caf\\u00e9 \\u00abna\\u00efve\\u00bb \\u00bfS\\u00ed?\"",
         "Caf\xC3\xA9 \xC2\xABna\xC3\xAFve\xC2\xBB \xC2\xBFS\xC3\xAD?"},
        {"other scripts kept for the font to try", "\"\\u30b2\\u30fc\\u30e0\"",
         "\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0"},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        const char *got = description_of(CASES[i].summary_json);
        TEST_PRINTF("%s: %s -> '%s'", CASES[i].what, CASES[i].summary_json, got);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(CASES[i].expected, got, CASES[i].what);
    }
}

/* Every one of the first count bytes of text is byte. */
static void assert_all_bytes(char byte, const char *text, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (text[i] != byte) {
            TEST_PRINTF("byte %zu is 0x%02X, not 0x%02X", i, (unsigned char)text[i],
                        (unsigned char)byte);
            TEST_FAIL();
        }
    }
}

/* summary_json for text, as a JSON string. */
static void json_string(const char *text, char *out, size_t size) {
    const int written = snprintf(out, size, "\"%s\"", text);
    TEST_ASSERT_TRUE(written > 0 && (size_t)written < size);
}

static void test_a_long_description_is_cut_at_a_character_with_a_marker(void) {
    enum {
        ROOM = SKIFF_ROMM_DESCRIPTION_MAX - 1,
        MARKER = sizeof SKIFF_ROMM_DESCRIPTION_CUT_MARKER - 1
    };
    static char text[2 * SKIFF_ROMM_DESCRIPTION_MAX];
    static char json[2 * SKIFF_ROMM_DESCRIPTION_MAX + 8];

    TEST_PRINTF("exactly the room: kept whole, no marker");
    memset(text, 'a', ROOM);
    text[ROOM] = '\0';
    json_string(text, json, sizeof json);
    const char *got = description_of(json);
    TEST_ASSERT_EQUAL_size_t(ROOM, strlen(got));
    TEST_ASSERT_EQUAL_STRING(text, got);

    TEST_PRINTF("the room and trailing blanks: still whole");
    memcpy(text + ROOM, "  \\n ", 6);
    json_string(text, json, sizeof json);
    TEST_ASSERT_EQUAL_size_t(ROOM, strlen(description_of(json)));

    TEST_PRINTF("one byte more: cut with the marker, filling the room");
    memset(text, 'a', ROOM + 1);
    text[ROOM + 1] = '\0';
    json_string(text, json, sizeof json);
    got = description_of(json);
    TEST_PRINTF("%zu bytes, ending '%s'", strlen(got), got + strlen(got) - 8);
    TEST_ASSERT_EQUAL_size_t(ROOM, strlen(got));
    TEST_ASSERT_EQUAL_STRING(SKIFF_ROMM_DESCRIPTION_CUT_MARKER, got + ROOM - MARKER);
    assert_all_bytes('a', got, ROOM - MARKER);

    TEST_PRINTF("two-byte characters across the cut: never half of one");
    for (size_t offset = 0; offset < 2; offset++) {
        size_t used = offset;
        memset(text, 'b', offset);
        while (used + 2 < sizeof text - 1) {
            memcpy(text + used, "\xC3\xA9", 2);
            used += 2;
        }
        text[used] = '\0';
        json_string(text, json, sizeof json);
        got = description_of(json);
        const size_t length = strlen(got);
        const size_t kept = length - MARKER;
        TEST_PRINTF("offset %zu: %zu bytes, %zu kept before the marker", offset, length, kept);
        TEST_ASSERT_LESS_OR_EQUAL_size_t(ROOM, length);
        TEST_ASSERT_GREATER_OR_EQUAL_size_t(ROOM - MARKER - 1, length - MARKER);
        TEST_ASSERT_EQUAL_STRING(SKIFF_ROMM_DESCRIPTION_CUT_MARKER, got + kept);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(0xA9, (unsigned char)got[kept - 1],
                                       "the cut must end after a whole character");
        TEST_ASSERT_EQUAL_INT(0, (kept - offset) % 2);
    }

    TEST_PRINTF("a cut never leaves blanks before the marker");
    memset(text, 'a', ROOM - MARKER - 1);
    memcpy(text + ROOM - MARKER - 1, "     tail tail tail", 20);
    json_string(text, json, sizeof json);
    got = description_of(json);
    TEST_ASSERT_EQUAL_size_t(ROOM - MARKER - 1 + MARKER, strlen(got));
    TEST_ASSERT_EQUAL_STRING(SKIFF_ROMM_DESCRIPTION_CUT_MARKER, got + ROOM - MARKER - 1);

    TEST_PRINTF("replacements shrink the text: 3-byte quotes that become 1 byte all fit");
    static char quotes[8 * SKIFF_ROMM_DESCRIPTION_MAX];
    size_t used = 0;
    quotes[used++] = '"';
    for (size_t i = 0; i < ROOM; i++) {
        used += (size_t)snprintf(quotes + used, sizeof quotes - used, "\\u2019");
    }
    memcpy(quotes + used, "\"", 2);
    got = description_of(quotes);
    TEST_ASSERT_EQUAL_size_t(ROOM, strlen(got));
    assert_all_bytes('\'', got, ROOM);
}

static void test_facts_that_do_not_read_are_left_out_not_refused(void) {
    skiff_romm_rom rom;
    const skiff_romm_rom_metadata *m = &rom.metadata;
    static const char *const NOTHING[] = {
        "",
        "\"metadatum\":null",
        "\"metadatum\":[]",
        "\"metadatum\":\"x\"",
        "\"metadatum\":{}",
        "\"metadatum\":{\"genres\":\"Action\",\"developers\":{},\"publishers\":null,"
        "\"companies\":7,\"player_count\":2,\"first_release_date\":\"1997\","
        "\"average_rating\":\"82\"},\"regions\":\"USA\",\"languages\":{\"en\":1}",
        "\"metadatum\":{\"genres\":[1,null,[],\"\",\"  \",\"\\u0007bad\"],\"player_count\":\"1\","
        "\"first_release_date\":0,\"average_rating\":0}",
        "\"metadatum\":{\"player_count\":\"\\u0085\",\"first_release_date\":1.5,"
        "\"average_rating\":100.5}",
        "\"metadatum\":{\"first_release_date\":253402300800000,\"average_rating\":-3}",
        "\"metadatum\":{\"first_release_date\":9007199254740992,\"average_rating\":0.4}",
        "\"metadatum\":{\"first_release_date\":-62135596800001,\"average_rating\":true}",
    };
    for (size_t i = 0; i < sizeof NOTHING / sizeof NOTHING[0]; i++) {
        TEST_PRINTF("left out: {%s}", NOTHING[i]);
        parse_with_metadata(NOTHING[i], &rom);
        TEST_ASSERT_EQUAL_INT(0, m->release_year);
        TEST_ASSERT_EQUAL_UINT(0, m->rating);
        TEST_ASSERT_EQUAL_STRING("", m->players);
        TEST_ASSERT_EQUAL_size_t(0, m->genre_count);
        TEST_ASSERT_EQUAL_STRING("", m->developer);
        TEST_ASSERT_EQUAL_STRING("", m->publisher);
        TEST_ASSERT_EQUAL_size_t(0, m->region_count);
        TEST_ASSERT_EQUAL_size_t(0, m->language_count);
    }

    TEST_PRINTF("a list keeps the entries that read, skipping the others");
    char too_long[SKIFF_ROMM_FACT_MAX + 1];
    memset(too_long, 'x', SKIFF_ROMM_FACT_MAX);
    too_long[SKIFF_ROMM_FACT_MAX] = '\0';
    char fields[METADATA_JSON_MAX];
    snprintf(fields, sizeof fields,
             "\"metadatum\":{\"genres\":[7,\"%s\",\"Bad\\u0007\",\"\\u2014Puzzle\\u2014\","
             "\"Sports\",\"Racing\"],\"developers\":[\"\",\"Dev \\u201cOne\\u201d\"],"
             "\"publishers\":[null,\"Pub\"]},\"regions\":[\"%s\",\"USA\",\"Europe\",\"Japan\","
             "\"World\",\"Asia\"],\"languages\":[\"English\",3,\"French\",\"German\","
             "\"Italian\",\"Spanish\",\"Dutch\",\"Swedish\"]",
             too_long, too_long);
    parse_with_metadata(fields, &rom);
    print_metadata(m);
    TEST_ASSERT_EQUAL_size_t(2, m->genre_count);
    TEST_ASSERT_EQUAL_STRING("-Puzzle-", m->genres[0]);
    TEST_ASSERT_EQUAL_STRING("Sports", m->genres[1]);
    TEST_ASSERT_EQUAL_STRING("Dev \"One\"", m->developer);
    TEST_ASSERT_EQUAL_STRING("Pub", m->publisher);
    TEST_ASSERT_EQUAL_size_t(SKIFF_ROMM_REGIONS_MAX, m->region_count);
    TEST_ASSERT_EQUAL_STRING("USA", m->regions[0]);
    TEST_ASSERT_EQUAL_STRING("World", m->regions[3]);
    TEST_ASSERT_EQUAL_size_t(SKIFF_ROMM_LANGUAGES_MAX, m->language_count);
    TEST_ASSERT_EQUAL_STRING("English", m->languages[0]);
    TEST_ASSERT_EQUAL_STRING("French", m->languages[1]);
    TEST_ASSERT_EQUAL_STRING("Dutch", m->languages[5]);

    TEST_PRINTF("the longest fact that fits is kept whole");
    too_long[SKIFF_ROMM_FACT_MAX - 1] = '\0';
    snprintf(fields, sizeof fields, "\"metadatum\":{\"genres\":[\"%s\"]}", too_long);
    parse_with_metadata(fields, &rom);
    TEST_ASSERT_EQUAL_size_t(1, m->genre_count);
    TEST_ASSERT_EQUAL_STRING(too_long, m->genres[0]);

    TEST_PRINTF("without developers or publishers, the first company is the developer");
    parse_with_metadata("\"metadatum\":{\"developers\":[],\"publishers\":[],"
                        "\"companies\":[\"\\u0007\",\"Comp A\",\"Comp B\"]}",
                        &rom);
    TEST_ASSERT_EQUAL_STRING("Comp A", m->developer);
    TEST_ASSERT_EQUAL_STRING("", m->publisher);
    TEST_PRINTF("with either, companies are not read");
    parse_with_metadata("\"metadatum\":{\"publishers\":[\"Pub\"],\"companies\":[\"Comp A\"]}",
                        &rom);
    TEST_ASSERT_EQUAL_STRING("", m->developer);
    TEST_ASSERT_EQUAL_STRING("Pub", m->publisher);

    TEST_PRINTF("players: anything but RomM's \"1\" that fits");
    parse_with_metadata("\"metadatum\":{\"player_count\":\"1-4\"}", &rom);
    TEST_ASSERT_EQUAL_STRING("1-4", m->players);
    parse_with_metadata("\"metadatum\":{\"player_count\":\"123456789012345\"}", &rom);
    TEST_ASSERT_EQUAL_STRING("123456789012345", m->players);
    parse_with_metadata("\"metadatum\":{\"player_count\":\"1234567890123456\"}", &rom);
    TEST_ASSERT_EQUAL_STRING("", m->players);

    TEST_PRINTF("ratings round to a whole score out of %d", SKIFF_ROMM_RATING_SCALE);
    static const struct {
        const char *json;
        unsigned expected;
    } RATINGS[] = {{"0.5", 1}, {"82.49", 82}, {"82.5", 83}, {"99.5", 100}, {"100", 100}};
    for (size_t i = 0; i < sizeof RATINGS / sizeof RATINGS[0]; i++) {
        snprintf(fields, sizeof fields, "\"metadatum\":{\"average_rating\":%s}", RATINGS[i].json);
        parse_with_metadata(fields, &rom);
        TEST_PRINTF("average_rating %s -> %u", RATINGS[i].json, m->rating);
        TEST_ASSERT_EQUAL_UINT(RATINGS[i].expected, m->rating);
    }
}

static void test_release_years_are_the_utc_years_of_romms_milliseconds(void) {
    static const struct {
        const char *ms;
        int year;
    } CASES[] = {
        {"852076800000", 1997},    /* 1997-01-01 00:00:00 UTC */
        {"852076799999", 1996},    /* a millisecond before */
        {"951782400000", 2000},    /* 2000-02-29, a leap day */
        {"978307199999", 2000},    /* 2000-12-31 23:59:59.999 */
        {"978307200000", 2001},    /* 2001-01-01 */
        {"-1", 1969},              /* before the epoch rounds down, not toward it */
        {"-86400000", 1969},       /* 1969-12-31 */
        {"-62135596800000", 1},    /* 0001-01-01, the first year shown */
        {"253402214400000", 9999}, /* 9999-12-31, the last */
        {"1.0e12", 2001},          /* a whole number written as a double */
    };
    skiff_romm_rom rom;
    char fields[128];
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        snprintf(fields, sizeof fields, "\"metadatum\":{\"first_release_date\":%s}", CASES[i].ms);
        parse_with_metadata(fields, &rom);
        TEST_PRINTF("first_release_date %s -> %d", CASES[i].ms, rom.metadata.release_year);
        TEST_ASSERT_EQUAL_INT(CASES[i].year, rom.metadata.release_year);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_the_version_policy);
    RUN_TEST(test_save_sync_needs_romm_5_4);
    RUN_TEST(test_heartbeat_reads_the_recorded_version_without_the_token);
    RUN_TEST(test_a_heartbeat_says_whether_romm_takes_sends);
    RUN_TEST(test_a_recorded_heartbeat_with_conversion_on);
    RUN_TEST(test_a_heartbeat_says_whether_romm_converts);
    RUN_TEST(test_an_old_server_is_refused_and_still_named);
    RUN_TEST(test_a_heartbeat_with_an_escaped_control_is_a_bad_response);
    RUN_TEST(test_a_heartbeat_without_a_version_is_a_bad_response);
    RUN_TEST(test_the_psp_platform_is_found_with_the_token);
    RUN_TEST(test_a_missing_platform_is_not_found);
    RUN_TEST(test_several_platforms_are_found_with_one_request);
    RUN_TEST(test_a_platform_with_the_id_of_none_is_a_bad_response);
    RUN_TEST(test_a_rejected_token_is_a_romm_refusal);
    RUN_TEST(test_a_platform_list_that_is_not_an_array_is_a_bad_response);
    RUN_TEST(test_a_psp_platform_with_a_bad_field_is_a_bad_response);
    RUN_TEST(test_two_pages_of_one_rom_then_an_empty_page);
    RUN_TEST(test_another_page_than_the_one_asked_for_is_refused);
    RUN_TEST(test_a_page_longer_than_asked_is_refused);
    RUN_TEST(test_page_limits_are_checked);
    RUN_TEST(test_favourites_list_with_their_files_then_end);
    RUN_TEST(test_a_list_asks_only_for_what_its_query_wants);
    RUN_TEST(test_the_roms_with_saves_list_asks_for_has_saves);
    RUN_TEST(test_a_roms_save_id_is_read_and_never_refuses_it);
    RUN_TEST(test_a_favourite_of_another_platform_is_refused);
    RUN_TEST(test_a_listed_file_is_kept_only_when_it_is_the_roms_only_one);
    RUN_TEST(test_every_field_is_checked_before_a_rom_is_shown);
    RUN_TEST(test_a_rom_with_a_control_character_is_listed_but_not_downloadable);
    RUN_TEST(test_a_title_with_a_control_character_marks_its_rom);
    RUN_TEST(test_a_file_with_a_control_character_is_listed_but_not_downloadable);
    RUN_TEST(test_a_clean_file_of_a_rom_with_an_unusable_name_gets_no_url);
    RUN_TEST(test_c1_control_characters_count_as_one_control_each);
    RUN_TEST(test_a_raw_delete_byte_in_a_name_is_still_refused);
    RUN_TEST(test_an_overlong_name_is_cut_at_a_character_with_a_marker);
    RUN_TEST(test_an_overlong_file_name_is_listed_but_not_downloadable);
    RUN_TEST(test_structural_problems_still_refuse_the_page);
    RUN_TEST(test_a_rom_of_another_platform_is_refused);
    RUN_TEST(test_a_page_beyond_its_total_is_refused);
    RUN_TEST(test_a_file_of_another_rom_is_refused);
    RUN_TEST(test_a_file_of_another_rom_past_the_kept_ones_is_refused_too);
    RUN_TEST(test_control_characters_in_a_string_are_refused);
    RUN_TEST(test_the_largest_exact_id_is_accepted);
    RUN_TEST(test_valid_json_followed_by_junk_is_refused);
    RUN_TEST(test_a_body_of_too_many_tiny_values_is_refused_before_parsing);
    RUN_TEST(test_a_crc_without_leading_zeros_keeps_its_value);
    RUN_TEST(test_a_proxy_login_page_is_a_bad_response);
    RUN_TEST(test_a_cut_response_is_a_bad_response);
    RUN_TEST(test_an_empty_body_is_a_bad_response);
    RUN_TEST(test_a_connection_lost_mid_body_keeps_its_error);
    RUN_TEST(test_a_server_error_is_a_romm_server_error);
    RUN_TEST(test_an_unreachable_server_keeps_the_network_error);
    RUN_TEST(test_a_body_past_the_cap_is_refused_not_cut);
    RUN_TEST(test_collections_list_regular_then_smart_without_favourites);
    RUN_TEST(test_the_recorded_collections_and_their_games);
    RUN_TEST(test_a_token_without_collections_read_is_forbidden);
    RUN_TEST(test_a_failed_smart_list_empties_the_whole_list);
    RUN_TEST(test_every_field_of_a_collection_is_checked);
    RUN_TEST(test_a_collection_name_is_only_shown);
    RUN_TEST(test_favourites_and_virtual_collections_are_left_out);
    RUN_TEST(test_more_collections_than_a_list_keeps_are_refused_whole);
    RUN_TEST(test_collections_past_the_caps_are_refused_with_their_own_error);
    RUN_TEST(test_parsing_collections_appends_and_checks_its_room);
    RUN_TEST(test_a_collections_games_list_with_its_filter);
    RUN_TEST(test_a_rom_comes_with_its_files);
    RUN_TEST(test_another_rom_under_the_id_is_refused);
    RUN_TEST(test_a_rom_with_many_files_counts_them_all);
    RUN_TEST(test_a_rom_without_files_or_with_a_broken_file_is_refused);
    RUN_TEST(test_a_rom_reads_its_description_and_facts);
    RUN_TEST(test_the_recorded_roms_carry_the_seeds_metadata_or_none);
    RUN_TEST(test_a_description_keeps_its_paragraphs_and_drops_control_characters);
    RUN_TEST(test_a_long_description_is_cut_at_a_character_with_a_marker);
    RUN_TEST(test_facts_that_do_not_read_are_left_out_not_refused);
    RUN_TEST(test_release_years_are_the_utc_years_of_romms_milliseconds);
    RUN_TEST(test_download_urls_encode_every_reserved_byte);
    RUN_TEST(test_a_download_url_that_does_not_fit_is_refused);
    RUN_TEST(test_format_names_are_the_ones_romm_knows);
    RUN_TEST(test_a_recorded_chd_is_offered_as_iso_cso_and_zso);
    RUN_TEST(test_download_formats_never_refuse_a_rom);
    RUN_TEST(test_a_download_url_asks_for_a_format);
    RUN_TEST(test_a_file_that_is_not_downloadable_gets_no_url);
    RUN_TEST(test_the_longest_file_name_fits_the_content_url_buffer);
    RUN_TEST(test_a_file_of_several_is_named_by_its_id_after_the_format);
    RUN_TEST(test_a_roms_files_keep_their_ids);
    RUN_TEST(test_a_rom_names_its_small_cover);
    RUN_TEST(test_a_cover_path_skiff_would_not_request_is_no_cover);
    RUN_TEST(test_a_cover_path_keeps_dots_that_climb_nowhere);
    RUN_TEST(test_cover_urls_encode_what_a_request_line_cannot_carry);
    RUN_TEST(test_a_cover_url_is_refused_when_it_would_lead_elsewhere_or_not_fit);
    RUN_TEST(test_the_longest_cover_path_fits_the_cover_url_buffer);
    RUN_TEST(test_a_cover_is_fetched_without_the_token);
    RUN_TEST(test_a_cover_that_is_missing_empty_or_too_large_is_refused);
    RUN_TEST(test_the_client_checks_its_settings);
    RUN_TEST(test_the_token_header_is_offered_and_wiped);
    RUN_TEST(test_requests_refuse_bad_arguments);
    return UNITY_END();
}
