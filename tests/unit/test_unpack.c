/*
 * Taking a cartridge out of its .zip (skiff/unpack.h), on synthetic zips in a temporary directory:
 * the largest file comes out whole, stored or deflated, beside a readme or a folder, and is checked
 * against the zip's CRC-32 and RomM's; an error page, a cut or damaged zip, encryption, an unknown
 * method, a largest file of another kind, a header that disagrees and a Memory Stick without room
 * are refused, leaving nothing behind.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "skiff/unpack.h"
#include "skiff/zip_format.h"

#include "fake_storage.h"
#include "storage_posix.h"
#include "temp_dir.h"
#include "unity.h"

/* A game larger than the unpacker's buffers, so it is copied and inflated in several reads. */
#define GAME_BYTES ((size_t)600 * 1024)
#define SMALL_GAME_BYTES ((size_t)4096)
/* A game mostly of blank space, as GBA games are padded: a few KB of deflate data, one buffer of
 * input, inflating into eight buffers of output. */
#define PADDED_GAME_BYTES ((size_t)2 * 1024 * 1024)
#define PADDED_CODE_BYTES ((size_t)4096)
#define ZIP_MAX ((size_t)1536 * 1024)
#define ENTRIES_MAX 70
#define FLAG_UNICODE_NAME 0x0800U
#define METHOD_BZIP2 12

static const char *const NES[] = {".nes", NULL};

static char dir[TEMP_DIR_PATH_MAX];
static char zip_path[TEMP_DIR_PATH_MAX];
static char out_path[TEMP_DIR_PATH_MAX];
static skiff_storage *posix;
static fake_storage storage;
static unsigned char zip[ZIP_MAX];
static unsigned char game[GAME_BYTES];
static unsigned char readme[] = "Thanks for playing. Not a game.\n";
/* How often the unpacker asked whether to stop, and the ask that says yes (0 for never). */
static int stop_asks;
static int stop_after;
/* How many free space queries came before the unpacked game's path was removed; -1 before. */
static int queries_before_out_removed = -1;

typedef struct zip_entry_spec {
    const char *name;
    const unsigned char *data;
    size_t size;
    int deflate;
    uint16_t flags;
} zip_entry_spec;

/* Where the last make_zip() put things, for tests that damage them. */
static size_t data_offsets[ENTRIES_MAX];
static size_t data_sizes[ENTRIES_MAX];
static size_t central_offsets[ENTRIES_MAX];
static size_t local_offsets[ENTRIES_MAX];
static size_t directory_at;

void setUp(void) {
    TEST_ASSERT_EQUAL_INT(0, temp_dir_create(dir, sizeof dir));
    TEST_ASSERT_TRUE(temp_dir_path(dir, "Game.nes.part", zip_path, sizeof zip_path));
    TEST_ASSERT_TRUE(temp_dir_path(dir, "Game.nes" SKIFF_UNPACK_SUFFIX, out_path, sizeof out_path));
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, skiff_posix_storage_create(&posix));
    fake_storage_init(&storage, posix);
    stop_asks = 0;
    stop_after = 0;
    queries_before_out_removed = -1;
    /* Bytes that deflate some but not to nothing, like a cartridge's code and padding. */
    uint32_t state = 0x12345678U;
    for (size_t i = 0; i < GAME_BYTES; i++) {
        state = state * 1103515245U + 12345U;
        game[i] = i % 4096 < 1024 ? 0xFF : (unsigned char)(state >> 24);
    }
}

void tearDown(void) {
    skiff_storage_destroy(posix);
    temp_dir_remove(dir);
}

static void put16(unsigned char *at, uint16_t value) {
    at[0] = (unsigned char)value;
    at[1] = (unsigned char)(value >> 8);
}

static void put32(unsigned char *at, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        at[i] = (unsigned char)(value >> (8 * i));
    }
}

/* What a zip holds of a text: its bytes alone, with no terminator. */
static size_t text_bytes(const char *text) { return strlen(text); }

static size_t deflate_raw(const unsigned char *data, size_t size, unsigned char *out,
                          size_t out_size) {
    z_stream stream;
    memset(&stream, 0, sizeof stream);
    TEST_ASSERT_EQUAL_INT(Z_OK, deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                                             Z_DEFAULT_STRATEGY));
    stream.next_in = (unsigned char *)data;
    stream.avail_in = (uInt)size;
    stream.next_out = out;
    stream.avail_out = (uInt)out_size;
    TEST_ASSERT_EQUAL_INT(Z_STREAM_END, deflate(&stream, Z_FINISH));
    const size_t produced = out_size - stream.avail_out;
    deflateEnd(&stream);
    return produced;
}

/* A zip of entries, as Info-ZIP or 7-Zip writes one, ending in comment; returns its size. */
static size_t make_zip(const zip_entry_spec *entries, size_t count, const char *comment) {
    size_t at = 0;
    memset(zip, 0, sizeof zip);
    for (size_t i = 0; i < count; i++) {
        const zip_entry_spec *e = &entries[i];
        const size_t name_length = strlen(e->name);
        local_offsets[i] = at;
        unsigned char *local = zip + at;
        put32(local, ZIP_LOCAL_SIGNATURE);
        put16(local + ZIP_LOCAL_VERSION, ZIP_VERSION_20);
        put16(local + ZIP_LOCAL_FLAGS, e->flags);
        put16(local + ZIP_LOCAL_METHOD, e->deflate ? ZIP_METHOD_DEFLATE : ZIP_METHOD_STORED);
        put16(local + ZIP_LOCAL_NAME_LENGTH, (uint16_t)name_length);
        memcpy(local + ZIP_LOCAL_BYTES, e->name, name_length);
        at += ZIP_LOCAL_BYTES + name_length;
        data_offsets[i] = at;
        size_t stored = e->size;
        if (e->deflate) {
            stored = deflate_raw(e->data, e->size, zip + at, sizeof zip - at);
        } else if (e->size > 0) {
            memcpy(zip + at, e->data, e->size);
        }
        data_sizes[i] = stored;
        const uint32_t crc = (uint32_t)crc32(0L, e->data, (uInt)e->size);
        put32(local + ZIP_LOCAL_CRC, crc);
        put32(local + ZIP_LOCAL_COMPRESSED, (uint32_t)stored);
        put32(local + ZIP_LOCAL_SIZE, (uint32_t)e->size);
        at += stored;
    }
    directory_at = at;
    for (size_t i = 0; i < count; i++) {
        const zip_entry_spec *e = &entries[i];
        const size_t name_length = strlen(e->name);
        central_offsets[i] = at;
        unsigned char *central = zip + at;
        put32(central, ZIP_CENTRAL_SIGNATURE);
        put16(central + ZIP_CENTRAL_MADE_BY, ZIP_VERSION_20);
        put16(central + ZIP_CENTRAL_VERSION, ZIP_VERSION_20);
        put16(central + ZIP_CENTRAL_FLAGS, e->flags);
        put16(central + ZIP_CENTRAL_METHOD, e->deflate ? ZIP_METHOD_DEFLATE : ZIP_METHOD_STORED);
        put32(central + ZIP_CENTRAL_CRC, (uint32_t)crc32(0L, e->data, (uInt)e->size));
        put32(central + ZIP_CENTRAL_COMPRESSED, (uint32_t)data_sizes[i]);
        put32(central + ZIP_CENTRAL_SIZE, (uint32_t)e->size);
        put16(central + ZIP_CENTRAL_NAME_LENGTH, (uint16_t)name_length);
        put32(central + ZIP_CENTRAL_OFFSET, (uint32_t)local_offsets[i]);
        memcpy(central + ZIP_CENTRAL_BYTES, e->name, name_length);
        at += ZIP_CENTRAL_BYTES + name_length;
    }
    unsigned char *end = zip + at;
    const size_t comment_length = comment != NULL ? text_bytes(comment) : 0;
    put32(end, ZIP_END_SIGNATURE);
    put16(end + ZIP_END_DISK_ENTRIES, (uint16_t)count);
    put16(end + ZIP_END_ENTRIES, (uint16_t)count);
    put32(end + ZIP_END_DIRECTORY_SIZE, (uint32_t)(at - directory_at));
    put32(end + ZIP_END_DIRECTORY_OFFSET, (uint32_t)directory_at);
    put16(end + ZIP_END_COMMENT_LENGTH, (uint16_t)comment_length);
    if (comment_length > 0) {
        memcpy(end + ZIP_END_BYTES, comment, comment_length);
    }
    return at + ZIP_END_BYTES + comment_length;
}

static void write_zip(size_t size) {
    FILE *file = fopen(zip_path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_size_t(size, fwrite(zip, 1, size, file));
    const int closed = fclose(file);
    TEST_ASSERT_EQUAL_INT(0, closed);
}

/* Asked before every buffer: stops once it has been asked stop_after times (0 for never). */
static int stop_now(void *ctx) {
    (void)ctx;
    stop_asks++;
    return stop_after > 0 && stop_asks >= stop_after;
}

static skiff_err unpack_zip(size_t size, int has_crc, uint32_t crc, skiff_unpack_result *result) {
    write_zip(size);
    const skiff_err err = skiff_unpack_largest(&storage.base, zip_path, size, NES, has_crc, crc,
                                               out_path, stop_now, NULL, result);
    TEST_PRINTF("%zu-byte zip -> %s (%d), %llu bytes, CRC-32 %08lx", size, skiff_err_name(err),
                (int)err, (unsigned long long)result->size, (unsigned long)result->crc32);
    return err;
}

static int out_exists(void) {
    FILE *file = fopen(out_path, "rb");
    if (file != NULL) {
        fclose(file);
    }
    return file != NULL;
}

/* The unpacked file holds exactly size bytes of data. */
static void assert_out_is(const unsigned char *data, size_t size) {
    static unsigned char read_back[GAME_BYTES + 1];
    FILE *file = fopen(out_path, "rb");
    TEST_ASSERT_NOT_NULL(file);
    const size_t got = fread(read_back, 1, sizeof read_back, file);
    fclose(file);
    TEST_ASSERT_EQUAL_size_t(size, got);
    TEST_ASSERT_EQUAL_MEMORY(data, read_back, size);
}

static uint32_t game_crc(size_t size) { return (uint32_t)crc32(0L, game, (uInt)size); }

static void assert_refused(skiff_err expected, size_t size) {
    skiff_unpack_result result;
    TEST_ASSERT_EQUAL_INT(expected, unpack_zip(size, 1, game_crc(GAME_BYTES), &result));
    TEST_ASSERT_EQUAL_UINT64(0, result.size);
    TEST_ASSERT_FALSE(out_exists());
}

static void test_the_largest_file_comes_out_deflated_beside_a_readme_and_a_folder(void) {
    const zip_entry_spec entries[] = {
        {"Docs/", NULL, 0, 0, 0},
        {"Docs/readme.txt", readme, sizeof readme, 1, 0},
        {"Game (USA).nes", game, GAME_BYTES, 1, 0},
    };
    skiff_unpack_result result;
    const size_t size = make_zip(entries, 3, NULL);
    TEST_PRINTF("deflated from %zu to %zu bytes", GAME_BYTES, data_sizes[2]);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, unpack_zip(size, 1, game_crc(GAME_BYTES), &result));
    TEST_ASSERT_EQUAL_UINT64(GAME_BYTES, result.size);
    TEST_ASSERT_EQUAL_HEX32(game_crc(GAME_BYTES), result.crc32);
    assert_out_is(game, GAME_BYTES);
}

static void test_a_stored_game_comes_out_and_romm_s_crc_is_optional(void) {
    const zip_entry_spec entries[] = {{"Game (USA).NES", game, GAME_BYTES, 0, FLAG_UNICODE_NAME}};
    skiff_unpack_result result;
    const size_t size = make_zip(entries, 1, "Packed by a tool that leaves a comment");
    TEST_PRINTF("the extension's case does not matter, nor a comment");
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, unpack_zip(size, 0, 0, &result));
    TEST_ASSERT_EQUAL_HEX32(game_crc(GAME_BYTES), result.crc32);
    assert_out_is(game, GAME_BYTES);
}

static void test_another_game_than_romm_lists_is_a_checksum_error(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, SMALL_GAME_BYTES, 1, 0}};
    skiff_unpack_result result;
    const size_t size = make_zip(entries, 1, NULL);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_ROMM_CHECKSUM,
                          unpack_zip(size, 1, game_crc(SMALL_GAME_BYTES) ^ 1U, &result));
    TEST_ASSERT_FALSE(out_exists());
}

static void test_a_largest_file_of_another_kind_is_refused(void) {
    const zip_entry_spec entries[] = {
        {"Game.nes", game, SMALL_GAME_BYTES, 1, 0},
        {"Manual.pdf", game, GAME_BYTES, 1, 0},
    };
    TEST_PRINTF("RomM hashed the largest file, the manual: not a game Skiff installs");
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, make_zip(entries, 2, NULL));
    TEST_PRINTF("a zip of folders only has no game");
    const zip_entry_spec folders[] = {{"Empty/", NULL, 0, 0, 0}};
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, make_zip(folders, 1, NULL));
}

static void test_encryption_and_unknown_methods_are_refused(void) {
    const zip_entry_spec encrypted[] = {
        {"Game.nes", game, SMALL_GAME_BYTES, 0, ZIP_FLAG_ENCRYPTED}};
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, make_zip(encrypted, 1, NULL));
    const zip_entry_spec bzip2[] = {{"Game.nes", game, SMALL_GAME_BYTES, 0, 0}};
    const size_t size = make_zip(bzip2, 1, NULL);
    put16(zip + central_offsets[0] + ZIP_CENTRAL_METHOD, METHOD_BZIP2);
    put16(zip + local_offsets[0] + ZIP_LOCAL_METHOD, METHOD_BZIP2);
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
}

static void test_damaged_data_is_refused_and_nothing_is_left(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, GAME_BYTES, 1, 0}};
    size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("a byte flipped in the deflate data");
    zip[data_offsets[0] + data_sizes[0] / 2] ^= 0x5A;
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_PRINTF("stored data that is not what the directory's CRC-32 says");
    const zip_entry_spec stored[] = {{"Game.nes", game, GAME_BYTES, 0, 0}};
    size = make_zip(stored, 1, NULL);
    zip[data_offsets[0] + 7] ^= 0x01;
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_PRINTF("a deflated size that says more than the data holds");
    size = make_zip(entries, 1, NULL);
    put32(zip + central_offsets[0] + ZIP_CENTRAL_SIZE, (uint32_t)GAME_BYTES + 1U);
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
}

static void test_what_is_no_zip_or_a_cut_one_is_refused(void) {
    const char *page = "<html><body>502 Bad Gateway</body></html>";
    memcpy(zip, page, text_bytes(page));
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, strlen(page));
    const zip_entry_spec entries[] = {{"Game.nes", game, SMALL_GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("cut before its end record");
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size - 10);
    TEST_PRINTF("too small for an end record");
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, ZIP_END_BYTES - 1);
}

static void test_an_end_signature_inside_the_comment_is_not_taken_for_the_end(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, SMALL_GAME_BYTES, 1, 0}};
    char comment[64];
    memset(comment, 'x', sizeof comment - 1);
    comment[sizeof comment - 1] = '\0';
    const size_t size = make_zip(entries, 1, comment);
    /* "PK\5\6" in the comment, followed by too little for the comment it would claim. */
    unsigned char *inside = zip + size - 30;
    put32(inside, ZIP_END_SIGNATURE);
    skiff_unpack_result result;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, unpack_zip(size, 1, game_crc(SMALL_GAME_BYTES), &result));
    assert_out_is(game, SMALL_GAME_BYTES);
    TEST_PRINTF("a whole end record in the comment, which ends with the file too");
    memset(zip + size - ZIP_END_BYTES, 0, ZIP_END_BYTES);
    put32(zip + size - ZIP_END_BYTES, ZIP_END_SIGNATURE);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, unpack_zip(size, 1, game_crc(SMALL_GAME_BYTES), &result));
    assert_out_is(game, SMALL_GAME_BYTES);
}

static void test_headers_that_disagree_or_overlap_are_refused(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, SMALL_GAME_BYTES, 1, 0}};
    size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("the local header names another file");
    zip[local_offsets[0] + ZIP_LOCAL_BYTES] = 'X';
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_PRINTF("the data would run into the directory");
    size = make_zip(entries, 1, NULL);
    put32(zip + central_offsets[0] + ZIP_CENTRAL_COMPRESSED, (uint32_t)data_sizes[0] + 64U);
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_PRINTF("a local header past the directory");
    size = make_zip(entries, 1, NULL);
    put32(zip + central_offsets[0] + ZIP_CENTRAL_OFFSET, (uint32_t)directory_at + 4U);
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_PRINTF("a ZIP64 size");
    size = make_zip(entries, 1, NULL);
    put32(zip + central_offsets[0] + ZIP_CENTRAL_SIZE, ZIP_ZIP64_U32);
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_PRINTF("a directory that does not end where the end record starts");
    size = make_zip(entries, 1, NULL);
    put32(zip + size - ZIP_END_BYTES + ZIP_END_DIRECTORY_SIZE,
          (uint32_t)(size - ZIP_END_BYTES - directory_at) - 1U);
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
}

static void test_more_entries_than_a_cartridge_needs_are_refused(void) {
    static zip_entry_spec entries[SKIFF_UNPACK_ENTRIES_MAX + 1];
    static char names[SKIFF_UNPACK_ENTRIES_MAX + 1][16];
    for (size_t i = 0; i <= SKIFF_UNPACK_ENTRIES_MAX; i++) {
        snprintf(names[i], sizeof names[i], "Part %zu.nes", i);
        entries[i] = (zip_entry_spec){names[i], game, 16, 0, 0};
    }
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED,
                   make_zip(entries, SKIFF_UNPACK_ENTRIES_MAX + 1, NULL));
}

static void test_a_game_that_does_not_fit_is_refused_before_anything_is_written(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    storage.has_free_bytes = 1;
    storage.free_bytes = GAME_BYTES / 2;
    const uint64_t written = storage.bytes_written;
    assert_refused(SKIFF_ERR_STORAGE_NO_SPACE, size);
    TEST_ASSERT_EQUAL_UINT64(written, storage.bytes_written);
}

static void test_a_game_declared_over_the_cap_is_refused_before_anything_is_written(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, SMALL_GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("a few KB of deflate data declaring %llu bytes: a zip bomb's shape",
                (unsigned long long)(SKIFF_UNPACK_GAME_MAX + 1));
    put32(zip + central_offsets[0] + ZIP_CENTRAL_SIZE, (uint32_t)(SKIFF_UNPACK_GAME_MAX + 1));
    const uint64_t written = storage.bytes_written;
    assert_refused(SKIFF_ERR_ROMM_ARCHIVE_DAMAGED, size);
    TEST_ASSERT_EQUAL_UINT64(written, storage.bytes_written);
}

static void test_a_cancel_part_way_stops_and_removes_the_game(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, GAME_BYTES, 0, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    stop_after = 2;
    TEST_PRINTF("the player cancels after the first of three buffers");
    assert_refused(SKIFF_ERR_CANCELLED, size);
    TEST_ASSERT_EQUAL_INT(2, stop_asks);
}

static void watch_out_removal(void *ctx, const char *call, const char *path) {
    (void)ctx;
    if (strcmp(call, "remove") == 0 && strcmp(path, out_path) == 0 &&
        queries_before_out_removed < 0) {
        queries_before_out_removed = storage.free_space_queries;
    }
}

static unsigned char padded[PADDED_GAME_BYTES];

/* padded: a game's code, then 0xFF to its end, as a cartridge's padding. */
static void make_padded(void) {
    memcpy(padded, game, PADDED_CODE_BYTES);
    memset(padded + PADDED_CODE_BYTES, 0xFF, PADDED_GAME_BYTES - PADDED_CODE_BYTES);
}

static void test_a_padded_game_inflates_whole_from_one_buffer_of_input(void) {
    make_padded();
    const zip_entry_spec entries[] = {{"Game.nes", padded, PADDED_GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("%zu bytes deflate to %zu", PADDED_GAME_BYTES, data_sizes[0]);
    TEST_ASSERT_TRUE(data_sizes[0] < SKIFF_UNPACK_BUFFER_BYTES);
    skiff_unpack_result result;
    const uint32_t crc = (uint32_t)crc32(0L, padded, (uInt)PADDED_GAME_BYTES);
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, unpack_zip(size, 1, crc, &result));
    TEST_ASSERT_EQUAL_UINT64(PADDED_GAME_BYTES, result.size);
    TEST_PRINTF("asked about a cancel %d times: before the input and before each output buffer",
                stop_asks);
    TEST_ASSERT_TRUE(stop_asks >= (int)(PADDED_GAME_BYTES / SKIFF_UNPACK_BUFFER_BYTES));
    FILE *file = fopen(out_path, "rb");
    TEST_ASSERT_NOT_NULL(file);
    static unsigned char read_back[PADDED_GAME_BYTES];
    TEST_ASSERT_EQUAL_size_t(PADDED_GAME_BYTES, fread(read_back, 1, sizeof read_back, file));
    fclose(file);
    TEST_ASSERT_EQUAL_MEMORY(padded, read_back, PADDED_GAME_BYTES);
}

static void test_a_cancel_stops_a_padded_game_between_output_buffers(void) {
    make_padded();
    const zip_entry_spec entries[] = {{"Game.nes", padded, PADDED_GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("the player cancels once the first output buffer is written");
    stop_after = 3;
    const uint64_t written = storage.bytes_written;
    skiff_unpack_result result;
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_CANCELLED,
        unpack_zip(size, 1, (uint32_t)crc32(0L, padded, (uInt)PADDED_GAME_BYTES), &result));
    TEST_ASSERT_EQUAL_INT(3, stop_asks);
    TEST_PRINTF("%llu bytes written before it stopped",
                (unsigned long long)(storage.bytes_written - written));
    TEST_ASSERT_EQUAL_UINT64(SKIFF_UNPACK_BUFFER_BYTES, storage.bytes_written - written);
    TEST_ASSERT_FALSE(out_exists());
}

static void test_a_game_left_half_unpacked_is_removed_before_the_space_check(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, SMALL_GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    TEST_PRINTF("a power cut left part of the game: its room counts as free");
    FILE *stale = fopen(out_path, "wb");
    TEST_ASSERT_NOT_NULL(stale);
    TEST_ASSERT_EQUAL_size_t(GAME_BYTES, fwrite(game, 1, GAME_BYTES, stale));
    const int stale_closed = fclose(stale);
    TEST_ASSERT_EQUAL_INT(0, stale_closed);
    storage.on_call = watch_out_removal;
    skiff_unpack_result result;
    TEST_ASSERT_EQUAL_INT(SKIFF_OK, unpack_zip(size, 1, game_crc(SMALL_GAME_BYTES), &result));
    TEST_PRINTF("removed after %d free space queries", queries_before_out_removed);
    TEST_ASSERT_EQUAL_INT(0, queries_before_out_removed);
    assert_out_is(game, SMALL_GAME_BYTES);
    TEST_PRINTF("a stale game that cannot be removed stops the unpacking with its error");
    write_zip(size);
    storage.fail_suffix = SKIFF_UNPACK_SUFFIX;
    storage.remove_error = SKIFF_ERR_STORAGE_IO;
    stale = fopen(out_path, "wb");
    TEST_ASSERT_NOT_NULL(stale);
    const int empty_closed = fclose(stale);
    TEST_ASSERT_EQUAL_INT(0, empty_closed);
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_STORAGE_IO,
                          unpack_zip(size, 1, game_crc(SMALL_GAME_BYTES), &result));
}

static void test_a_write_that_fails_part_way_removes_the_game(void) {
    const zip_entry_spec entries[] = {{"Game.nes", game, GAME_BYTES, 1, 0}};
    const size_t size = make_zip(entries, 1, NULL);
    storage.fail_suffix = SKIFF_UNPACK_SUFFIX;
    storage.write_budget = GAME_BYTES / 3;
    storage.write_error = SKIFF_ERR_STORAGE_IO;
    assert_refused(SKIFF_ERR_STORAGE_IO, size);
}

static void test_bad_arguments_are_refused(void) {
    skiff_unpack_result result;
    static const char *const none[] = {NULL};
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_unpack_largest(NULL, zip_path, 1, NES, 0, 0, out_path, NULL, NULL, &result));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_unpack_largest(&storage.base, NULL, 1, NES, 0, 0, out_path, NULL, NULL, &result));
    TEST_ASSERT_EQUAL_INT(SKIFF_ERR_INVALID_ARG,
                          skiff_unpack_largest(&storage.base, zip_path, 1, none, 0, 0, out_path,
                                               NULL, NULL, &result));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_unpack_largest(&storage.base, zip_path, 1, NES, 0, 0, NULL, NULL, NULL, &result));
    TEST_ASSERT_EQUAL_INT(
        SKIFF_ERR_INVALID_ARG,
        skiff_unpack_largest(&storage.base, zip_path, 1, NES, 0, 0, out_path, NULL, NULL, NULL));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_the_largest_file_comes_out_deflated_beside_a_readme_and_a_folder);
    RUN_TEST(test_a_stored_game_comes_out_and_romm_s_crc_is_optional);
    RUN_TEST(test_another_game_than_romm_lists_is_a_checksum_error);
    RUN_TEST(test_a_largest_file_of_another_kind_is_refused);
    RUN_TEST(test_encryption_and_unknown_methods_are_refused);
    RUN_TEST(test_damaged_data_is_refused_and_nothing_is_left);
    RUN_TEST(test_what_is_no_zip_or_a_cut_one_is_refused);
    RUN_TEST(test_an_end_signature_inside_the_comment_is_not_taken_for_the_end);
    RUN_TEST(test_headers_that_disagree_or_overlap_are_refused);
    RUN_TEST(test_more_entries_than_a_cartridge_needs_are_refused);
    RUN_TEST(test_a_game_that_does_not_fit_is_refused_before_anything_is_written);
    RUN_TEST(test_a_game_declared_over_the_cap_is_refused_before_anything_is_written);
    RUN_TEST(test_a_cancel_part_way_stops_and_removes_the_game);
    RUN_TEST(test_a_padded_game_inflates_whole_from_one_buffer_of_input);
    RUN_TEST(test_a_cancel_stops_a_padded_game_between_output_buffers);
    RUN_TEST(test_a_game_left_half_unpacked_is_removed_before_the_space_check);
    RUN_TEST(test_a_write_that_fails_part_way_removes_the_game);
    RUN_TEST(test_bad_arguments_are_refused);
    return UNITY_END();
}
