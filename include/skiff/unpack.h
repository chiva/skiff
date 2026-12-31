#ifndef SKIFF_UNPACK_H
#define SKIFF_UNPACK_H

/*
 * Taking a cartridge out of the .zip RomM stores it in, once the whole .zip is downloaded
 * (skiff_download_spec.check). RomM's CRC-32 for a ROM stored as one .zip is that of the zip's
 * largest file, not of the archive (RomM 5.4+, hash_largest_member()), so that file is the game:
 * it is unpacked, and its CRC-32 is checked against the zip's own and, when RomM has one, against
 * RomM's. The archive
 * comes from RomM and is untrusted, so it is read in the order the unit reader uses
 * (src/saves/unit_read.c): the end record and the central directory first, refused whole at the
 * first problem, then the game's local header, then its data, copied or inflated up to the
 * declared size. Nothing is written before the directory and the local header pass, and a refusal
 * removes what was written.
 *
 * Only what a cartridge zip needs: one disk, no ZIP64, no encryption, stored or deflated, at most
 * SKIFF_UNPACK_ENTRIES_MAX entries. Names inside are never used as paths: the game goes to
 * out_path, which the caller planned (skiff/install.h).
 */

#include <stddef.h>
#include <stdint.h>

#include "skiff/error.h"
#include "skiff/storage.h"

/* The game is unpacked into "<target>" SKIFF_UNPACK_SUFFIX next to the download, then takes the
 * .part file's place (src/jobs/runner.c); a cancel or a refusal removes it. */
#define SKIFF_UNPACK_SUFFIX ".unpack"
/* The largest game unpacked. No cartridge Skiff installs comes near it (a GBA game is at most
 * 32 MiB, a SNES one 6 MiB): a zip that declares more (a bomb, or not a cartridge) is refused
 * before anything is written, rather than keep the PSP busy for minutes. Memory does not grow with
 * it: the game is streamed through fixed buffers. */
#define SKIFF_UNPACK_GAME_MAX ((uint64_t)64 * 1024 * 1024)
/* Entries a cartridge zip may hold: the game, and the odd readme or folder beside it. */
#define SKIFF_UNPACK_ENTRIES_MAX 64
/* The longest name an entry may have (a FAT name is at most 255 bytes, a folder adds to it). */
#define SKIFF_UNPACK_NAME_MAX 512
/* The end record is at most this far from the end: the record and the longest comment. */
#define SKIFF_UNPACK_TAIL_MAX ((size_t)22 + 65535U)
/* Reads and writes go through heap buffers this large: the PSP's worker thread has a 32 KB stack,
 * and fewer, larger writes are faster on the Memory Stick (skiff/download.h). */
#define SKIFF_UNPACK_BUFFER_BYTES ((size_t)256 * 1024)

/* Asked before every buffer: nonzero stops the unpacking (the player cancelled, Skiff is
 * quitting). */
typedef int (*skiff_unpack_stop_fn)(void *ctx);

typedef struct skiff_unpack_result {
    /* The game as unpacked: its size and CRC-32. */
    uint64_t size;
    uint32_t crc32;
} skiff_unpack_result;

/*
 * Unpacks the largest file of the zip at zip_path (zip_size bytes, as downloaded) into out_path,
 * replacing anything there (a game left half unpacked by a power cut is removed before the free
 * space is checked), and fills *result. should_stop (NULL for never) is asked before every buffer.
 * extensions (dot included, NULL-terminated, compared ignoring case) are those the game may have;
 * with has_expected_crc32, its CRC-32 must be expected_crc32. Errors, with out_path removed:
 *   - SKIFF_ERR_ROMM_ARCHIVE_DAMAGED: not a zip Skiff reads (no end record, several disks, ZIP64,
 *     more than SKIFF_UNPACK_ENTRIES_MAX entries, a directory or local header out of place, a
 *     local header with another name or method than the directory's, encryption, a method other
 *     than stored or deflate, damaged deflate data, a size or CRC-32 other than the directory's:
 *     the local header's own are not read); no file in it; a largest file (the first of the
 *     largest, in the directory's order) without one of extensions, or over
 *     SKIFF_UNPACK_GAME_MAX;
 *   - SKIFF_ERR_ROMM_CHECKSUM: the game is whole, but not the one RomM lists;
 *   - SKIFF_ERR_CANCELLED once should_stop said so;
 *   - skiff_storage_check_room()'s error for the game's size in out_path's folder, before anything
 *     is written; the storage's error; SKIFF_ERR_NO_MEMORY;
 *   - SKIFF_ERR_INVALID_ARG for a NULL argument or an empty extension list.
 */
skiff_err skiff_unpack_largest(skiff_storage *storage, const char *zip_path, uint64_t zip_size,
                               const char *const *extensions, int has_expected_crc32,
                               uint32_t expected_crc32, const char *out_path,
                               skiff_unpack_stop_fn should_stop, void *stop_ctx,
                               skiff_unpack_result *result);

#endif
