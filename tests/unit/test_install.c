/*
 * Installing games (skiff/install.h) over a temporary directory: which RomM files the PSP installer
 * takes, where a download goes without ever replacing a file Skiff did not install, and the
 * installed.json manifest that records what Skiff put there, through its round trip, damage, cap,
 * reconcile and a save cut short.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "skiff/download.h"
#include "skiff/install.h"
#include "skiff/unpack.h"

#include "fake_storage.h"
#include "storage_posix.h"
#include "temp_dir.h"
#include "unity.h"

#define ROM_ID 12U
#define OTHER_ROM_ID 34U
#define GAME_SIZE 1048576U
#define GAME_CRC32 0x0A1B2C3DU
#define INSTALLED_MS 1790812800123LL
#define TEXT_MAX ((size_t)4096)

static char dir[TEMP_DIR_PATH_MAX];
static char manifest_path[SKIFF_STORAGE_PATH_MAX + sizeof SKIFF_INSTALL_MANIFEST_NAME + 1];
static skiff_storage *posix;
static fake_storage storage;
static skiff_storage_roots roots;
static skiff_install_manifest *manifest;
static const skiff_installer *psp;
static const skiff_installer *ps1;
/* The installer plan_with() plans under: psp unless a test says ps1. */
static const skiff_installer *installer;
static skiff_romm_rom_summary rom;
static skiff_romm_file file;
static skiff_install_plan plan;
/* The format plan_with() asks for. */
static skiff_romm_format format;

void setUp(void) {
    TEST_ASSERT_EQUAL_INT(0, temp_dir_create(dir, sizeof dir));
    char app[TEMP_DIR_PATH_MAX];
    TEST_ASSERT_TRUE(temp_dir_path(dir, "PSP/GAME/Skiff", app, sizeof app));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_roots_init(dir, app, &roots));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_posix_storage_create(&posix));
    fake_storage_init(&storage, posix);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(&storage.base, roots.games));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(&storage.base, roots.app));
    snprintf(manifest_path, sizeof manifest_path, "%s/" SKIFF_INSTALL_MANIFEST_NAME, roots.app);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_create(&manifest));
    psp = skiff_install_find_installer("psp");
    TEST_ASSERT_NOT_NULL(psp);
    ps1 = skiff_install_find_installer("psx");
    TEST_ASSERT_NOT_NULL(ps1);
    installer = psp;
    memset(&rom, 0, sizeof rom);
    rom.id = ROM_ID;
    rom.size = GAME_SIZE;
    rom.has_crc32 = 1;
    rom.crc32 = GAME_CRC32;
    snprintf(rom.name, sizeof rom.name, "Game");
    snprintf(rom.fs_name, sizeof rom.fs_name, "Game.iso");
    memset(&file, 0, sizeof file);
    snprintf(file.file_name, sizeof file.file_name, "Game.iso");
    file.size = GAME_SIZE;
    memset(&plan, 0xAB, sizeof plan);
    format = SKIFF_ROMM_FORMAT_STORED;
}

void tearDown(void) {
    skiff_install_manifest_destroy(manifest);
    skiff_storage_destroy(&storage.base);
    skiff_storage_destroy(posix);
    temp_dir_remove(dir);
}

/* A file of size bytes at the logical path. */
static void put_file_of(const char *logical, size_t size) {
    char path[SKIFF_STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_resolve(&roots, logical, path, sizeof path));
    char folder[SKIFF_STORAGE_PATH_MAX];
    snprintf(folder, sizeof folder, "%.*s", (int)(strrchr(path, '/') - path), path);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(posix, folder));
    unsigned char *data = calloc(1, size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_replace_whole(posix, path, data, size));
    free(data);
    TEST_PRINTF("file on the Memory Stick: %s (%zu bytes)", logical, size);
}

/* A file of the size the records here carry, as if Skiff (or a hand copy) put it there. */
static void put_file(const char *logical) { put_file_of(logical, GAME_SIZE); }

static skiff_install_record record_of(uint64_t rom_id, const char *file_name, const char *logical) {
    skiff_install_record record;
    memset(&record, 0, sizeof record);
    record.rom_id = rom_id;
    snprintf(record.file_name, sizeof record.file_name, "%s", file_name);
    snprintf(record.path, sizeof record.path, "%s", logical);
    record.size = GAME_SIZE;
    record.has_crc32 = 1;
    record.crc32 = GAME_CRC32;
    record.installed_ms = INSTALLED_MS;
    return record;
}

static void add_record(uint64_t rom_id, const char *file_name, const char *logical) {
    const skiff_install_record record = record_of(rom_id, file_name, logical);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    TEST_PRINTF("recorded: rom %llu %s at %s", (unsigned long long)rom_id, file_name, logical);
}

/* Promised to a download waiting in the queue. */
static int queued_game_iso(void *ctx, const char *logical) {
    (void)ctx;
    return strcmp(logical, "games:/Game.iso") == 0;
}

static skiff_err plan_with(skiff_install_taken_fn taken) {
    const skiff_err err = skiff_install_plan_download(installer, &rom, &file, format, &roots,
                                                      manifest, &storage.base, taken, NULL, &plan);
    TEST_PRINTF("plan %s as %s -> %s: %s (renamed %d, replaces own %d)", file.file_name,
                format == SKIFF_ROMM_FORMAT_STORED ? "stored" : skiff_romm_format_name(format),
                skiff_err_name(err), plan.logical_path, plan.renamed, plan.replaces_own);
    return err;
}

static skiff_err plan_download(void) { return plan_with(NULL); }

static void assert_planned(const char *logical, int renamed, int replaces_own) {
    TEST_ASSERT_EQUAL_STRING(skiff_err_name(SKIFF_OK), skiff_err_name(plan_download()));
    TEST_ASSERT_EQUAL_STRING(logical, plan.logical_path);
    char path[SKIFF_STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_resolve(&roots, logical, path, sizeof path));
    TEST_ASSERT_EQUAL_STRING(path, plan.path);
    TEST_ASSERT_EQUAL_INT(renamed, plan.renamed);
    TEST_ASSERT_EQUAL_INT(replaces_own, plan.replaces_own);
}

static size_t read_manifest(char *out, size_t out_size) {
    size_t length = 0;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_storage_read_whole(posix, manifest_path, out, out_size - 1, &length));
    out[length] = '\0';
    return length;
}

static void write_manifest(const char *text) {
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_storage_replace_whole(posix, manifest_path, text, strlen(text)));
}

static skiff_install_load_result load(void) {
    skiff_install_load_result result = SKIFF_INSTALL_LOADED;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_load(manifest, &storage.base, manifest_path, &result));
    TEST_PRINTF("load -> result %d, %zu record(s)", (int)result, manifest->count);
    return result;
}

/* ---- Installers ---- */

static void test_the_psp_installer_is_found_by_slug(void) {
    TEST_ASSERT_EQUAL_PTR(psp, skiff_install_find_installer("PSP"));
    TEST_ASSERT_EQUAL_STRING(SKIFF_STORAGE_ROOT_GAMES, psp->target_dir);
    TEST_ASSERT_NULL(psp->post_install);
    TEST_ASSERT_NULL(skiff_install_find_installer("ps2"));
    TEST_ASSERT_NULL(skiff_install_find_installer(NULL));
}

static void test_iso_cso_and_zso_are_supported_in_any_case(void) {
    const char *supported[] = {"Game.iso", "Game.CSO", "game.ZsO", "a.b.iso"};
    for (size_t i = 0; i < sizeof supported / sizeof supported[0]; i++) {
        snprintf(file.file_name, sizeof file.file_name, "%s", supported[i]);
        TEST_PRINTF("%s", supported[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_SUPPORTED, skiff_install_check(psp, &rom, &file));
    }
    const char *refused[] = {"Game.zip", "EBOOT.PBP", "Game", ".iso", "Game.iso.part"};
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        snprintf(file.file_name, sizeof file.file_name, "%s", refused[i]);
        TEST_PRINTF("%s", refused[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION,
                              skiff_install_check(psp, &rom, &file));
    }
}

static void test_folders_and_unusable_names_are_not_installable(void) {
    rom.multiple_files = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_MULTIPLE_FILES, skiff_install_check(psp, &rom, &file));
    rom.multiple_files = 0;
    file.name_status = SKIFF_ROMM_NAME_CONTROL_CHAR;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNUSABLE_NAME, skiff_install_check(psp, &rom, &file));
    file.name_status = SKIFF_ROMM_NAME_OK;
    rom.name_status = SKIFF_ROMM_NAME_TOO_LONG;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNUSABLE_NAME, skiff_install_check(psp, &rom, &file));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION, skiff_install_check(NULL, &rom, &file));
    TEST_PRINTF("planning refuses what the check refuses");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
    TEST_ASSERT_EQUAL_STRING("", plan.logical_path);
}

/* ---- Planning a download ---- */

static void test_a_new_game_goes_to_its_safe_name_in_iso(void) {
    assert_planned("games:/Game.iso", 0, 0);
    snprintf(file.file_name, sizeof file.file_name, "Disc 1: The *Best*.iso");
    assert_planned("games:/Disc 1_ The _Best_.iso", 0, 0);
}

static void test_a_file_copied_by_hand_is_never_replaced(void) {
    put_file("games:/Game.iso");
    assert_planned("games:/Game [12].iso", 1, 0);
}

static void test_another_rom_of_the_same_name_ignoring_case_gets_the_id(void) {
    TEST_PRINTF("FAT ignores case: GAME.iso of another ROM is the same file as Game.iso");
    add_record(OTHER_ROM_ID, "GAME.iso", "games:/GAME.iso");
    put_file("games:/GAME.iso");
    assert_planned("games:/Game [12].iso", 1, 0);
}

static void test_names_that_clean_to_the_same_name_do_not_collide(void) {
    add_record(OTHER_ROM_ID, "a/b.iso", "games:/a_b.iso");
    put_file("games:/a_b.iso");
    snprintf(file.file_name, sizeof file.file_name, "a:b.iso");
    assert_planned("games:/a_b [12].iso", 1, 0);
}

static void test_a_record_of_another_rom_holds_its_name_even_without_the_file(void) {
    add_record(OTHER_ROM_ID, "Game.iso", "games:/Game.iso");
    assert_planned("games:/Game [12].iso", 1, 0);
}

static void test_skiffs_own_copy_is_replaced_in_place(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    put_file("games:/Game.iso");
    assert_planned("games:/Game.iso", 0, 1);
    TEST_PRINTF("the recorded size goes with the plan, for the check when the download finishes");
    TEST_ASSERT_EQUAL_UINT64(GAME_SIZE, plan.own_size);
}

static void test_partial_files_left_beside_a_name_make_it_taken(void) {
    TEST_PRINTF("a Game.iso.part or .resume nobody queued: the download would trust or delete it");
    put_file_of("games:/Game.iso" SKIFF_DOWNLOAD_PART_SUFFIX, 3);
    assert_planned("games:/Game [12].iso", 1, 0);
    TEST_ASSERT_EQUAL_UINT64(0, plan.own_size);
    put_file_of("games:/Game [12].iso" SKIFF_DOWNLOAD_STATE_SUFFIX, 3);
    TEST_ASSERT_EQUAL_STRING(skiff_err_name(SKIFF_ERR_STORAGE_NAME_TAKEN),
                             skiff_err_name(plan_download()));
}

static void test_a_recorded_copy_replaced_outside_skiff_is_no_longer_its_own(void) {
    TEST_PRINTF("Skiff installed Game.iso, then someone put another file of another size there");
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    put_file_of("games:/Game.iso", 1);
    assert_planned("games:/Game [12].iso", 1, 0);
}

static void test_a_full_manifest_refuses_a_download_it_could_not_record(void) {
    for (uint64_t i = 1; i <= SKIFF_INSTALL_RECORDS_MAX; i++) {
        char name[32];
        char logical[48];
        snprintf(name, sizeof name, "Other %llu.iso", (unsigned long long)i);
        snprintf(logical, sizeof logical, "games:/%s", name);
        const skiff_install_record record = record_of(1000 + i, name, logical);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    }
    TEST_ASSERT_EQUAL_STRING(skiff_err_name(SKIFF_ERR_BUFFER_TOO_SMALL),
                             skiff_err_name(plan_download()));
    TEST_ASSERT_EQUAL_STRING("", plan.logical_path);
    TEST_PRINTF("a ROM already recorded can still be downloaded again");
    rom.id = 1001;
    snprintf(file.file_name, sizeof file.file_name, "Other 1.iso");
    assert_planned("games:/Other 1.iso", 0, 0);
}

static void test_a_rom_id_the_manifest_cannot_store_is_refused(void) {
    rom.id = SKIFF_INSTALL_ROM_ID_MAX + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
}

static void test_a_record_outside_the_installers_folder_is_never_a_target(void) {
    TEST_PRINTF("a hand-edited manifest points this ROM file at config.ini");
    put_file("app:/config.ini");
    add_record(ROM_ID, "Game.iso", "app:/config.ini");
    assert_planned("games:/Game.iso", 0, 0);
    add_record(ROM_ID, "Game.iso", "games:/sub/Game.iso");
    assert_planned("games:/Game.iso", 0, 0);
}

static void test_skiffs_own_copy_keeps_its_renamed_place(void) {
    TEST_PRINTF(
        "installed as Game [12].iso earlier; the plain name is free now, but the copy stays");
    add_record(ROM_ID, "Game.iso", "games:/Game [12].iso");
    put_file("games:/Game [12].iso");
    assert_planned("games:/Game [12].iso", 0, 1);
}

static void test_a_recorded_copy_deleted_meanwhile_is_downloaded_again_to_its_place(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game [12].iso");
    assert_planned("games:/Game [12].iso", 0, 0);
}

static void test_both_names_taken_by_foreign_files_is_refused(void) {
    put_file("games:/Game.iso");
    put_file("games:/Game [12].iso");
    TEST_ASSERT_EQUAL_STRING(skiff_err_name(SKIFF_ERR_STORAGE_NAME_TAKEN),
                             skiff_err_name(plan_download()));
    TEST_ASSERT_EQUAL_STRING("", plan.logical_path);
    TEST_ASSERT_EQUAL_STRING("", plan.path);
}

static void test_a_name_promised_to_a_queued_download_is_avoided(void) {
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, plan_with(queued_game_iso));
    TEST_ASSERT_EQUAL_STRING("games:/Game [12].iso", plan.logical_path);
    TEST_ASSERT_EQUAL_INT(1, plan.renamed);
}

static void test_a_long_name_is_shortened_between_characters_to_fit_the_id(void) {
    char name[SKIFF_ROMM_FILE_NAME_MAX];
    /* 'é' is two bytes; enough of them that the id only fits once the name is shortened. */
    size_t used = 0;
    while (used + 2 < SKIFF_STORAGE_NAME_MAX - 6) {
        name[used++] = (char)0xC3;
        name[used++] = (char)0xA9;
    }
    memcpy(name + used, ".iso", 5);
    snprintf(file.file_name, sizeof file.file_name, "%s", name);
    char safe[SKIFF_STORAGE_NAME_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_safe_name(name, safe, sizeof safe));
    char logical[SKIFF_STORAGE_PATH_MAX];
    snprintf(logical, sizeof logical, "games:/%s", safe);
    put_file(logical);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, plan_download());
    const char *planned_name = plan.logical_path + strlen("games:/");
    const size_t length = strlen(planned_name);
    TEST_PRINTF("%zu bytes: ...%s", length, planned_name + length - 16);
    TEST_ASSERT_TRUE(length < SKIFF_STORAGE_NAME_MAX);
    TEST_ASSERT_EQUAL_STRING(" [12].iso", planned_name + length - strlen(" [12].iso"));
    TEST_PRINTF("the name before the id ends on a whole character");
    TEST_ASSERT_EQUAL_HEX8(0xA9, (unsigned char)planned_name[length - strlen(" [12].iso") - 1]);
    TEST_ASSERT_EQUAL_INT(1, plan.renamed);
}

static void test_an_unreadable_memory_stick_stops_the_plan(void) {
    storage.fail_suffix = "Game.iso";
    storage.size_failures = 1;
    TEST_ASSERT_EQUAL_STRING(skiff_err_name(SKIFF_ERR_STORAGE_IO), skiff_err_name(plan_download()));
    TEST_ASSERT_EQUAL_STRING("", plan.logical_path);
}

static void test_planning_refuses_null_arguments(void) {
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_plan_download(NULL, &rom, &file, SKIFF_ROMM_FORMAT_STORED,
                                                      &roots, manifest, &storage.base, NULL, NULL,
                                                      &plan));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_plan_download(psp, &rom, &file, SKIFF_ROMM_FORMAT_STORED,
                                                      &roots, NULL, &storage.base, NULL, NULL,
                                                      &plan));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_plan_download(psp, &rom, &file, SKIFF_ROMM_FORMAT_STORED,
                                                      &roots, manifest, NULL, NULL, NULL, &plan));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_plan_download(psp, &rom, &file, SKIFF_ROMM_FORMAT_STORED,
                                                      &roots, manifest, &storage.base, NULL, NULL,
                                                      NULL));
}

/* ---- Games RomM converts ---- */

/* rom and file as RomM lists a game stored as CHD. */
static void stored_as_chd(void) {
    snprintf(rom.fs_name, sizeof rom.fs_name, "Game.chd");
    snprintf(file.file_name, sizeof file.file_name, "Game.chd");
}

static void test_a_chd_needs_romm_to_convert_it(void) {
    stored_as_chd();
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_CONVERSION, skiff_install_check(psp, &rom, &file));
    snprintf(file.file_name, sizeof file.file_name, "Game.CHD");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_CONVERSION, skiff_install_check(psp, &rom, &file));
    TEST_PRINTF("a PSP .pbp is not converted: homebrew and store games belong in PSP/GAME");
    snprintf(file.file_name, sizeof file.file_name, "EBOOT.PBP");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION, skiff_install_check(psp, &rom, &file));
}

typedef struct format_case {
    const char *file_name;
    unsigned offered;
    skiff_romm_format expected;
} format_case;

#define OFFERS(format) (1U << (unsigned)(format))

static void test_the_format_asked_for_is_the_first_romm_offers(void) {
    static const format_case CASES[] = {
        {"Game.chd", SKIFF_INSTALL_ANY_FORMAT, SKIFF_ROMM_FORMAT_CSO},
        {"Game.chd", OFFERS(SKIFF_ROMM_FORMAT_ISO) | OFFERS(SKIFF_ROMM_FORMAT_ZSO),
         SKIFF_ROMM_FORMAT_ZSO},
        {"Game.chd", OFFERS(SKIFF_ROMM_FORMAT_ISO), SKIFF_ROMM_FORMAT_ISO},
        {"Game.chd", 0, SKIFF_ROMM_FORMAT_STORED},
        {"Game.chd", OFFERS(SKIFF_ROMM_FORMAT_STORED), SKIFF_ROMM_FORMAT_STORED},
        {"Game.iso", SKIFF_INSTALL_ANY_FORMAT, SKIFF_ROMM_FORMAT_STORED},
        {"Game.zip", SKIFF_INSTALL_ANY_FORMAT, SKIFF_ROMM_FORMAT_STORED},
    };
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        const skiff_romm_format got =
            skiff_install_format_for(psp, CASES[i].file_name, CASES[i].offered);
        TEST_PRINTF("%s offered 0x%x -> %d", CASES[i].file_name, CASES[i].offered, (int)got);
        TEST_ASSERT_EQUAL_INT(CASES[i].expected, got);
    }
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_STORED,
                          skiff_install_format_for(NULL, "Game.chd", SKIFF_INSTALL_ANY_FORMAT));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_STORED,
                          skiff_install_format_for(psp, NULL, SKIFF_INSTALL_ANY_FORMAT));
}

static void test_a_converted_file_is_reckoned_larger_than_romms(void) {
    TEST_ASSERT_EQUAL_UINT64(1000, skiff_install_expected_bytes(1000, SKIFF_ROMM_FORMAT_STORED));
    TEST_ASSERT_EQUAL_UINT64(1250, skiff_install_expected_bytes(1000, SKIFF_ROMM_FORMAT_CSO));
    TEST_ASSERT_EQUAL_UINT64(1250, skiff_install_expected_bytes(1000, SKIFF_ROMM_FORMAT_ISO));
    TEST_PRINTF("never more than FAT32 holds, and no overflow on the way");
    TEST_ASSERT_EQUAL_UINT64(
        SKIFF_STORAGE_MAX_FILE_BYTES,
        skiff_install_expected_bytes(SKIFF_STORAGE_MAX_FILE_BYTES, SKIFF_ROMM_FORMAT_CSO));
    TEST_ASSERT_EQUAL_UINT64(SKIFF_STORAGE_MAX_FILE_BYTES,
                             skiff_install_expected_bytes(UINT64_MAX, SKIFF_ROMM_FORMAT_ZSO));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX,
                             skiff_install_expected_bytes(UINT64_MAX, SKIFF_ROMM_FORMAT_STORED));
}

static void test_a_converted_game_is_named_by_its_format(void) {
    stored_as_chd();
    format = SKIFF_ROMM_FORMAT_CSO;
    assert_planned("games:/Game.cso", 0, 0);
    format = SKIFF_ROMM_FORMAT_ISO;
    assert_planned("games:/Game.iso", 0, 0);
    TEST_PRINTF("a CSO copied there by hand is never replaced");
    format = SKIFF_ROMM_FORMAT_CSO;
    put_file_of("games:/Game.cso", 3);
    assert_planned("games:/Game [12].cso", 1, 0);
}

static void test_a_format_the_file_does_not_take_is_refused(void) {
    stored_as_chd();
    TEST_PRINTF("a CHD as stored: the PSP cannot run it");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
    TEST_ASSERT_EQUAL_STRING("", plan.logical_path);
    TEST_PRINTF("an ISO converted: Skiff downloads it as RomM stores it");
    snprintf(file.file_name, sizeof file.file_name, "Game.iso");
    format = SKIFF_ROMM_FORMAT_CSO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
    TEST_PRINTF("a CHD as a format out of range");
    stored_as_chd();
    format = SKIFF_ROMM_FORMAT_COUNT;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
}

static void test_skiffs_converted_copy_is_replaced_in_its_format_only(void) {
    stored_as_chd();
    skiff_install_record record = record_of(ROM_ID, "Game.chd", "games:/Game.cso");
    record.size = 5;
    record.has_source = 1;
    record.source_size = GAME_SIZE;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    put_file_of("games:/Game.cso", 5);
    format = SKIFF_ROMM_FORMAT_CSO;
    assert_planned("games:/Game.cso", 0, 1);
    TEST_ASSERT_EQUAL_UINT64(5, plan.own_size);
    TEST_PRINTF("asked for as ZSO, the CSO is not a copy of that: it stays");
    format = SKIFF_ROMM_FORMAT_ZSO;
    assert_planned("games:/Game.zso", 0, 0);
}

/* ---- PS1 games: a folder each in PSP/GAME ---- */

#define PS1_DISC "Game (USA).chd"
#define PS1_EBOOT "ps1games:/Game (USA)/EBOOT.PBP"
#define PS1_EBOOT_WITH_ID "ps1games:/Game (USA) [12]/EBOOT.PBP"

/* RomM stores the PS1 game as a CHD, which Skiff asks for as an EBOOT. */
static void a_ps1_disc(void) {
    installer = ps1;
    snprintf(rom.fs_name, sizeof rom.fs_name, PS1_DISC);
    snprintf(file.file_name, sizeof file.file_name, PS1_DISC);
    format = SKIFF_ROMM_FORMAT_PBP;
}

static void make_folder(const char *logical) {
    char path[SKIFF_STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_resolve(&roots, logical, path, sizeof path));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_mkdirs(posix, path));
    TEST_PRINTF("folder on the Memory Stick: %s", logical);
}

static void test_the_ps1_installer_takes_eboots_and_chd_discs(void) {
    TEST_ASSERT_EQUAL_PTR(ps1, skiff_install_find_installer("PSX"));
    TEST_ASSERT_EQUAL_STRING(SKIFF_STORAGE_ROOT_PS1_GAMES, ps1->target_dir);
    TEST_ASSERT_EQUAL_STRING("EBOOT.PBP", ps1->folder_file_name);
    TEST_ASSERT_NULL(psp->folder_file_name);
    a_ps1_disc();
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_CONVERSION, skiff_install_check(ps1, &rom, &file));
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).PBP");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_SUPPORTED, skiff_install_check(ps1, &rom, &file));
    TEST_PRINTF("a cue sheet converts too (RomM finds its tracks beside it); a track alone is "
                "nothing, and an .iso has lost its raw sectors");
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).cue");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_CONVERSION, skiff_install_check(ps1, &rom, &file));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ROMM_FORMAT_PBP,
        skiff_install_format_for(ps1, "Game (USA).CUE", SKIFF_INSTALL_ANY_FORMAT));
    TEST_PRINTF("a playlist is a ROM of its own when its discs sit beside it at the platform's top "
                "level, and RomM refuses to convert it there; a PSP game is never one");
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).M3U");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LONE_PLAYLIST, skiff_install_check(ps1, &rom, &file));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION, skiff_install_check(psp, &rom, &file));
    TEST_ASSERT_NULL(psp->playlist_extensions);
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).bin");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION, skiff_install_check(ps1, &rom, &file));
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION, skiff_install_check(ps1, &rom, &file));

    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_PBP,
                          skiff_install_format_for(ps1, PS1_DISC, SKIFF_INSTALL_ANY_FORMAT));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_PBP,
                          skiff_install_format_for(ps1, PS1_DISC, OFFERS(SKIFF_ROMM_FORMAT_PBP)));
    TEST_PRINTF("a RomM that offers no EBOOT for the disc, and a PSP game stored as CHD");
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_STORED,
                          skiff_install_format_for(ps1, PS1_DISC, OFFERS(SKIFF_ROMM_FORMAT_CSO)));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_STORED,
                          skiff_install_format_for(psp, "Game.chd", OFFERS(SKIFF_ROMM_FORMAT_PBP)));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ROMM_FORMAT_STORED,
        skiff_install_format_for(ps1, "Game (USA).pbp", SKIFF_INSTALL_ANY_FORMAT));
}

/* ---- A PS1 disc stored as a cue sheet with its tracks: a ROM of several files ---- */

#define CUE_SHEET "Game (USA).cue"
#define CUE_SHEET_ID 48U
#define CUE_ROM_BYTES 700000U
#define CUE_ROM_CRC32 0x1234abcdU

static void add_file(skiff_romm_rom *several, uint64_t id, const char *name, uint64_t size) {
    skiff_romm_file *added = &several->files[several->stored_count++];
    several->file_count = several->stored_count;
    added->id = id;
    snprintf(added->file_name, sizeof added->file_name, "%s", name);
    added->size = size;
    added->has_crc32 = 1;
    added->crc32 = (uint32_t)id;
    TEST_PRINTF("file %llu: %s, %llu bytes", (unsigned long long)id, name,
                (unsigned long long)size);
}

/* RomM's folder of a data track, an audio track and their sheet (which sorts last). */
static void a_cue_rom(skiff_romm_rom *several) {
    memset(several, 0, sizeof *several);
    several->summary = rom;
    several->summary.multiple_files = 1;
    several->summary.size = CUE_ROM_BYTES;
    several->summary.has_crc32 = 1;
    several->summary.crc32 = CUE_ROM_CRC32;
    add_file(several, 46, "Game (USA) (Track 1).bin", 600000);
    add_file(several, 47, "Game (USA) (Track 2).bin", 99900);
    add_file(several, CUE_SHEET_ID, CUE_SHEET, 100);
}

static void test_a_cue_sheet_stands_for_a_ps1_disc_of_several_files(void) {
    static skiff_romm_rom several;
    a_cue_rom(&several);
    skiff_romm_file entry;
    TEST_ASSERT_TRUE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_PRINTF("entry: %s, id %llu, %llu bytes", entry.file_name, (unsigned long long)entry.id,
                (unsigned long long)entry.size);
    TEST_ASSERT_EQUAL_STRING(CUE_SHEET, entry.file_name);
    TEST_ASSERT_EQUAL_UINT64(CUE_SHEET_ID, entry.id);
    TEST_PRINTF("with the whole ROM's size and CRC-32: that is what RomM converts");
    TEST_ASSERT_EQUAL_UINT64(CUE_ROM_BYTES, entry.size);
    TEST_ASSERT_TRUE(entry.has_crc32);
    TEST_ASSERT_EQUAL_HEX32(CUE_ROM_CRC32, entry.crc32);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_CONVERSION,
                          skiff_install_check(ps1, &several.summary, &entry));

    TEST_PRINTF("it gets the folder its name gives, like any PS1 game");
    installer = ps1;
    rom = several.summary;
    file = entry;
    format = SKIFF_ROMM_FORMAT_PBP;
    assert_planned(PS1_EBOOT, 0, 0);

    TEST_PRINTF("a track is not a sheet, and the PSP installer has none");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_MULTIPLE_FILES,
                          skiff_install_check(ps1, &several.summary, &several.files[0]));
    TEST_ASSERT_FALSE(skiff_install_entry_file(psp, &several, &entry));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_MULTIPLE_FILES,
                          skiff_install_check(psp, &several.summary, &several.files[2]));
}

/* ---- A PS1 game of several discs: a folder with its .m3u playlist ---- */

#define PLAYLIST "Game (USA).m3u"
#define PLAYLIST_ID 60U

/* Asserts several installs from its playlist, with the whole ROM's size and CRC-32, into the
 * folder the playlist's name gives. */
static void assert_installs_from_playlist(const skiff_romm_rom *several) {
    skiff_romm_file entry;
    TEST_ASSERT_TRUE(skiff_install_entry_file(ps1, several, &entry));
    TEST_PRINTF("entry: %s, id %llu, %llu bytes", entry.file_name, (unsigned long long)entry.id,
                (unsigned long long)entry.size);
    TEST_ASSERT_EQUAL_STRING(PLAYLIST, entry.file_name);
    TEST_ASSERT_EQUAL_UINT64(PLAYLIST_ID, entry.id);
    TEST_ASSERT_EQUAL_UINT64(several->summary.size, entry.size);
    TEST_ASSERT_EQUAL_HEX32(several->summary.crc32, entry.crc32);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_CONVERSION,
                          skiff_install_check(ps1, &several->summary, &entry));
    TEST_ASSERT_EQUAL_INT(SKIFF_ROMM_FORMAT_PBP,
                          skiff_install_format_for(ps1, entry.file_name, SKIFF_INSTALL_ANY_FORMAT));
    installer = ps1;
    rom = several->summary;
    file = entry;
    format = SKIFF_ROMM_FORMAT_PBP;
    assert_planned(PS1_EBOOT, 0, 0);
}

static void test_a_playlist_stands_for_a_ps1_game_of_several_discs(void) {
    static skiff_romm_rom several;
    TEST_PRINTF("two discs as cue sheets: a sheet each, so the playlist stands for the game");
    a_cue_rom(&several);
    add_file(&several, 49, "Game (USA) (Disc 2) (Track 1).bin", 600000);
    add_file(&several, 50, "Game (USA) (Disc 2).cue", 100);
    add_file(&several, PLAYLIST_ID, PLAYLIST, 60);
    assert_installs_from_playlist(&several);

    TEST_PRINTF("one cue sheet and a separate CHD need the playlist to include both discs");
    a_cue_rom(&several);
    add_file(&several, 50, "Game (USA) (Disc 2).CHD", 300000);
    skiff_romm_file partial;
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &partial));
    add_file(&several, PLAYLIST_ID, PLAYLIST, 60);
    assert_installs_from_playlist(&several);

    TEST_PRINTF("two discs as CHDs: no sheet at all");
    a_cue_rom(&several);
    several.stored_count = 0;
    several.file_count = 0;
    add_file(&several, 61, "Game (USA) (Disc 1).chd", 400000);
    add_file(&several, 62, "Game (USA) (Disc 2).chd", 300000);
    add_file(&several, PLAYLIST_ID, PLAYLIST, 60);
    assert_installs_from_playlist(&several);

    TEST_PRINTF("the PSP installer takes no playlist");
    skiff_romm_file entry;
    TEST_ASSERT_FALSE(skiff_install_entry_file(psp, &several, &entry));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_MULTIPLE_FILES,
                          skiff_install_check(psp, &several.summary, &several.files[2]));
    TEST_PRINTF("a disc of the folder is not the game's file");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_MULTIPLE_FILES,
                          skiff_install_check(ps1, &several.summary, &several.files[0]));
}

static void test_a_single_cue_sheet_wins_over_a_playlist(void) {
    static skiff_romm_rom several;
    skiff_romm_file entry;
    TEST_PRINTF("one disc with a playlist of it: the sheet, which RomM releases older than "
                "playlist conversion convert too");
    a_cue_rom(&several);
    add_file(&several, PLAYLIST_ID, PLAYLIST, 20);
    TEST_ASSERT_TRUE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_ASSERT_EQUAL_STRING(CUE_SHEET, entry.file_name);
    TEST_ASSERT_EQUAL_UINT64(CUE_SHEET_ID, entry.id);

    TEST_PRINTF("several discs with two playlists: neither is sure to list them all");
    a_cue_rom(&several);
    add_file(&several, 50, "Game (USA) (Disc 2).cue", 100);
    add_file(&several, PLAYLIST_ID, PLAYLIST, 60);
    add_file(&several, 63, "Game (USA) (Alt).m3u", 60);
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));

    TEST_PRINTF("a playlist whose id RomM did not give cannot be asked for");
    a_cue_rom(&several);
    add_file(&several, 50, "Game (USA) (Disc 2).cue", 100);
    add_file(&several, 0, PLAYLIST, 60);
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));
}

static void test_several_files_without_one_usable_sheet_have_no_entry_file(void) {
    static skiff_romm_rom several;
    skiff_romm_file entry;
    TEST_PRINTF("a game of two discs has a sheet each, and no playlist here");
    a_cue_rom(&several);
    add_file(&several, 49, "Game (USA) (Disc 2).cue", 100);
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_PRINTF("no sheet at all: a CHD with a patch beside it");
    memset(&several, 0, sizeof several);
    add_file(&several, 50, "Game (USA).chd", 600000);
    add_file(&several, 51, "Game (USA).sbi", 100);
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_PRINTF("a sheet whose id RomM did not give cannot be asked for");
    a_cue_rom(&several);
    several.files[2].id = 0;
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_PRINTF("more files than are kept: the sheet may be among those left out");
    a_cue_rom(&several);
    several.file_count = SKIFF_ROMM_FILES_MAX + 1;
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_PRINTF("no files, and NULL arguments");
    memset(&several, 0, sizeof several);
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, &entry));
    a_cue_rom(&several);
    TEST_ASSERT_FALSE(skiff_install_entry_file(NULL, &several, &entry));
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, NULL, &entry));
    TEST_ASSERT_FALSE(skiff_install_entry_file(ps1, &several, NULL));
    TEST_PRINTF("a ROM of one file installs from it as it is, sheet or not");
    memset(&several, 0, sizeof several);
    add_file(&several, 52, PS1_DISC, 600000);
    TEST_ASSERT_TRUE(skiff_install_entry_file(ps1, &several, &entry));
    TEST_ASSERT_EQUAL_STRING(PS1_DISC, entry.file_name);
    TEST_ASSERT_EQUAL_UINT64(600000, entry.size);
}

static void test_a_ps1_game_goes_into_a_folder_of_its_own(void) {
    a_ps1_disc();
    assert_planned(PS1_EBOOT, 0, 0);
    TEST_PRINTF("an EBOOT RomM stores goes to the same place, as stored");
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).pbp");
    format = SKIFF_ROMM_FORMAT_STORED;
    assert_planned(PS1_EBOOT, 0, 0);
    TEST_PRINTF("a dot in the name is part of the folder's name, not an extension");
    snprintf(file.file_name, sizeof file.file_name, "Game Vol. 2.chd");
    format = SKIFF_ROMM_FORMAT_PBP;
    assert_planned("ps1games:/Game Vol. 2/EBOOT.PBP", 0, 0);
    make_folder("ps1games:/Game Vol. 2");
    assert_planned("ps1games:/Game Vol. 2 [12]/EBOOT.PBP", 1, 0);
}

static void test_a_ps1_game_never_goes_into_a_folder_that_exists(void) {
    a_ps1_disc();
    TEST_PRINTF("even an empty one: Skiff did not make it");
    make_folder("ps1games:/Game (USA)");
    assert_planned(PS1_EBOOT_WITH_ID, 1, 0);
    make_folder("ps1games:/Game (USA) [12]");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_NAME_TAKEN, plan_download());
    TEST_ASSERT_EQUAL_STRING("", plan.logical_path);
}

static int queued_ps1_eboot(void *ctx, const char *logical) {
    (void)ctx;
    return strcmp(logical, PS1_EBOOT) == 0;
}

static void test_a_ps1_folder_promised_to_a_download_is_taken(void) {
    a_ps1_disc();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, plan_with(queued_ps1_eboot));
    TEST_ASSERT_EQUAL_STRING(PS1_EBOOT_WITH_ID, plan.logical_path);
    TEST_PRINTF("and one holding another download's partial files");
    put_file_of(PS1_EBOOT SKIFF_DOWNLOAD_PART_SUFFIX, 3);
    assert_planned(PS1_EBOOT_WITH_ID, 1, 0);
}

static void test_skiffs_own_ps1_eboot_is_replaced_in_its_folder(void) {
    a_ps1_disc();
    skiff_install_record record = record_of(ROM_ID, PS1_DISC, PS1_EBOOT);
    record.size = 5;
    record.has_source = 1;
    record.source_size = GAME_SIZE;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    put_file_of(PS1_EBOOT, 5);
    assert_planned(PS1_EBOOT, 0, 1);
    TEST_ASSERT_EQUAL_UINT64(5, plan.own_size);
    TEST_PRINTF("replaced outside Skiff since: no longer Skiff's, and its folder neither");
    put_file_of(PS1_EBOOT, 6);
    assert_planned(PS1_EBOOT_WITH_ID, 1, 0);
    TEST_PRINTF("another game's record there: taken");
    TEST_ASSERT_EQUAL_INT(1, skiff_install_manifest_forget(manifest, ROM_ID, PS1_DISC));
    add_record(OTHER_ROM_ID, "Other.chd", PS1_EBOOT);
    assert_planned(PS1_EBOOT_WITH_ID, 1, 0);
}

/* A finished download of file to the planned path, recorded as the app does. */
static void record_planned_ps1_eboot(uint32_t size) {
    put_file_of(plan.logical_path, size);
    skiff_install_record record = record_of(ROM_ID, file.file_name, plan.logical_path);
    record.size = size;
    record.has_source = 1;
    record.source_size = file.size;
    record.has_source_crc32 = file.has_crc32;
    record.source_crc32 = file.crc32;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
}

static void test_a_ps1_game_that_gains_a_disc_replaces_its_installed_copy(void) {
    static skiff_romm_rom several;
    installer = ps1;
    format = SKIFF_ROMM_FORMAT_PBP;
    a_cue_rom(&several);
    several.summary.id = ROM_ID;
    TEST_ASSERT_TRUE(skiff_install_entry_file(ps1, &several, &file));
    rom = several.summary;
    snprintf(file.file_name, sizeof file.file_name, "Game (USA) (Disc 1).cue");
    assert_planned("ps1games:/Game (USA) (Disc 1)/EBOOT.PBP", 0, 0);
    record_planned_ps1_eboot(5);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_INSTALLED, skiff_install_state_of(manifest, &rom));

    TEST_PRINTF("a second disc and a playlist arrive: another file stands for the same game");
    add_file(&several, 50, "Game (USA) (Disc 2).chd", 300000);
    add_file(&several, PLAYLIST_ID, PLAYLIST, 60);
    several.summary.size += 300060;
    several.summary.crc32 ^= 1;
    TEST_ASSERT_TRUE(skiff_install_entry_file(ps1, &several, &file));
    TEST_ASSERT_EQUAL_STRING(PLAYLIST, file.file_name);
    rom = several.summary;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_CHANGED, skiff_install_state_of(manifest, &rom));
    assert_planned("ps1games:/Game (USA) (Disc 1)/EBOOT.PBP", 0, 1);
    TEST_ASSERT_EQUAL_UINT64(5, plan.own_size);

    TEST_PRINTF("until the update finishes the old record stands, then only the new one does");
    TEST_ASSERT_NOT_NULL(skiff_install_manifest_find(manifest, ROM_ID, "Game (USA) (Disc 1).cue"));
    record_planned_ps1_eboot(9);
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
    TEST_ASSERT_NOT_NULL(skiff_install_manifest_find(manifest, ROM_ID, PLAYLIST));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_INSTALLED, skiff_install_state_of(manifest, &rom));

    TEST_PRINTF("a copy replaced outside Skiff is still left alone, whatever the file is called");
    snprintf(file.file_name, sizeof file.file_name, "Game (USA) (Rev 1).m3u");
    put_file_of("ps1games:/Game (USA) (Disc 1)/EBOOT.PBP", 6);
    assert_planned("ps1games:/Game (USA) (Rev 1)/EBOOT.PBP", 0, 0);
}

static void test_a_recorded_ps1_eboot_deleted_meanwhile_leaves_its_folder_to_the_player(void) {
    a_ps1_disc();
    add_record(ROM_ID, PS1_DISC, PS1_EBOOT);
    TEST_PRINTF("the whole folder deleted: the game goes back to its place");
    assert_planned(PS1_EBOOT, 0, 0);
    TEST_PRINTF("only the EBOOT deleted: what the folder still holds is not Skiff's");
    put_file("ps1games:/Game (USA)/NOTES.TXT");
    assert_planned(PS1_EBOOT_WITH_ID, 1, 0);
}

static void test_a_record_never_sends_a_ps1_game_outside_a_game_folder(void) {
    a_ps1_disc();
    TEST_PRINTF("Skiff's own EBOOT, a file straight in PSP/GAME, a file deeper, another name");
    static const char *const ELSEWHERE[] = {
        "ps1games:/Skiff/EBOOT.PBP",
        "ps1games:/EBOOT.PBP",
        "ps1games:/Game (USA)/Disc/EBOOT.PBP",
        "ps1games:/Game (USA)/PARAM.SFO",
        "games:/Game (USA).pbp",
    };
    for (size_t i = 0; i < sizeof ELSEWHERE / sizeof ELSEWHERE[0]; i++) {
        skiff_install_manifest_forget(manifest, ROM_ID, PS1_DISC);
        add_record(ROM_ID, PS1_DISC, ELSEWHERE[i]);
        put_file(ELSEWHERE[i]);
        TEST_ASSERT_EQUAL_STRING(skiff_err_name(SKIFF_OK), skiff_err_name(plan_download()));
        TEST_PRINTF("%s -> %s", ELSEWHERE[i], plan.logical_path);
        TEST_ASSERT_NOT_EQUAL(0, strcmp(ELSEWHERE[i], plan.logical_path));
        TEST_ASSERT_EQUAL_INT(0, plan.replaces_own);
    }
}

static void test_a_ps1_file_without_a_name_before_its_extension_is_refused(void) {
    a_ps1_disc();
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).pbp");
    TEST_PRINTF("an EBOOT as a format: Skiff downloads it as RomM stores it");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
    TEST_PRINTF("a disc as stored: the PSP cannot run a CHD");
    snprintf(file.file_name, sizeof file.file_name, PS1_DISC);
    format = SKIFF_ROMM_FORMAT_STORED;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, plan_download());
}

static void test_a_ps1_record_survives_the_manifest_and_reconcile(void) {
    skiff_install_record record = record_of(ROM_ID, PS1_DISC, PS1_EBOOT);
    record.has_source = 1;
    record.source_size = 7;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    put_file(PS1_EBOOT);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    const skiff_install_record *read = skiff_install_manifest_find(manifest, ROM_ID, PS1_DISC);
    TEST_ASSERT_NOT_NULL(read);
    TEST_ASSERT_EQUAL_STRING(PS1_EBOOT, read->path);
    size_t forgotten = 9;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_reconcile(manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(0, forgotten);
    TEST_PRINTF("its EBOOT deleted from the XMB: the record goes");
    char path[SKIFF_STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_resolve(&roots, PS1_EBOOT, path, sizeof path));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_remove(posix, path));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_reconcile(manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(1, forgotten);
}

/* ---- Systems the PSP plays through emulators ---- */

#define NES_ROM "Game (USA).nes"
#define NES_TARGET "roms:/nes/Game (USA).nes"

/* RomM stores an NES game as a .nes file. */
static void an_nes_cartridge(void) {
    installer = skiff_install_find_installer("nes");
    TEST_ASSERT_NOT_NULL(installer);
    snprintf(rom.fs_name, sizeof rom.fs_name, NES_ROM);
    snprintf(file.file_name, sizeof file.file_name, NES_ROM);
    format = SKIFF_ROMM_FORMAT_STORED;
}

static void test_each_emulated_system_takes_its_cartridges_into_its_own_folder(void) {
    static const struct {
        const char *slug;
        const char *folder;
        const char *file_name;
    } SYSTEMS[] = {
        {"nes", "roms:/nes", "Game.NES"},   {"snes", "roms:/snes", "Game.sfc"},
        {"snes", "roms:/snes", "Game.smc"}, {"gb", "roms:/gb", "Game.gb"},
        {"gbc", "roms:/gbc", "Game.gbc"},   {"gba", "roms:/gba", "Game.gba"},

    };
    for (size_t i = 0; i < sizeof SYSTEMS / sizeof SYSTEMS[0]; i++) {
        const skiff_installer *system = skiff_install_find_installer(SYSTEMS[i].slug);
        TEST_PRINTF("%s: %s into %s", SYSTEMS[i].slug, SYSTEMS[i].file_name, SYSTEMS[i].folder);
        TEST_ASSERT_NOT_NULL(system);
        TEST_ASSERT_EQUAL_STRING(SYSTEMS[i].folder, system->target_dir);
        TEST_ASSERT_NULL(system->folder_file_name);
        snprintf(file.file_name, sizeof file.file_name, "%s", SYSTEMS[i].file_name);
        TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_SUPPORTED, skiff_install_check(system, &rom, &file));
        TEST_ASSERT_EQUAL_INT(
            SKIFF_ROMM_FORMAT_STORED,
            skiff_install_format_for(system, file.file_name, SKIFF_INSTALL_ANY_FORMAT));
    }
    TEST_PRINTF("a .zip is unpacked (its largest file is the game RomM hashed); another system's "
                "cartridge, another archive, a disc image: none of them");
    an_nes_cartridge();
    snprintf(file.file_name, sizeof file.file_name, "Game.ZIP");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NEEDS_UNPACKING,
                          skiff_install_check(installer, &rom, &file));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ROMM_FORMAT_STORED,
        skiff_install_format_for(installer, file.file_name, SKIFF_INSTALL_ANY_FORMAT));
    snprintf(file.file_name, sizeof file.file_name, "Game.sfc");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION,
                          skiff_install_check(installer, &rom, &file));
    snprintf(file.file_name, sizeof file.file_name, "Game.7z");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION,
                          skiff_install_check(installer, &rom, &file));
    snprintf(file.file_name, sizeof file.file_name, "Game.chd");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_UNKNOWN_EXTENSION,
                          skiff_install_check(installer, &rom, &file));
    TEST_PRINTF("a folder of several files is not a cartridge");
    snprintf(file.file_name, sizeof file.file_name, NES_ROM);
    rom.multiple_files = 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_MULTIPLE_FILES,
                          skiff_install_check(installer, &rom, &file));
}

static void test_the_installer_table_is_walked_psp_first_to_its_end(void) {
    TEST_ASSERT_EQUAL_PTR(psp, skiff_install_installer_at(0));
    TEST_ASSERT_EQUAL_PTR(ps1, skiff_install_installer_at(1));
    size_t count = 0;
    while (skiff_install_installer_at(count) != NULL) {
        TEST_PRINTF("installer %zu: %s into %s", count,
                    skiff_install_installer_at(count)->romm_platform_slug,
                    skiff_install_installer_at(count)->target_dir);
        count++;
    }
    TEST_ASSERT_EQUAL_size_t(7, count);
    TEST_ASSERT_NULL(skiff_install_installer_at((size_t)-1));
}

static void test_an_nes_game_goes_to_its_safe_name_in_its_systems_folder(void) {
    an_nes_cartridge();
    assert_planned(NES_TARGET, 0, 0);
    TEST_PRINTF("a cartridge copied there by hand is never replaced");
    put_file(NES_TARGET);
    assert_planned("roms:/nes/Game (USA) [12].nes", 1, 0);
}

static void test_a_zipped_cartridge_is_named_for_the_game_it_unpacks_to(void) {
    an_nes_cartridge();
    snprintf(rom.fs_name, sizeof rom.fs_name, "Game (USA).zip");
    snprintf(file.file_name, sizeof file.file_name, "Game (USA).zip");
    TEST_PRINTF("the zip's name with the system's extension, where any emulator opens it");
    assert_planned(NES_TARGET, 0, 0);
    TEST_PRINTF("a game copied there by hand is never replaced, nor one being unpacked");
    put_file(NES_TARGET SKIFF_UNPACK_SUFFIX);
    assert_planned("roms:/nes/Game (USA) [12].nes", 1, 0);
    TEST_PRINTF("the same zip as a CSO for the PSP: not something RomM converts");
    skiff_install_plan converted;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_plan_download(installer, &rom, &file, SKIFF_ROMM_FORMAT_CSO,
                                                      &roots, manifest, &storage.base, NULL, NULL,
                                                      &converted));
}

static void test_a_job_knows_what_its_unpacked_game_may_be_called(void) {
    char list[32];
    const skiff_installer *snes = skiff_install_find_installer("snes");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_unpack_extensions(snes, "Game.zip", list, sizeof list));
    TEST_PRINTF("SNES: '%s'", list);
    TEST_ASSERT_EQUAL_STRING(".sfc .smc", list);
    TEST_ASSERT_TRUE(skiff_install_unpacks(snes, "Game.zip"));
    TEST_PRINTF("a cartridge as stored, and a PSP game, unpack nothing");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_unpack_extensions(snes, "Game.sfc", list, sizeof list));
    TEST_ASSERT_EQUAL_STRING("", list);
    const skiff_installer *psp_installer = skiff_install_find_installer("psp");
    TEST_ASSERT_FALSE(skiff_install_unpacks(psp_installer, "Game.zip"));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_unpack_extensions(psp_installer, "Game.zip", list, sizeof list));
    TEST_ASSERT_EQUAL_STRING("", list);
    TEST_PRINTF("a list that does not fit is refused whole");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_BUFFER_TOO_SMALL,
                          skiff_install_unpack_extensions(snes, "Game.zip", list, 6));
    TEST_ASSERT_EQUAL_STRING("", list);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_unpack_extensions(NULL, "Game.zip", list, sizeof list));
    TEST_ASSERT_FALSE(skiff_install_unpacks(NULL, "Game.zip"));
}

static void test_a_zipped_game_is_reckoned_beside_its_zip(void) {
    TEST_PRINTF(
        "a 1 MB zip: %llu bytes reckoned while it unpacks",
        (unsigned long long)skiff_install_needed_bytes(1000000, SKIFF_ROMM_FORMAT_STORED, 1));
    TEST_ASSERT_EQUAL_UINT64(1000000ULL * SKIFF_INSTALL_UNPACKED_PERCENT / 100U,
                             skiff_install_needed_bytes(1000000, SKIFF_ROMM_FORMAT_STORED, 1));
    TEST_ASSERT_EQUAL_UINT64(1000000,
                             skiff_install_needed_bytes(1000000, SKIFF_ROMM_FORMAT_STORED, 0));
    TEST_ASSERT_EQUAL_UINT64(skiff_install_expected_bytes(1000000, SKIFF_ROMM_FORMAT_CSO),
                             skiff_install_needed_bytes(1000000, SKIFF_ROMM_FORMAT_CSO, 0));
    TEST_PRINTF("never more than FAT32 holds");
    TEST_ASSERT_EQUAL_UINT64(
        SKIFF_STORAGE_MAX_FILE_BYTES,
        skiff_install_needed_bytes(SKIFF_STORAGE_MAX_FILE_BYTES, SKIFF_ROMM_FORMAT_STORED, 1));
}

static void test_an_nes_record_survives_the_manifest_and_reconcile(void) {
    skiff_install_record record = record_of(ROM_ID, NES_ROM, NES_TARGET);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    put_file(NES_TARGET);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    const skiff_install_record *read = skiff_install_manifest_find(manifest, ROM_ID, NES_ROM);
    TEST_ASSERT_NOT_NULL(read);
    TEST_ASSERT_EQUAL_STRING(NES_TARGET, read->path);
    size_t forgotten = 9;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_reconcile(manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(0, forgotten);
    TEST_PRINTF("Skiff's own copy keeps its place when RomM's file is downloaded again");
    an_nes_cartridge();
    assert_planned(NES_TARGET, 0, 1);
}

/* ---- Library status ---- */

static void test_the_library_shows_installed_and_changed_games(void) {
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NOT_INSTALLED, skiff_install_state_of(manifest, &rom));
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_INSTALLED, skiff_install_state_of(manifest, &rom));
    rom.size = GAME_SIZE + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_CHANGED, skiff_install_state_of(manifest, &rom));
    rom.size = GAME_SIZE;
    rom.crc32 = GAME_CRC32 + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_CHANGED, skiff_install_state_of(manifest, &rom));
    TEST_PRINTF("without a CRC-32 on one side, the size decides");
    rom.has_crc32 = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_INSTALLED, skiff_install_state_of(manifest, &rom));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NOT_INSTALLED, skiff_install_state_of(NULL, &rom));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NOT_INSTALLED, skiff_install_state_of(manifest, NULL));
}

/* A CSO RomM converted from this ROM's CHD: the CSO's size and CRC-32, and RomM's file's. */
static skiff_install_record converted_record(void) {
    skiff_install_record record = record_of(ROM_ID, "Game.chd", "games:/Game.cso");
    record.size = GAME_SIZE / 2;
    record.crc32 = GAME_CRC32 ^ 0xFFU;
    record.has_source = 1;
    record.source_size = GAME_SIZE;
    record.has_source_crc32 = 1;
    record.source_crc32 = GAME_CRC32;
    return record;
}

static void test_a_converted_game_is_compared_by_the_file_romm_converted(void) {
    const skiff_install_record record = converted_record();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    TEST_PRINTF("RomM lists its CHD as it was: installed, though the CSO differs in size and CRC");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_INSTALLED, skiff_install_state_of(manifest, &rom));
    rom.crc32 = GAME_CRC32 + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_CHANGED, skiff_install_state_of(manifest, &rom));
    rom.crc32 = GAME_CRC32;
    rom.size = GAME_SIZE + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_CHANGED, skiff_install_state_of(manifest, &rom));
    TEST_PRINTF("a source without a CRC-32: the size decides");
    skiff_install_record no_crc = converted_record();
    no_crc.has_source_crc32 = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &no_crc));
    rom.size = GAME_SIZE;
    rom.crc32 = GAME_CRC32 + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_INSTALLED, skiff_install_state_of(manifest, &rom));
    TEST_PRINTF("and Skiff's own copy is the CSO: kept at startup while it is the CSO's size");
    put_file_of("games:/Game.cso", record.size);
    size_t forgotten = 0;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_reconcile(manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(0, forgotten);
}

/* ---- The manifest ---- */

static void test_a_converted_record_round_trips_with_its_source(void) {
    const skiff_install_record record = converted_record();
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    skiff_install_record no_crc = record_of(OTHER_ROM_ID, "Other.chd", "games:/Other.zso");
    no_crc.has_source = 1;
    no_crc.source_size = 9;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &no_crc));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    char text[TEXT_MAX];
    read_manifest(text, sizeof text);
    TEST_PRINTF("installed.json: %s", text);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"source\":{\"size\":"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"source\":{\"size\":9}"));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    const skiff_install_record *first = skiff_install_manifest_find_rom(manifest, ROM_ID);
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_EQUAL_UINT64(GAME_SIZE / 2, first->size);
    TEST_ASSERT_EQUAL_HEX32(GAME_CRC32 ^ 0xFFU, first->crc32);
    TEST_ASSERT_TRUE(first->has_source);
    TEST_ASSERT_EQUAL_UINT64(GAME_SIZE, first->source_size);
    TEST_ASSERT_TRUE(first->has_source_crc32);
    TEST_ASSERT_EQUAL_HEX32(GAME_CRC32, first->source_crc32);
    const skiff_install_record *second = skiff_install_manifest_find_rom(manifest, OTHER_ROM_ID);
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_TRUE(second->has_source);
    TEST_ASSERT_FALSE(second->has_source_crc32);
    TEST_PRINTF("a file downloaded as stored has no source");
    add_record(OTHER_ROM_ID, "Other.iso", "games:/Other.iso");
    const skiff_install_record *stored =
        skiff_install_manifest_find(manifest, OTHER_ROM_ID, "Other.iso");
    TEST_ASSERT_NOT_NULL(stored);
    TEST_ASSERT_FALSE(stored->has_source);
}

static void test_the_manifest_round_trips_through_the_memory_stick(void) {
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NO_MANIFEST, load());
    add_record(ROM_ID, "Caf\xC3\xA9 \"Quoted\" \\.iso", "games:/Caf\xC3\xA9 _Quoted_ _.iso");
    skiff_install_record no_crc = record_of(OTHER_ROM_ID, "Other.cso", "games:/Other.cso");
    no_crc.has_crc32 = 0;
    no_crc.crc32 = 0;
    no_crc.installed_ms = 0;
    no_crc.size = SKIFF_STORAGE_MAX_FILE_BYTES;
    strcpy(no_crc.title, "Open Water");
    strcpy(no_crc.system, "psp");
    strcpy(no_crc.cover, "/assets/romm/resources/cover.png?t=42");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &no_crc));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    char text[TEXT_MAX];
    read_manifest(text, sizeof text);
    TEST_PRINTF("installed.json: %s", text);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"crc32\":\"0a1b2c3d\""));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(2, manifest->count);
    const skiff_install_record *first =
        skiff_install_manifest_find(manifest, ROM_ID, "Caf\xC3\xA9 \"Quoted\" \\.iso");
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_EQUAL_STRING("games:/Caf\xC3\xA9 _Quoted_ _.iso", first->path);
    TEST_ASSERT_EQUAL_UINT64(GAME_SIZE, first->size);
    TEST_ASSERT_TRUE(first->has_crc32);
    TEST_ASSERT_EQUAL_HEX32(GAME_CRC32, first->crc32);
    TEST_ASSERT_EQUAL_INT64(INSTALLED_MS, first->installed_ms);
    const skiff_install_record *second = skiff_install_manifest_find_rom(manifest, OTHER_ROM_ID);
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_FALSE(second->has_crc32);
    TEST_ASSERT_EQUAL_UINT64(SKIFF_STORAGE_MAX_FILE_BYTES, second->size);
    TEST_ASSERT_EQUAL_STRING(no_crc.title, second->title);
    TEST_ASSERT_EQUAL_STRING(no_crc.system, second->system);
    TEST_ASSERT_EQUAL_STRING(no_crc.cover, second->cover);
    TEST_ASSERT_EQUAL_STRING("", first->title);
    TEST_ASSERT_EQUAL_PTR(second, skiff_install_manifest_find_path(manifest, "GAMES:/other.CSO"));
}

static void test_a_name_with_a_literal_backslash_u0000_round_trips(void) {
    add_record(ROM_ID, "Odd \\u0000 name.iso", "games:/Odd _u0000 name.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_NOT_NULL(skiff_install_manifest_find(manifest, ROM_ID, "Odd \\u0000 name.iso"));
}

static void test_unknown_fields_are_ignored(void) {
    write_manifest("{\"version\":1,\"future\":[1,2],\"installed\":[{\"rom_id\":12,"
                   "\"file_name\":\"Game.iso\",\"path\":\"games:/Game.iso\",\"size\":5,"
                   "\"cover\":\"x.png\"}]}\n");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
    TEST_ASSERT_EQUAL_INT64(0, manifest->records[0].installed_ms);
}

static void test_a_damaged_manifest_loads_empty_and_is_replaced_on_save(void) {
    const char *damaged[] = {
        "{\"version\":1,\"installed\":[",
        "not json",
        "{\"version\":2,\"installed\":[]}",
        "{\"version\":1,\"installed\":[]} trailing",
        "{\"version\":1,\"installed\":[{\"rom_id\":12,\"file_name\":\"a.iso\",\"path\":"
        "\"ms0:/ISO/a.iso\",\"size\":1}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1000000000000000,\"file_name\":\"a.iso\","
        "\"path\":\"games:/a.iso\",\"size\":1}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.iso\",\"path\":"
        "\"games:/a.iso\",\"size\":4294967296}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.iso\",\"path\":"
        "\"games:/a.iso\",\"size\":1,\"crc32\":\"xyz\"}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.chd\",\"path\":"
        "\"games:/a.cso\",\"size\":1,\"source\":5}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.chd\",\"path\":"
        "\"games:/a.cso\",\"size\":1,\"source\":{\"crc32\":\"0a1b2c3d\"}}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.chd\",\"path\":"
        "\"games:/a.cso\",\"size\":1,\"source\":{\"size\":2,\"crc32\":\"xyz\"}}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a\\u0000b.iso\",\"path\":"
        "\"games:/a.iso\",\"size\":1}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"path\":\"games:/a.iso\",\"size\":1}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.iso\",\"path\":"
        "\"games:/a.iso\",\"size\":1},{\"rom_id\":2,\"file_name\":\"b.iso\",\"path\":"
        "\"GAMES:/A.ISO\",\"size\":1}]}",
        "{\"version\":1,\"installed\":[{\"rom_id\":1,\"file_name\":\"a.iso\",\"path\":"
        "\"games:/a.iso\",\"size\":1},{\"rom_id\":1,\"file_name\":\"a.iso\",\"path\":"
        "\"games:/b.iso\",\"size\":1}]}",
    };
    for (size_t i = 0; i < sizeof damaged / sizeof damaged[0]; i++) {
        TEST_PRINTF("damaged: %s", damaged[i]);
        write_manifest(damaged[i]);
        TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_DAMAGED, load());
        TEST_ASSERT_EQUAL_size_t(0, manifest->count);
    }
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
}

/* The whole file at path, or NULL when there is none (free it). */
static char *file_text(const char *path) {
    char *text = malloc(SKIFF_INSTALL_MANIFEST_BYTES_MAX + 1);
    TEST_ASSERT_NOT_NULL(text);
    size_t length = 0;
    skiff_file *opened = NULL;
    if (skiff_storage_open(&storage.base, path, SKIFF_FILE_READ, 0, &opened) != SKIFF_OK) {
        free(text);
        return NULL;
    }
    size_t got = 0;
    do {
        TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                              skiff_file_read(opened, text + length,
                                              SKIFF_INSTALL_MANIFEST_BYTES_MAX - length, &got));
        length += got;
    } while (got > 0 && length < SKIFF_INSTALL_MANIFEST_BYTES_MAX);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_file_close(opened));
    text[length] = '\0';
    return text;
}

static void test_a_damaged_manifest_is_kept_aside_not_overwritten(void) {
    char kept_path[sizeof manifest_path + sizeof SKIFF_INSTALL_DAMAGED_SUFFIX];
    snprintf(kept_path, sizeof kept_path, "%s" SKIFF_INSTALL_DAMAGED_SUFFIX, manifest_path);
    TEST_PRINTF("a manifest Skiff cannot read may still hold records: it is moved, not lost");
    write_manifest("{\"version\":2,\"installed\":[]}");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_DAMAGED, load());
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    char *kept = file_text(kept_path);
    TEST_ASSERT_NOT_NULL(kept);
    TEST_ASSERT_EQUAL_STRING("{\"version\":2,\"installed\":[]}", kept);
    free(kept);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
    TEST_PRINTF("later saves replace the manifest as usual and leave the kept copy alone");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    kept = file_text(kept_path);
    TEST_ASSERT_EQUAL_STRING("{\"version\":2,\"installed\":[]}", kept);
    free(kept);
}

static void test_a_damaged_manifest_that_cannot_be_moved_is_not_overwritten(void) {
    write_manifest("not json");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_DAMAGED, load());
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    storage.fail_suffix = SKIFF_INSTALL_MANIFEST_NAME;
    storage.rename_error = SKIFF_ERR_STORAGE_IO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    storage.rename_error = SKIFF_OK;
    char *text = file_text(manifest_path);
    TEST_ASSERT_EQUAL_STRING("not json", text);
    free(text);
    TEST_PRINTF("once the move works, the save goes through");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
}

static void test_a_manifest_too_large_or_too_dense_is_damaged(void) {
    char *big = malloc(SKIFF_INSTALL_MANIFEST_BYTES_MAX + 2);
    TEST_ASSERT_NOT_NULL(big);
    memset(big, ' ', SKIFF_INSTALL_MANIFEST_BYTES_MAX + 1);
    big[SKIFF_INSTALL_MANIFEST_BYTES_MAX + 1] = '\0';
    write_manifest(big);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_DAMAGED, load());
    TEST_PRINTF("a small file made of nothing but structure is refused before cJSON parses it");
    size_t used = 0;
    used += (size_t)snprintf(big, 64, "{\"version\":1,\"installed\":[],\"x\":[");
    while (used < (size_t)SKIFF_INSTALL_RECORDS_MAX * 64) {
        big[used++] = '[';
    }
    big[used] = '\0';
    write_manifest(big);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_DAMAGED, load());
    free(big);
}

static void test_the_manifest_holds_at_most_its_cap(void) {
    for (uint64_t i = 1; i <= SKIFF_INSTALL_RECORDS_MAX; i++) {
        char name[32];
        char logical[48];
        snprintf(name, sizeof name, "Game %llu.iso", (unsigned long long)i);
        snprintf(logical, sizeof logical, "games:/%s", name);
        const skiff_install_record record = record_of(i, name, logical);
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    }
    TEST_PRINTF("%zu records", manifest->count);
    skiff_install_record extra =
        record_of(SKIFF_INSTALL_RECORDS_MAX + 1, "Extra.iso", "games:/Extra.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_BUFFER_TOO_SMALL,
                          skiff_install_manifest_record(manifest, &extra));
    TEST_PRINTF("replacing a record still works when full");
    skiff_install_record again = record_of(1, "Game 1.iso", "games:/Game 1.iso");
    again.size = 7;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &again));
    TEST_ASSERT_EQUAL_UINT64(7, skiff_install_manifest_find_rom(manifest, 1)->size);
    TEST_PRINTF("a full manifest with long-ish names fits its byte cap");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(SKIFF_INSTALL_RECORDS_MAX, manifest->count);
}

static void test_a_full_manifest_of_the_longest_names_still_saves(void) {
    TEST_PRINTF("names of quotes and backslashes, each written twice in JSON");
    for (uint64_t i = 0; i < SKIFF_INSTALL_RECORDS_MAX; i++) {
        skiff_install_record record;
        memset(&record, 0, sizeof record);
        record.rom_id = SKIFF_INSTALL_ROM_ID_MAX - i;
        memset(record.title, '"', sizeof record.title - 1);
        memset(record.cover, 'x', sizeof record.cover - 1);
        strcpy(record.system, "psp");
        int used =
            snprintf(record.file_name, sizeof record.file_name, "%04llu", (unsigned long long)i);
        memset(record.file_name + used, '"', sizeof record.file_name - 1 - (size_t)used);
        used = snprintf(record.path, sizeof record.path, "games:/%04llu", (unsigned long long)i);
        memset(record.path + used, '\\', sizeof record.path - 1 - (size_t)used);
        record.size = SKIFF_STORAGE_MAX_FILE_BYTES;
        record.has_crc32 = 1;
        record.installed_ms = INSTALLED_MS;
        /* Converted, from a source as large as a JSON integer stays exact. */
        record.has_source = 1;
        record.source_size = (uint64_t)1 << 52;
        record.has_source_crc32 = 1;
        TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_install_manifest_record(manifest, &record));
    }
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    uint64_t size = 0;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_storage_size(posix, manifest_path, &size));
    TEST_PRINTF("installed.json: %llu bytes", (unsigned long long)size);
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(SKIFF_INSTALL_RECORDS_MAX, manifest->count);
}

static void test_recording_replaces_the_rom_file_and_whatever_was_at_its_path(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game [12].iso");
    add_record(OTHER_ROM_ID, "Old.iso", "games:/Game.iso");
    TEST_PRINTF("ROM 12 is installed again at Game.iso, replacing ROM 34's file there");
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
    TEST_ASSERT_EQUAL_STRING("games:/Game.iso",
                             skiff_install_manifest_find_rom(manifest, ROM_ID)->path);
    TEST_ASSERT_NULL(skiff_install_manifest_find_rom(manifest, OTHER_ROM_ID));
    add_record(OTHER_ROM_ID, "Other.iso", "games:/GAME.ISO");
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
    TEST_ASSERT_EQUAL_UINT64(OTHER_ROM_ID, manifest->records[0].rom_id);
}

static void test_records_are_checked(void) {
    skiff_install_record bad = record_of(ROM_ID, "Game.iso", "ms0:/ISO/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_record(manifest, &bad));
    bad = record_of(ROM_ID, "", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_record(manifest, &bad));
    bad = record_of(SKIFF_INSTALL_ROM_ID_MAX + 1, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_record(manifest, &bad));
    bad = record_of(ROM_ID, "Game.iso", "games:/");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_record(manifest, &bad));
    bad = record_of(ROM_ID, "Game.iso", "games:/Game.iso");
    bad.size = SKIFF_STORAGE_MAX_FILE_BYTES + 1;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_record(manifest, &bad));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_record(manifest, NULL));
    TEST_ASSERT_EQUAL_size_t(0, manifest->count);
}

static void test_forgetting_a_record(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    add_record(OTHER_ROM_ID, "Other.iso", "games:/Other.iso");
    TEST_ASSERT_EQUAL_INT(1, skiff_install_manifest_forget(manifest, ROM_ID, "Game.iso"));
    TEST_ASSERT_EQUAL_INT(0, skiff_install_manifest_forget(manifest, ROM_ID, "Game.iso"));
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
    TEST_ASSERT_EQUAL_UINT64(OTHER_ROM_ID, manifest->records[0].rom_id);
}

static void test_reconcile_forgets_files_deleted_meanwhile(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    add_record(OTHER_ROM_ID, "Gone.iso", "games:/Gone.iso");
    add_record(OTHER_ROM_ID + 1, "Kept.iso", "games:/Kept.iso");
    put_file("games:/Game.iso");
    put_file("games:/Kept.iso");
    size_t forgotten = 99;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_reconcile(manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(1, forgotten);
    TEST_ASSERT_EQUAL_size_t(2, manifest->count);
    TEST_ASSERT_NULL(skiff_install_manifest_find_rom(manifest, OTHER_ROM_ID));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_INSTALL_NOT_INSTALLED,
        skiff_install_state_of(manifest, &(skiff_romm_rom_summary){.id = OTHER_ROM_ID}));
}

static void test_reconcile_forgets_files_replaced_outside_skiff(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    put_file_of("games:/Game.iso", 1);
    size_t forgotten = 0;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_OK, skiff_install_manifest_reconcile(manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(1, forgotten);
    TEST_ASSERT_EQUAL_size_t(0, manifest->count);
}

static void test_reconcile_stops_at_an_unreadable_memory_stick(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    storage.size_failures = 1;
    size_t forgotten = 99;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO, skiff_install_manifest_reconcile(
                                                    manifest, &storage.base, &roots, &forgotten));
    TEST_ASSERT_EQUAL_size_t(0, forgotten);
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
}

static void test_a_failed_save_keeps_the_old_manifest(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    add_record(OTHER_ROM_ID, "Other.iso", "games:/Other.iso");
    storage.fail_suffix = SKIFF_STORAGE_DRAFT_SUFFIX;
    storage.sync_error = SKIFF_ERR_STORAGE_IO;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    storage.sync_error = SKIFF_OK;
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_EQUAL_size_t(1, manifest->count);
}

static void test_an_unreadable_manifest_is_never_overwritten(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_PRINTF("the Memory Stick fails while the manifest is read (e.g. right after a suspend)");
    storage.fail_suffix = SKIFF_INSTALL_MANIFEST_NAME;
    storage.size_failures = 1;
    skiff_install_load_result result = SKIFF_INSTALL_LOADED;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_STORAGE_IO,
        skiff_install_manifest_load(manifest, &storage.base, manifest_path, &result));
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_NO_MANIFEST, result);
    TEST_ASSERT_EQUAL_size_t(0, manifest->count);
    add_record(OTHER_ROM_ID, "Other.iso", "games:/Other.iso");
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO,
                          skiff_install_manifest_save(manifest, &storage.base, manifest_path));
    TEST_PRINTF("the next good load clears the refusal and finds the old records");
    TEST_ASSERT_EQUAL_INT(SKIFF_INSTALL_LOADED, load());
    TEST_ASSERT_NOT_NULL(skiff_install_manifest_find_rom(manifest, ROM_ID));
}

static void test_format_refuses_a_buffer_too_small_and_null_arguments(void) {
    add_record(ROM_ID, "Game.iso", "games:/Game.iso");
    char text[16];
    size_t length = 99;
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_BUFFER_TOO_SMALL,
                          skiff_install_manifest_format(manifest, text, sizeof text, &length));
    TEST_ASSERT_EQUAL_size_t(0, length);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_manifest_format(NULL, text, sizeof text, &length));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_parse(NULL, "{}", 2));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_parse(manifest, NULL, 2));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_manifest_load(NULL, &storage.base, manifest_path, NULL));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_manifest_save(manifest, NULL, manifest_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG, skiff_install_manifest_create(NULL));
    TEST_ASSERT_NULL(skiff_install_manifest_find(NULL, ROM_ID, "Game.iso"));
    TEST_ASSERT_NULL(skiff_install_manifest_find_rom(NULL, ROM_ID));
    TEST_ASSERT_NULL(skiff_install_manifest_find_path(manifest, NULL));
    TEST_ASSERT_EQUAL_INT(0, skiff_install_manifest_forget(NULL, ROM_ID, "Game.iso"));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_install_manifest_reconcile(manifest, NULL, &roots, NULL));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_the_psp_installer_is_found_by_slug);
    RUN_TEST(test_iso_cso_and_zso_are_supported_in_any_case);
    RUN_TEST(test_folders_and_unusable_names_are_not_installable);
    RUN_TEST(test_a_new_game_goes_to_its_safe_name_in_iso);
    RUN_TEST(test_a_file_copied_by_hand_is_never_replaced);
    RUN_TEST(test_another_rom_of_the_same_name_ignoring_case_gets_the_id);
    RUN_TEST(test_names_that_clean_to_the_same_name_do_not_collide);
    RUN_TEST(test_a_record_of_another_rom_holds_its_name_even_without_the_file);
    RUN_TEST(test_skiffs_own_copy_is_replaced_in_place);
    RUN_TEST(test_partial_files_left_beside_a_name_make_it_taken);
    RUN_TEST(test_a_recorded_copy_replaced_outside_skiff_is_no_longer_its_own);
    RUN_TEST(test_a_full_manifest_refuses_a_download_it_could_not_record);
    RUN_TEST(test_a_rom_id_the_manifest_cannot_store_is_refused);
    RUN_TEST(test_a_record_outside_the_installers_folder_is_never_a_target);
    RUN_TEST(test_skiffs_own_copy_keeps_its_renamed_place);
    RUN_TEST(test_a_recorded_copy_deleted_meanwhile_is_downloaded_again_to_its_place);
    RUN_TEST(test_both_names_taken_by_foreign_files_is_refused);
    RUN_TEST(test_a_name_promised_to_a_queued_download_is_avoided);
    RUN_TEST(test_a_long_name_is_shortened_between_characters_to_fit_the_id);
    RUN_TEST(test_an_unreadable_memory_stick_stops_the_plan);
    RUN_TEST(test_planning_refuses_null_arguments);
    RUN_TEST(test_a_chd_needs_romm_to_convert_it);
    RUN_TEST(test_the_format_asked_for_is_the_first_romm_offers);
    RUN_TEST(test_a_converted_file_is_reckoned_larger_than_romms);
    RUN_TEST(test_a_converted_game_is_named_by_its_format);
    RUN_TEST(test_a_format_the_file_does_not_take_is_refused);
    RUN_TEST(test_skiffs_converted_copy_is_replaced_in_its_format_only);
    RUN_TEST(test_the_library_shows_installed_and_changed_games);
    RUN_TEST(test_the_manifest_round_trips_through_the_memory_stick);
    RUN_TEST(test_a_converted_record_round_trips_with_its_source);
    RUN_TEST(test_a_converted_game_is_compared_by_the_file_romm_converted);
    RUN_TEST(test_a_name_with_a_literal_backslash_u0000_round_trips);
    RUN_TEST(test_unknown_fields_are_ignored);
    RUN_TEST(test_a_damaged_manifest_loads_empty_and_is_replaced_on_save);
    RUN_TEST(test_a_damaged_manifest_is_kept_aside_not_overwritten);
    RUN_TEST(test_a_damaged_manifest_that_cannot_be_moved_is_not_overwritten);
    RUN_TEST(test_the_ps1_installer_takes_eboots_and_chd_discs);
    RUN_TEST(test_a_cue_sheet_stands_for_a_ps1_disc_of_several_files);
    RUN_TEST(test_a_playlist_stands_for_a_ps1_game_of_several_discs);
    RUN_TEST(test_a_single_cue_sheet_wins_over_a_playlist);
    RUN_TEST(test_several_files_without_one_usable_sheet_have_no_entry_file);
    RUN_TEST(test_a_ps1_game_goes_into_a_folder_of_its_own);
    RUN_TEST(test_a_ps1_game_never_goes_into_a_folder_that_exists);
    RUN_TEST(test_a_ps1_folder_promised_to_a_download_is_taken);
    RUN_TEST(test_skiffs_own_ps1_eboot_is_replaced_in_its_folder);
    RUN_TEST(test_a_ps1_game_that_gains_a_disc_replaces_its_installed_copy);
    RUN_TEST(test_a_recorded_ps1_eboot_deleted_meanwhile_leaves_its_folder_to_the_player);
    RUN_TEST(test_a_record_never_sends_a_ps1_game_outside_a_game_folder);
    RUN_TEST(test_a_ps1_file_without_a_name_before_its_extension_is_refused);
    RUN_TEST(test_a_ps1_record_survives_the_manifest_and_reconcile);
    RUN_TEST(test_each_emulated_system_takes_its_cartridges_into_its_own_folder);
    RUN_TEST(test_the_installer_table_is_walked_psp_first_to_its_end);
    RUN_TEST(test_an_nes_game_goes_to_its_safe_name_in_its_systems_folder);
    RUN_TEST(test_a_zipped_cartridge_is_named_for_the_game_it_unpacks_to);
    RUN_TEST(test_a_job_knows_what_its_unpacked_game_may_be_called);
    RUN_TEST(test_a_zipped_game_is_reckoned_beside_its_zip);
    RUN_TEST(test_an_nes_record_survives_the_manifest_and_reconcile);
    RUN_TEST(test_a_manifest_too_large_or_too_dense_is_damaged);
    RUN_TEST(test_the_manifest_holds_at_most_its_cap);
    RUN_TEST(test_a_full_manifest_of_the_longest_names_still_saves);
    RUN_TEST(test_recording_replaces_the_rom_file_and_whatever_was_at_its_path);
    RUN_TEST(test_records_are_checked);
    RUN_TEST(test_forgetting_a_record);
    RUN_TEST(test_reconcile_forgets_files_deleted_meanwhile);
    RUN_TEST(test_reconcile_forgets_files_replaced_outside_skiff);
    RUN_TEST(test_reconcile_stops_at_an_unreadable_memory_stick);
    RUN_TEST(test_a_failed_save_keeps_the_old_manifest);
    RUN_TEST(test_an_unreadable_manifest_is_never_overwritten);
    RUN_TEST(test_format_refuses_a_buffer_too_small_and_null_arguments);
    return UNITY_END();
}
