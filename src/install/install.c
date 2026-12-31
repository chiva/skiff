#include "skiff/install.h"

#include <stdio.h>
#include <string.h>

#include "skiff/download.h"
#include "skiff/unpack.h"

#define PATH_SEPARATOR "/"
#define EXTENSION_MARK '.'
/* Between the extensions of a job's unpack list (skiff/jobs.h). */
#define EXTENSION_SEPARATOR " "
/* " [<rom id>]": a blank, brackets, and up to 20 digits for a 64-bit id. */
#define ROM_ID_SUFFIX_FORMAT " [%llu]"
#define ROM_ID_SUFFIX_MAX 24
/* UTF-8 continuation bytes are 10xxxxxx: a name is only cut before a byte that is not one. */
#define UTF8_CONTINUATION_MASK 0xC0U
#define UTF8_CONTINUATION 0x80U

static const char *const PSP_EXTENSIONS[] = {".iso", ".cso", ".zso", NULL};
/* A PSP game stored as CHD, which the PSP cannot run: RomM converts it, to CSO first (the smallest
 * download over the PSP's Wi-Fi), else ZSO, else ISO. */
static const char *const PSP_CONVERT_EXTENSIONS[] = {".chd", NULL};
static const skiff_romm_format PSP_CONVERT_FORMATS[] = {
    SKIFF_ROMM_FORMAT_CSO, SKIFF_ROMM_FORMAT_ZSO, SKIFF_ROMM_FORMAT_ISO, SKIFF_ROMM_FORMAT_STORED};

/* A PS1 game runs as the EBOOT.PBP of a folder of its own in PSP/GAME, on the PSP's own PS1
 * emulator: a .pbp as stored, or a disc stored as CHD or as a cue sheet with its tracks, which RomM
 * converts into one, as it does a game of several discs from the .m3u playlist in their folder. */
#define PS1_EBOOT_NAME "EBOOT.PBP"
static const char *const PS1_EXTENSIONS[] = {".pbp", NULL};
static const char *const PS1_CONVERT_EXTENSIONS[] = {".chd", ".cue", ".m3u", NULL};
static const char *const PS1_SHEET_EXTENSIONS[] = {".cue", NULL};
static const char *const PS1_PLAYLIST_EXTENSIONS[] = {".m3u", NULL};
static const skiff_romm_format PS1_CONVERT_FORMATS[] = {SKIFF_ROMM_FORMAT_PBP,
                                                        SKIFF_ROMM_FORMAT_STORED};

/* Systems the PSP plays through emulators: a cartridge's one file in roms:/<RomM slug>, where the
 * player points the emulator of their choice; as stored, or unpacked from the .zip RomM's library
 * keeps it in (skiff/unpack.h), so every emulator can open it. */
#define ROMS_FOLDER(slug) SKIFF_STORAGE_ROOT_ROMS "/" slug
static const char *const CARTRIDGE_ARCHIVES[] = {".zip", NULL};
static const char *const NES_EXTENSIONS[] = {".nes", NULL};
static const char *const SNES_EXTENSIONS[] = {".sfc", ".smc", NULL};
static const char *const GB_EXTENSIONS[] = {".gb", NULL};
static const char *const GBC_EXTENSIONS[] = {".gbc", NULL};
static const char *const GBA_EXTENSIONS[] = {".gba", NULL};

/* One entry per platform Skiff installs (docs/development/adding-a-platform.md). */
static const skiff_installer INSTALLERS[] = {
    {"psp", PSP_EXTENSIONS, PSP_CONVERT_EXTENSIONS, PSP_CONVERT_FORMATS, NULL, NULL, NULL,
     SKIFF_STORAGE_ROOT_GAMES, NULL, NULL},
    {"psx", PS1_EXTENSIONS, PS1_CONVERT_EXTENSIONS, PS1_CONVERT_FORMATS, PS1_SHEET_EXTENSIONS,
     PS1_PLAYLIST_EXTENSIONS, NULL, SKIFF_STORAGE_ROOT_PS1_GAMES, PS1_EBOOT_NAME, NULL},
    {"nes", NES_EXTENSIONS, NULL, NULL, NULL, NULL, CARTRIDGE_ARCHIVES, ROMS_FOLDER("nes"), NULL,
     NULL},
    {"snes", SNES_EXTENSIONS, NULL, NULL, NULL, NULL, CARTRIDGE_ARCHIVES, ROMS_FOLDER("snes"), NULL,
     NULL},
    {"gb", GB_EXTENSIONS, NULL, NULL, NULL, NULL, CARTRIDGE_ARCHIVES, ROMS_FOLDER("gb"), NULL,
     NULL},
    {"gbc", GBC_EXTENSIONS, NULL, NULL, NULL, NULL, CARTRIDGE_ARCHIVES, ROMS_FOLDER("gbc"), NULL,
     NULL},
    {"gba", GBA_EXTENSIONS, NULL, NULL, NULL, NULL, CARTRIDGE_ARCHIVES, ROMS_FOLDER("gba"), NULL,
     NULL},
};

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static int equals_ignoring_case(const char *a, const char *b) {
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        if (ascii_lower(*a) != ascii_lower(*b)) {
            return 0;
        }
    }
    return *a == '\0' && *b == '\0';
}

const skiff_installer *skiff_install_find_installer(const char *romm_platform_slug) {
    if (romm_platform_slug == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < sizeof INSTALLERS / sizeof INSTALLERS[0]; i++) {
        if (equals_ignoring_case(romm_platform_slug, INSTALLERS[i].romm_platform_slug)) {
            return &INSTALLERS[i];
        }
    }
    return NULL;
}

const skiff_installer *skiff_install_installer_at(size_t index) {
    return index < sizeof INSTALLERS / sizeof INSTALLERS[0] ? &INSTALLERS[index] : NULL;
}

/* The name's extension, dot included ("" without one); a leading dot does not start one. */
static const char *extension_of(const char *name) {
    const char *dot = strrchr(name, EXTENSION_MARK);
    return dot != NULL && dot != name ? dot : name + strlen(name);
}

/* Whether name's extension is one of extensions (NULL-terminated; NULL for none). */
static int has_extension(const char *const *extensions, const char *name) {
    const char *extension = extension_of(name);
    for (const char *const *accepted = extensions; accepted != NULL && *accepted != NULL;
         accepted++) {
        if (equals_ignoring_case(extension, *accepted)) {
            return 1;
        }
    }
    return 0;
}

skiff_install_support skiff_install_check(const skiff_installer *installer,
                                          const skiff_romm_rom_summary *rom,
                                          const skiff_romm_file *file) {
    if (installer == NULL || rom == NULL || file == NULL) {
        return SKIFF_INSTALL_UNKNOWN_EXTENSION;
    }
    const int playlist = has_extension(installer->playlist_extensions, file->file_name);
    if (rom->multiple_files && !playlist &&
        !has_extension(installer->sheet_extensions, file->file_name)) {
        return SKIFF_INSTALL_MULTIPLE_FILES;
    }
    if (!rom->multiple_files && playlist) {
        return SKIFF_INSTALL_LONE_PLAYLIST;
    }
    if (rom->name_status != SKIFF_ROMM_NAME_OK || file->name_status != SKIFF_ROMM_NAME_OK) {
        return SKIFF_INSTALL_UNUSABLE_NAME;
    }
    if (has_extension(installer->extensions, file->file_name)) {
        return SKIFF_INSTALL_SUPPORTED;
    }
    if (has_extension(installer->archive_extensions, file->file_name)) {
        return SKIFF_INSTALL_NEEDS_UNPACKING;
    }
    return has_extension(installer->convert_extensions, file->file_name)
               ? SKIFF_INSTALL_NEEDS_CONVERSION
               : SKIFF_INSTALL_UNKNOWN_EXTENSION;
}

int skiff_install_unpacks(const skiff_installer *installer, const char *file_name) {
    return installer != NULL && file_name != NULL &&
           has_extension(installer->archive_extensions, file_name);
}

skiff_err skiff_install_unpack_extensions(const skiff_installer *installer, const char *file_name,
                                          char *out, size_t out_size) {
    if (installer == NULL || file_name == NULL || out == NULL || out_size == 0) {
        return SKIFF_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    if (!skiff_install_unpacks(installer, file_name)) {
        return SKIFF_OK;
    }
    size_t used = 0;
    for (const char *const *extension = installer->extensions; *extension != NULL; extension++) {
        const int written = snprintf(out + used, out_size - used, "%s%s",
                                     used > 0 ? EXTENSION_SEPARATOR : "", *extension);
        if (written < 0 || (size_t)written >= out_size - used) {
            out[0] = '\0';
            return SKIFF_ERR_BUFFER_TOO_SMALL;
        }
        used += (size_t)written;
    }
    return SKIFF_OK;
}

/* rom's only stored file with one of extensions (NULL-terminated; NULL for none); NULL when it has
 * none or several. */
static const skiff_romm_file *only_file_with(const char *const *extensions,
                                             const skiff_romm_rom *rom) {
    const skiff_romm_file *found = NULL;
    for (size_t i = 0; i < rom->stored_count; i++) {
        if (has_extension(extensions, rom->files[i].file_name)) {
            if (found != NULL) {
                return NULL;
            }
            found = &rom->files[i];
        }
    }
    return found;
}

int skiff_install_entry_file(const skiff_installer *installer, const skiff_romm_rom *rom,
                             skiff_romm_file *out) {
    if (installer == NULL || rom == NULL || out == NULL) {
        return 0;
    }
    if (rom->file_count == 1 && rom->stored_count == 1) {
        *out = rom->files[0];
        return 1;
    }
    if (rom->stored_count != rom->file_count) {
        return 0;
    }
    const skiff_romm_file *entry = only_file_with(installer->sheet_extensions, rom);
    /* A single cue can stand for its tracks, but cannot include another disc stored
     * as a CHD. Ask for the playlist in that case, or refuse a partial install. */
    if (entry != NULL && installer->playlist_extensions != NULL) {
        for (size_t i = 0; i < rom->stored_count; i++) {
            const char *name = rom->files[i].file_name;
            if (&rom->files[i] != entry && has_extension(installer->convert_extensions, name) &&
                !has_extension(installer->playlist_extensions, name)) {
                entry = NULL;
                break;
            }
        }
    }
    if (entry == NULL) {
        entry = only_file_with(installer->playlist_extensions, rom);
    }
    if (entry == NULL || entry->id == 0) {
        return 0;
    }
    *out = *entry;
    out->size = rom->summary.size;
    out->has_crc32 = rom->summary.has_crc32;
    out->crc32 = rom->summary.crc32;
    return 1;
}

skiff_romm_format skiff_install_format_for(const skiff_installer *installer, const char *file_name,
                                           unsigned offered) {
    if (installer == NULL || file_name == NULL || installer->convert_formats == NULL ||
        !has_extension(installer->convert_extensions, file_name)) {
        return SKIFF_ROMM_FORMAT_STORED;
    }
    for (const skiff_romm_format *f = installer->convert_formats; *f != SKIFF_ROMM_FORMAT_STORED;
         f++) {
        if ((offered & (1U << (unsigned)*f)) != 0) {
            return *f;
        }
    }
    return SKIFF_ROMM_FORMAT_STORED;
}

uint64_t skiff_install_expected_bytes(uint64_t stored_size, skiff_romm_format format) {
    if (format == SKIFF_ROMM_FORMAT_STORED) {
        return stored_size;
    }
    if (stored_size >= SKIFF_STORAGE_MAX_FILE_BYTES / SKIFF_INSTALL_CONVERTED_PERCENT * 100U) {
        return SKIFF_STORAGE_MAX_FILE_BYTES;
    }
    return stored_size * SKIFF_INSTALL_CONVERTED_PERCENT / 100U;
}

uint64_t skiff_install_needed_bytes(uint64_t stored_size, skiff_romm_format format, int unpacks) {
    if (!unpacks) {
        return skiff_install_expected_bytes(stored_size, format);
    }
    if (stored_size >= SKIFF_STORAGE_MAX_FILE_BYTES / SKIFF_INSTALL_UNPACKED_PERCENT * 100U) {
        return SKIFF_STORAGE_MAX_FILE_BYTES;
    }
    return stored_size * SKIFF_INSTALL_UNPACKED_PERCENT / 100U;
}

/* Whether installer asks RomM for format: one of its convert_formats. */
static int converts_to(const skiff_installer *installer, skiff_romm_format format) {
    for (const skiff_romm_format *f = installer->convert_formats;
         f != NULL && *f != SKIFF_ROMM_FORMAT_STORED; f++) {
        if (*f == format) {
            return 1;
        }
    }
    return 0;
}

skiff_install_state skiff_install_state_of(const skiff_install_manifest *manifest,
                                           const skiff_romm_rom_summary *rom) {
    if (manifest == NULL || rom == NULL) {
        return SKIFF_INSTALL_NOT_INSTALLED;
    }
    const skiff_install_record *record = skiff_install_manifest_find_rom(manifest, rom->id);
    if (record == NULL) {
        return SKIFF_INSTALL_NOT_INSTALLED;
    }
    /* A converted file's record keeps RomM's file apart from the file on the Memory Stick. */
    const uint64_t size = record->has_source ? record->source_size : record->size;
    const int has_crc32 = record->has_source ? record->has_source_crc32 : record->has_crc32;
    const uint32_t crc32 = record->has_source ? record->source_crc32 : record->crc32;
    const int crc_differs = has_crc32 && rom->has_crc32 && crc32 != rom->crc32;
    return size != rom->size || crc_differs ? SKIFF_INSTALL_CHANGED : SKIFF_INSTALL_INSTALLED;
}

/* ---- Planning a download ---- */

/* What a candidate path is to this ROM file. */
typedef enum candidate_use {
    CANDIDATE_FREE,
    /* Skiff's recorded copy of this ROM file is there. */
    CANDIDATE_OWN,
    CANDIDATE_TAKEN,
} candidate_use;

typedef struct planner {
    const skiff_installer *installer;
    const skiff_romm_rom_summary *rom;
    const skiff_romm_file *file;
    /* What the downloaded file is named from: the file's name, or for a file RomM converts that
     * name with the format's extension, for an archive Skiff unpacks with the installer's first
     * extension; for a game that gets a folder, the folder's name (the file's name without its
     * extension). */
    const char *name;
    const skiff_storage_roots *roots;
    const skiff_install_manifest *manifest;
    skiff_storage *storage;
    skiff_install_taken_fn taken;
    void *taken_ctx;
} planner;

/* A download's .part, .resume or .unpack file at path: the download engine and the unpacker trust,
 * replace or delete those, so a name whose ones exist is not free, whoever left them. */
static skiff_err partial_files_present(const planner *p, const char *path, int *present) {
    static const char *const SUFFIXES[] = {SKIFF_DOWNLOAD_PART_SUFFIX, SKIFF_DOWNLOAD_STATE_SUFFIX,
                                           SKIFF_UNPACK_SUFFIX};
    *present = 0;
    for (size_t i = 0; i < sizeof SUFFIXES / sizeof SUFFIXES[0]; i++) {
        char partial[SKIFF_DOWNLOAD_PATH_MAX];
        const int written = snprintf(partial, sizeof partial, "%s%s", path, SUFFIXES[i]);
        if (written < 0 || (size_t)written >= sizeof partial) {
            return SKIFF_ERR_INVALID_ARG;
        }
        uint64_t size = 0;
        const skiff_err err = skiff_storage_size(p->storage, partial, &size);
        if (err == SKIFF_OK) {
            *present = 1;
            return SKIFF_OK;
        }
        if (err != SKIFF_ERR_STORAGE_NOT_FOUND) {
            return err;
        }
    }
    return SKIFF_OK;
}

/* Whether record is an earlier copy of what p downloads. A game folder holds the whole game, so
 * there the ROM alone tells: the file that stands for a PS1 game changes when RomM renames it, or
 * when a disc and a playlist join a cue sheet. */
static int is_own_copy(const planner *p, const skiff_install_record *record) {
    return record->rom_id == p->rom->id && (p->installer->folder_file_name != NULL ||
                                            strcmp(record->file_name, p->file->file_name) == 0);
}

/* The record of Skiff's earlier copy of what p downloads: this file's, or for a game folder any of
 * its ROM's (is_own_copy()); NULL when there is none. */
static const skiff_install_record *own_record(const planner *p) {
    const skiff_install_record *exact =
        skiff_install_manifest_find(p->manifest, p->rom->id, p->file->file_name);
    return exact != NULL || p->installer->folder_file_name == NULL
               ? exact
               : skiff_install_manifest_find_rom(p->manifest, p->rom->id);
}

/* The folder path is in ("ms0:/PSP/GAME/Game" for "ms0:/PSP/GAME/Game/EBOOT.PBP"); 0 when it
 * does not fit out. */
static int folder_of(const char *path, char *out, size_t out_size) {
    const char *last_slash = strrchr(path, PATH_SEPARATOR[0]);
    const size_t length = last_slash != NULL ? (size_t)(last_slash - path) : 0;
    if (length == 0 || length >= out_size) {
        return 0;
    }
    memcpy(out, path, length);
    out[length] = '\0';
    return 1;
}

/* Whether the game folder that path (a file in it) names is one Skiff must not write into: its own
 * (app:) always, and any other that exists unless Skiff recorded this game at path (ours) and
 * its copy is still there. */
static skiff_err game_folder_taken(const planner *p, const char *path, int ours, int *is_taken) {
    char folder[SKIFF_STORAGE_PATH_MAX];
    if (!folder_of(path, folder, sizeof folder)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    *is_taken = 1;
    if (equals_ignoring_case(folder, p->roots->app)) {
        return SKIFF_OK;
    }
    *is_taken = 0;
    if (ours) {
        uint64_t size = 0;
        const skiff_err copy_err = skiff_storage_size(p->storage, path, &size);
        if (copy_err != SKIFF_ERR_STORAGE_NOT_FOUND) {
            return copy_err;
        }
    }
    skiff_storage_info info;
    const skiff_err err = skiff_storage_stat(p->storage, folder, &info);
    if (err == SKIFF_OK) {
        *is_taken = 1;
    }
    return err == SKIFF_ERR_STORAGE_NOT_FOUND ? SKIFF_OK : err;
}

/* Whether logical can take this ROM file, with path set to it resolved. */
static skiff_err judge(const planner *p, const char *logical, char *path, size_t path_size,
                       candidate_use *use) {
    const skiff_err err = skiff_storage_resolve(p->roots, logical, path, path_size);
    if (err != SKIFF_OK) {
        return err;
    }
    const skiff_install_record *record = skiff_install_manifest_find_path(p->manifest, logical);
    const int ours = record != NULL && is_own_copy(p, record);
    if ((record != NULL && !ours) || (p->taken != NULL && p->taken(p->taken_ctx, logical))) {
        *use = CANDIDATE_TAKEN;
        return SKIFF_OK;
    }
    if (p->installer->folder_file_name != NULL) {
        int folder_taken = 0;
        const skiff_err folder_err = game_folder_taken(p, path, ours, &folder_taken);
        if (folder_err != SKIFF_OK) {
            return folder_err;
        }
        if (folder_taken) {
            *use = CANDIDATE_TAKEN;
            return SKIFF_OK;
        }
    }
    int partial = 0;
    const skiff_err partial_err = partial_files_present(p, path, &partial);
    if (partial_err != SKIFF_OK) {
        return partial_err;
    }
    if (partial) {
        *use = CANDIDATE_TAKEN;
        return SKIFF_OK;
    }
    uint64_t size = 0;
    const skiff_err size_err = skiff_storage_size(p->storage, path, &size);
    if (size_err == SKIFF_ERR_STORAGE_NOT_FOUND) {
        *use = CANDIDATE_FREE;
        return SKIFF_OK;
    }
    if (size_err != SKIFF_OK) {
        return size_err;
    }
    /* A file is there: Skiff's own copy of this ROM file, or one it must not touch. A copy of
     * another size was replaced outside Skiff since it was recorded, so it is no longer Skiff's.
     * (The CRC-32 is not checked: that would mean reading a whole game.) */
    *use = ours && size == record->size ? CANDIDATE_OWN : CANDIDATE_TAKEN;
    return SKIFF_OK;
}

static int join(const char *dir, const char *name, char *out, size_t out_size) {
    const int written = snprintf(out, out_size, "%s" PATH_SEPARATOR "%s", dir, name);
    return written > 0 && (size_t)written < out_size;
}

/*
 * name with " [<rom id>]" before extension, which is where name's extension starts (its end for a
 * folder's name, which has none: "Vol. 2" stays whole), the part before it shortened at a
 * character boundary when the whole would not fit a safe name.
 */
static int with_rom_id(const char *name, const char *extension, uint64_t rom_id, char *out,
                       size_t out_size) {
    char suffix[ROM_ID_SUFFIX_MAX];
    snprintf(suffix, sizeof suffix, ROM_ID_SUFFIX_FORMAT, (unsigned long long)rom_id);
    const size_t extension_length = strlen(extension);
    const size_t suffix_length = strlen(suffix);
    size_t stem_length = (size_t)(extension - name);
    if (suffix_length + extension_length >= out_size) {
        return 0;
    }
    const size_t stem_room = out_size - 1 - suffix_length - extension_length;
    if (stem_length > stem_room) {
        stem_length = stem_room;
        while (stem_length > 0 &&
               ((unsigned char)name[stem_length] & UTF8_CONTINUATION_MASK) == UTF8_CONTINUATION) {
            stem_length--;
        }
    }
    if (stem_length == 0) {
        return 0;
    }
    /* stem_room makes it fit; the check is what the compiler can see. */
    const int written =
        snprintf(out, out_size, "%.*s%s%s", (int)stem_length, name, suffix, extension);
    return written > 0 && (size_t)written < out_size;
}

/* Fills out from logical if it is free or Skiff's own copy; *placed says whether it was. */
static skiff_err try_candidate(const planner *p, const char *logical, int renamed,
                               skiff_install_plan *out, int *placed) {
    char path[SKIFF_STORAGE_PATH_MAX];
    candidate_use use = CANDIDATE_TAKEN;
    const skiff_err err = judge(p, logical, path, sizeof path, &use);
    *placed = err == SKIFF_OK && use != CANDIDATE_TAKEN;
    if (*placed) {
        snprintf(out->logical_path, sizeof out->logical_path, "%s", logical);
        snprintf(out->path, sizeof out->path, "%s", path);
        out->replaces_own = use == CANDIDATE_OWN;
        if (out->replaces_own) {
            const skiff_install_record *record =
                skiff_install_manifest_find_path(p->manifest, logical);
            out->own_size = record != NULL ? record->size : 0;
        }
        out->renamed = renamed;
    }
    return err;
}

/* path is where installer puts a file: directly in its folder ("games:/Game.iso" in "games:"),
 * or under its folder_file_name in a game folder there ("ps1games:/Game/EBOOT.PBP"). A record
 * pointing anywhere else (config.ini, a save) is never trusted as a place to download to. */
static int in_target(const skiff_installer *installer, const char *path) {
    const size_t length = strlen(installer->target_dir);
    if (strncmp(path, installer->target_dir, length) != 0 || path[length] != '/' ||
        path[length + 1] == '\0') {
        return 0;
    }
    const char *name = path + length + 1;
    const char *slash = strchr(name, '/');
    if (installer->folder_file_name == NULL) {
        return slash == NULL;
    }
    return slash != NULL && slash != name &&
           equals_ignoring_case(slash + 1, installer->folder_file_name);
}

/* "<target_dir>/<name>", or "<target_dir>/<name>/<folder_file_name>" for a game folder, into out;
 * 0 if it does not fit. */
static int target_path(const skiff_installer *installer, const char *name, char *out,
                       size_t out_size) {
    char folder[SKIFF_STORAGE_PATH_MAX];
    if (installer->folder_file_name == NULL) {
        return join(installer->target_dir, name, out, out_size);
    }
    return join(installer->target_dir, name, folder, sizeof folder) &&
           join(folder, installer->folder_file_name, out, out_size);
}

static skiff_err plan(const skiff_installer *installer, const planner *p, skiff_install_plan *out) {
    int placed = 0;
    /* Skiff's own recorded copy keeps its place, whatever RomM's name cleans to today. */
    const skiff_install_record *own = own_record(p);
    /* ...as long as it is a file of the format asked for (a game folder's file always is). */
    if (own != NULL && in_target(installer, own->path) &&
        (installer->folder_file_name != NULL ||
         equals_ignoring_case(extension_of(own->path), extension_of(p->name)))) {
        const skiff_err err = try_candidate(p, own->path, 0, out, &placed);
        if (err != SKIFF_OK && err != SKIFF_ERR_INVALID_ARG && err != SKIFF_ERR_BUFFER_TOO_SMALL) {
            return err;
        }
        if (placed) {
            return SKIFF_OK;
        }
    }
    char name[SKIFF_STORAGE_NAME_MAX];
    char logical[SKIFF_STORAGE_PATH_MAX];
    skiff_err err = skiff_storage_safe_name(p->name, name, sizeof name);
    if (err != SKIFF_OK) {
        return err;
    }
    if (!target_path(installer, name, logical, sizeof logical)) {
        return SKIFF_ERR_BUFFER_TOO_SMALL;
    }
    err = try_candidate(p, logical, 0, out, &placed);
    if (err != SKIFF_OK || placed) {
        return err;
    }
    char renamed[SKIFF_STORAGE_NAME_MAX];
    const char *extension =
        installer->folder_file_name != NULL ? name + strlen(name) : extension_of(name);
    if (!with_rom_id(name, extension, p->rom->id, renamed, sizeof renamed) ||
        !target_path(installer, renamed, logical, sizeof logical)) {
        return SKIFF_ERR_BUFFER_TOO_SMALL;
    }
    err = try_candidate(p, logical, 1, out, &placed);
    if (err != SKIFF_OK) {
        return err;
    }
    return placed ? SKIFF_OK : SKIFF_ERR_STORAGE_NAME_TAKEN;
}

/* name with format's extension in place of its own into out; 0 if it does not fit. */
static int converted_name(const char *name, skiff_romm_format format, char *out, size_t out_size) {
    const int written = snprintf(out, out_size, "%.*s%c%s", (int)(extension_of(name) - name), name,
                                 EXTENSION_MARK, skiff_romm_format_name(format));
    return written > 0 && (size_t)written < out_size;
}

/* name with installer's first extension in place of its own (an archive's), into out; 0 if it does
 * not fit. */
static int unpacked_name(const skiff_installer *installer, const char *name, char *out,
                         size_t out_size) {
    const int written = snprintf(out, out_size, "%.*s%s", (int)(extension_of(name) - name), name,
                                 installer->extensions[0]);
    return written > 0 && (size_t)written < out_size;
}

/* name without its extension into out, for a game's folder; 0 if nothing is left or it does not
 * fit. */
static int folder_name(const char *name, char *out, size_t out_size) {
    const size_t length = (size_t)(extension_of(name) - name);
    if (length == 0 || length >= out_size) {
        return 0;
    }
    memcpy(out, name, length);
    out[length] = '\0';
    return 1;
}

/* Whether file may be downloaded as format: as stored when the installer runs it, converted into
 * one of the installer's formats when it needs that. */
static int format_fits(const skiff_installer *installer, const skiff_romm_rom_summary *rom,
                       const skiff_romm_file *file, skiff_romm_format format) {
    switch (skiff_install_check(installer, rom, file)) {
    case SKIFF_INSTALL_SUPPORTED:
    case SKIFF_INSTALL_NEEDS_UNPACKING:
        return format == SKIFF_ROMM_FORMAT_STORED;
    case SKIFF_INSTALL_NEEDS_CONVERSION:
        return converts_to(installer, format);
    default:
        return 0;
    }
}

skiff_err skiff_install_plan_download(const skiff_installer *installer,
                                      const skiff_romm_rom_summary *rom,
                                      const skiff_romm_file *file, skiff_romm_format format,
                                      const skiff_storage_roots *roots,
                                      const skiff_install_manifest *manifest,
                                      skiff_storage *storage, skiff_install_taken_fn taken,
                                      void *taken_ctx, skiff_install_plan *out) {
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    if (installer == NULL || rom == NULL || file == NULL || roots == NULL || manifest == NULL ||
        storage == NULL || out == NULL || !format_fits(installer, rom, file, format)) {
        return SKIFF_ERR_INVALID_ARG;
    }
    if (rom->id > SKIFF_INSTALL_ROM_ID_MAX) {
        return SKIFF_ERR_INVALID_ARG;
    }
    char converted[SKIFF_ROMM_FILE_NAME_MAX];
    const char *name = file->file_name;
    if (installer->folder_file_name != NULL) {
        if (!folder_name(file->file_name, converted, sizeof converted)) {
            return SKIFF_ERR_INVALID_ARG;
        }
        name = converted;
    } else if (format != SKIFF_ROMM_FORMAT_STORED) {
        if (!converted_name(file->file_name, format, converted, sizeof converted)) {
            return SKIFF_ERR_BUFFER_TOO_SMALL;
        }
        name = converted;
    } else if (skiff_install_unpacks(installer, file->file_name)) {
        if (!unpacked_name(installer, file->file_name, converted, sizeof converted)) {
            return SKIFF_ERR_BUFFER_TOO_SMALL;
        }
        name = converted;
    }
    const planner p = {installer, rom, file, name, roots, manifest, storage, taken, taken_ctx};
    skiff_err err = plan(installer, &p, out);
    /* A download the manifest cannot record would leave a file Skiff no longer knows it owns. */
    if (err == SKIFF_OK && manifest->count == SKIFF_INSTALL_RECORDS_MAX &&
        skiff_install_manifest_find(manifest, rom->id, file->file_name) == NULL &&
        skiff_install_manifest_find_path(manifest, out->logical_path) == NULL) {
        err = SKIFF_ERR_BUFFER_TOO_SMALL;
    }
    if (err != SKIFF_OK) {
        memset(out, 0, sizeof *out);
    }
    return err;
}
