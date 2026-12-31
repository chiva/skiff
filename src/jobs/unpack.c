#include "skiff/unpack.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "skiff/zip_format.h"

#define FOLDER_MARK '/'
#define EXTENSION_MARK '.'
/* A central directory larger than this is not a cartridge's: every entry at its longest name, with
 * room for short extra fields and comments. */
#define DIRECTORY_MAX                                                                              \
    ((size_t)SKIFF_UNPACK_ENTRIES_MAX * (ZIP_CENTRAL_BYTES + SKIFF_UNPACK_NAME_MAX + 1024U))
#define ENCRYPTION_FLAGS                                                                           \
    (ZIP_FLAG_ENCRYPTED | ZIP_FLAG_STRONG_ENCRYPTION | ZIP_FLAG_ENCRYPTED_DIRECTORY)
/* Raw deflate data, as zip stores it: no zlib header (inflateInit2()'s negative window bits). */
#define RAW_DEFLATE_WINDOW_BITS (-MAX_WBITS)

/* One read buffer holds the zip's tail, then its directory, then a share of the game's data. */
_Static_assert(SKIFF_UNPACK_BUFFER_BYTES >= SKIFF_UNPACK_TAIL_MAX &&
                   SKIFF_UNPACK_BUFFER_BYTES >= DIRECTORY_MAX &&
                   SKIFF_UNPACK_BUFFER_BYTES >= ZIP_LOCAL_BYTES + SKIFF_UNPACK_NAME_MAX,
               "the read buffer holds the tail, the directory and a local header");

/* The game's entry, from the central directory. */
typedef struct entry {
    char name[SKIFF_UNPACK_NAME_MAX + 1];
    size_t name_length;
    uint16_t flags;
    uint16_t method;
    uint32_t crc;
    uint32_t compressed;
    uint32_t size;
    uint32_t local_offset;
} entry;

typedef struct unpacker {
    skiff_storage *storage;
    const char *zip_path;
    uint64_t zip_size;
    const char *out_path;
    skiff_unpack_stop_fn should_stop;
    void *stop_ctx;
    /* Where the central directory starts and ends (the end record follows it). */
    uint32_t directory_offset;
    uint32_t directory_bytes;
    uint16_t entry_count;
    entry game;
    int has_game;
    uint64_t data_offset;
    unsigned char *in;
    unsigned char *out;
} unpacker;

static skiff_err damaged(void) { return SKIFF_ERR_ROMM_ARCHIVE_DAMAGED; }

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

/* Whether name (length bytes) ends in one of extensions, ignoring case. */
static int has_extension(const char *name, size_t length, const char *const *extensions) {
    for (const char *const *accepted = extensions; *accepted != NULL; accepted++) {
        const size_t accepted_length = strlen(*accepted);
        if (accepted_length == 0 || accepted_length >= length) {
            continue;
        }
        const char *tail = name + length - accepted_length;
        size_t i = 0;
        while (i < accepted_length && ascii_lower(tail[i]) == ascii_lower((*accepted)[i])) {
            i++;
        }
        if (i == accepted_length && tail[0] == EXTENSION_MARK) {
            return 1;
        }
    }
    return 0;
}

/* Reads exactly size bytes of the zip from offset into buffer. */
static skiff_err read_at(const unpacker *u, uint64_t offset, void *buffer, size_t size) {
    if (offset > u->zip_size || size > u->zip_size - offset) {
        return damaged();
    }
    skiff_file *file = NULL;
    skiff_err err = skiff_storage_open(u->storage, u->zip_path, SKIFF_FILE_READ, offset, &file);
    size_t done = 0;
    while (err == SKIFF_OK && done < size) {
        size_t got = 0;
        err = skiff_file_read(file, (unsigned char *)buffer + done, size - done, &got);
        if (err == SKIFF_OK && got == 0) {
            err = SKIFF_ERR_STORAGE_IO;
        }
        done += got;
    }
    const skiff_err closed = skiff_file_close(file);
    return err != SKIFF_OK ? err : closed;
}

/* Finds the end record in the zip's last bytes: the one whose comment ends exactly at the end of
 * the file and whose directory ends where it starts, so a signature inside a comment is never taken
 * for it. */
static skiff_err read_end(unpacker *u) {
    const size_t tail_bytes =
        u->zip_size < SKIFF_UNPACK_TAIL_MAX ? (size_t)u->zip_size : SKIFF_UNPACK_TAIL_MAX;
    if (tail_bytes < ZIP_END_BYTES) {
        return damaged();
    }
    unsigned char *tail = u->in;
    const uint64_t tail_offset = u->zip_size - tail_bytes;
    skiff_err err = read_at(u, tail_offset, tail, tail_bytes);
    if (err != SKIFF_OK) {
        return err;
    }
    for (size_t at = tail_bytes - ZIP_END_BYTES + 1; at-- > 0;) {
        const unsigned char *end = tail + at;
        if (skiff_zip_le32(end) != ZIP_END_SIGNATURE ||
            at + ZIP_END_BYTES + skiff_zip_le16(end + ZIP_END_COMMENT_LENGTH) != tail_bytes) {
            continue;
        }
        const uint16_t entries = skiff_zip_le16(end + ZIP_END_ENTRIES);
        u->directory_bytes = skiff_zip_le32(end + ZIP_END_DIRECTORY_SIZE);
        u->directory_offset = skiff_zip_le32(end + ZIP_END_DIRECTORY_OFFSET);
        u->entry_count = entries;
        const uint64_t end_offset = tail_offset + at;
        if (skiff_zip_le16(end + ZIP_END_DISK) != 0 ||
            skiff_zip_le16(end + ZIP_END_DIRECTORY_DISK) != 0 ||
            skiff_zip_le16(end + ZIP_END_DISK_ENTRIES) != entries || entries == ZIP_ZIP64_U16 ||
            u->directory_bytes == ZIP_ZIP64_U32 || u->directory_offset == ZIP_ZIP64_U32 ||
            entries == 0 || entries > SKIFF_UNPACK_ENTRIES_MAX ||
            u->directory_bytes > DIRECTORY_MAX ||
            (uint64_t)u->directory_offset + u->directory_bytes != end_offset) {
            continue;
        }
        return SKIFF_OK;
    }
    return damaged();
}

/* Takes an entry of the directory as the game when it is a file larger than the game so far. */
static void consider(unpacker *u, const unsigned char *header, const char *name,
                     size_t name_length) {
    const uint32_t size = skiff_zip_le32(header + ZIP_CENTRAL_SIZE);
    if (name[name_length - 1] == FOLDER_MARK || (u->has_game && size <= u->game.size)) {
        return;
    }
    entry *game = &u->game;
    memcpy(game->name, name, name_length);
    game->name[name_length] = '\0';
    game->name_length = name_length;
    game->flags = skiff_zip_le16(header + ZIP_CENTRAL_FLAGS);
    game->method = skiff_zip_le16(header + ZIP_CENTRAL_METHOD);
    game->crc = skiff_zip_le32(header + ZIP_CENTRAL_CRC);
    game->compressed = skiff_zip_le32(header + ZIP_CENTRAL_COMPRESSED);
    game->size = size;
    game->local_offset = skiff_zip_le32(header + ZIP_CENTRAL_OFFSET);
    u->has_game = 1;
}

/* Walks the central directory, entry by entry and exactly to its end, for the largest file. */
static skiff_err read_directory(unpacker *u) {
    unsigned char *directory = u->in;
    skiff_err err = read_at(u, u->directory_offset, directory, u->directory_bytes);
    if (err != SKIFF_OK) {
        return err;
    }
    size_t at = 0;
    for (uint16_t i = 0; i < u->entry_count; i++) {
        if (u->directory_bytes - at < ZIP_CENTRAL_BYTES) {
            return damaged();
        }
        const unsigned char *header = directory + at;
        const size_t name_length = skiff_zip_le16(header + ZIP_CENTRAL_NAME_LENGTH);
        const size_t record_bytes = ZIP_CENTRAL_BYTES + name_length +
                                    skiff_zip_le16(header + ZIP_CENTRAL_EXTRA_LENGTH) +
                                    skiff_zip_le16(header + ZIP_CENTRAL_COMMENT_LENGTH);
        if (skiff_zip_le32(header) != ZIP_CENTRAL_SIGNATURE || name_length == 0 ||
            name_length > SKIFF_UNPACK_NAME_MAX || record_bytes > u->directory_bytes - at ||
            skiff_zip_le16(header + ZIP_CENTRAL_DISK) != 0) {
            return damaged();
        }
        consider(u, header, (const char *)header + ZIP_CENTRAL_BYTES, name_length);
        at += record_bytes;
    }
    return at == u->directory_bytes && u->has_game ? SKIFF_OK : damaged();
}

/* The game's entry is one Skiff unpacks, and its local header agrees and sits before the
 * directory: then data_offset is where its data starts. */
static skiff_err check_game(unpacker *u, const char *const *extensions) {
    const entry *game = &u->game;
    if ((game->flags & ENCRYPTION_FLAGS) != 0 ||
        (game->method != ZIP_METHOD_STORED && game->method != ZIP_METHOD_DEFLATE) ||
        (game->method == ZIP_METHOD_STORED && game->compressed != game->size) ||
        game->size > SKIFF_UNPACK_GAME_MAX || game->compressed == ZIP_ZIP64_U32 ||
        game->local_offset == ZIP_ZIP64_U32 ||
        !has_extension(game->name, game->name_length, extensions)) {
        return damaged();
    }
    unsigned char *local = u->in;
    skiff_err err = read_at(u, game->local_offset, local, ZIP_LOCAL_BYTES + game->name_length);
    if (err != SKIFF_OK) {
        return err;
    }
    const uint64_t data_offset = (uint64_t)game->local_offset + ZIP_LOCAL_BYTES +
                                 skiff_zip_le16(local + ZIP_LOCAL_NAME_LENGTH) +
                                 skiff_zip_le16(local + ZIP_LOCAL_EXTRA_LENGTH);
    if (skiff_zip_le32(local) != ZIP_LOCAL_SIGNATURE ||
        skiff_zip_le16(local + ZIP_LOCAL_METHOD) != game->method ||
        skiff_zip_le16(local + ZIP_LOCAL_NAME_LENGTH) != game->name_length ||
        memcmp(local + ZIP_LOCAL_BYTES, game->name, game->name_length) != 0 ||
        data_offset + game->compressed > u->directory_offset) {
        return damaged();
    }
    u->data_offset = data_offset;
    return SKIFF_OK;
}

/* "ms0:/ROMS/nes" for "ms0:/ROMS/nes/Game.nes"; 0 without a folder. */
static int folder_of(const char *path, char *out, size_t out_size) {
    const char *slash = strrchr(path, FOLDER_MARK);
    if (slash == NULL || slash == path || (size_t)(slash - path) >= out_size) {
        return 0;
    }
    memcpy(out, path, (size_t)(slash - path));
    out[slash - path] = '\0';
    return 1;
}

/* Feeds the game's compressed bytes, a buffer at a time, through copy or inflate into out_file,
 * stopping at the declared sizes; *crc is the CRC-32 of what was written. */
static skiff_err copy_data(unpacker *u, skiff_file *zip, skiff_file *out_file, uint32_t *crc) {
    const entry *game = &u->game;
    z_stream inflater;
    memset(&inflater, 0, sizeof inflater);
    const int deflated = game->method == ZIP_METHOD_DEFLATE;
    if (deflated && inflateInit2(&inflater, RAW_DEFLATE_WINDOW_BITS) != Z_OK) {
        return SKIFF_ERR_NO_MEMORY;
    }
    skiff_err err = SKIFF_OK;
    uint64_t read = 0;
    uint64_t written = 0;
    int ended = !deflated;
    uLong sum = crc32(0L, Z_NULL, 0);
    while (err == SKIFF_OK && read < game->compressed) {
        if (u->should_stop != NULL && u->should_stop(u->stop_ctx)) {
            err = SKIFF_ERR_CANCELLED;
            break;
        }
        const uint64_t left = game->compressed - read;
        const size_t want =
            left < SKIFF_UNPACK_BUFFER_BYTES ? (size_t)left : SKIFF_UNPACK_BUFFER_BYTES;
        size_t got = 0;
        err = skiff_file_read(zip, u->in, want, &got);
        if (err == SKIFF_OK && got == 0) {
            err = damaged();
        }
        if (err != SKIFF_OK) {
            break;
        }
        read += got;
        if (!deflated) {
            sum = crc32(sum, u->in, (uInt)got);
            written += got;
            err = skiff_file_write(out_file, u->in, got);
            continue;
        }
        inflater.next_in = u->in;
        inflater.avail_in = (uInt)got;
        /* One buffer of input can inflate to many of output (a game padded with blank space):
         * output is taken a buffer at a time, asking about a cancel before each, until the input
         * is used up and the last buffer was not filled, so nothing zlib holds back is left. */
        while (err == SKIFF_OK && !ended) {
            if (u->should_stop != NULL && u->should_stop(u->stop_ctx)) {
                err = SKIFF_ERR_CANCELLED;
                break;
            }
            inflater.next_out = u->out;
            inflater.avail_out = (uInt)SKIFF_UNPACK_BUFFER_BYTES;
            const int status = inflate(&inflater, Z_NO_FLUSH);
            const size_t produced = SKIFF_UNPACK_BUFFER_BYTES - inflater.avail_out;
            /* Nothing more from this input: the next buffer of it carries on. */
            if (status == Z_BUF_ERROR && produced == 0 && inflater.avail_in == 0) {
                break;
            }
            if ((status != Z_OK && status != Z_STREAM_END) || produced > game->size - written) {
                err = damaged();
                break;
            }
            sum = crc32(sum, u->out, (uInt)produced);
            written += produced;
            if (produced > 0) {
                err = skiff_file_write(out_file, u->out, produced);
            }
            ended = status == Z_STREAM_END;
            if (inflater.avail_in == 0 && inflater.avail_out > 0) {
                break;
            }
        }
        /* Deflate data that ends before its declared compressed size is not this entry's. */
        if (err == SKIFF_OK && ended && (inflater.avail_in > 0 || read < game->compressed)) {
            err = damaged();
        }
    }
    if (deflated) {
        inflateEnd(&inflater);
    }
    if (err == SKIFF_OK && (!ended || written != game->size)) {
        err = damaged();
    }
    *crc = (uint32_t)sum;
    return err;
}

/* Writes the game to out_path; the caller removes it on any error. */
static skiff_err write_game(unpacker *u, uint32_t *crc) {
    skiff_file *zip = NULL;
    skiff_err err =
        skiff_storage_open(u->storage, u->zip_path, SKIFF_FILE_READ, u->data_offset, &zip);
    if (err != SKIFF_OK) {
        return err;
    }
    skiff_file *out_file = NULL;
    err = skiff_storage_open(u->storage, u->out_path, SKIFF_FILE_REPLACE, 0, &out_file);
    if (err == SKIFF_OK) {
        err = copy_data(u, zip, out_file, crc);
        if (err == SKIFF_OK) {
            err = skiff_file_sync(out_file);
        }
        const skiff_err closed = skiff_file_close(out_file);
        err = err != SKIFF_OK ? err : closed;
    }
    const skiff_err zip_closed = skiff_file_close(zip);
    return err != SKIFF_OK ? err : zip_closed;
}

static skiff_err unpack(unpacker *u, const char *const *extensions, int has_expected_crc32,
                        uint32_t expected_crc32, skiff_unpack_result *result) {
    skiff_err err = read_end(u);
    if (err == SKIFF_OK) {
        err = read_directory(u);
    }
    if (err == SKIFF_OK) {
        err = check_game(u, extensions);
    }
    /* A game half unpacked when the power went is replaced anyway: its room counts as free. */
    if (err == SKIFF_OK) {
        err = skiff_storage_remove(u->storage, u->out_path);
        err = err == SKIFF_ERR_STORAGE_NOT_FOUND ? SKIFF_OK : err;
    }
    if (err == SKIFF_OK) {
        char folder[SKIFF_STORAGE_PATH_MAX];
        err = folder_of(u->out_path, folder, sizeof folder)
                  ? skiff_storage_check_room(u->storage, folder, u->game.size)
                  : SKIFF_ERR_INVALID_ARG;
    }
    if (err != SKIFF_OK) {
        return err;
    }
    uint32_t crc = 0;
    err = write_game(u, &crc);
    if (err == SKIFF_OK && crc != u->game.crc) {
        err = damaged();
    }
    if (err == SKIFF_OK && has_expected_crc32 && crc != expected_crc32) {
        err = SKIFF_ERR_ROMM_CHECKSUM;
    }
    if (err == SKIFF_OK) {
        result->size = u->game.size;
        result->crc32 = crc;
    }
    return err;
}

skiff_err skiff_unpack_largest(skiff_storage *storage, const char *zip_path, uint64_t zip_size,
                               const char *const *extensions, int has_expected_crc32,
                               uint32_t expected_crc32, const char *out_path,
                               skiff_unpack_stop_fn should_stop, void *stop_ctx,
                               skiff_unpack_result *result) {
    if (result != NULL) {
        memset(result, 0, sizeof *result);
    }
    if (storage == NULL || zip_path == NULL || extensions == NULL || extensions[0] == NULL ||
        out_path == NULL || result == NULL) {
        return SKIFF_ERR_INVALID_ARG;
    }
    unpacker *u = calloc(1, sizeof *u);
    unsigned char *in = malloc(SKIFF_UNPACK_BUFFER_BYTES);
    unsigned char *out = malloc(SKIFF_UNPACK_BUFFER_BYTES);
    skiff_err err = SKIFF_ERR_NO_MEMORY;
    if (u != NULL && in != NULL && out != NULL) {
        u->storage = storage;
        u->zip_path = zip_path;
        u->zip_size = zip_size;
        u->out_path = out_path;
        u->should_stop = should_stop;
        u->stop_ctx = stop_ctx;
        u->in = in;
        u->out = out;
        err = unpack(u, extensions, has_expected_crc32, expected_crc32, result);
    }
    if (err != SKIFF_OK) {
        memset(result, 0, sizeof *result);
        /* Best effort: what is left is "<target>.unpack", which a cancel or the next attempt
         * replaces or removes; the refusal's reason is what the player needs. */
        (void)skiff_storage_remove(storage, out_path);
    }
    free(out);
    free(in);
    free(u);
    return err;
}
