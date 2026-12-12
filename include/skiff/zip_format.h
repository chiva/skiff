#ifndef SKIFF_ZIP_FORMAT_H
#define SKIFF_ZIP_FORMAT_H

/*
 * The zip format (PKWARE's APPNOTE.TXT), as save sync writes and reads units (src/saves/) and the
 * download of a zipped cartridge unpacks one (skiff/unpack.h). Field offsets are from the start of
 * each record; every field is little-endian.
 */

#include <stdint.h>

#define SKIFF_ZIP_BITS_PER_BYTE 8

/* Records and their fixed parts (APPNOTE 4.3.7, 4.3.12, 4.3.16, 4.3.9). */
#define ZIP_LOCAL_SIGNATURE 0x04034b50U
#define ZIP_CENTRAL_SIGNATURE 0x02014b50U
#define ZIP_END_SIGNATURE 0x06054b50U
#define ZIP_DESCRIPTOR_SIGNATURE 0x08074b50U
#define ZIP_LOCAL_BYTES 30
#define ZIP_CENTRAL_BYTES 46
#define ZIP_END_BYTES 22
#define ZIP_SIGNATURE_BYTES 4
/* A data descriptor: CRC-32 and sizes, after an optional signature (APPNOTE 4.3.9). */
#define ZIP_DESCRIPTOR_BYTES 12
#define ZIP_DESCRIPTOR_SIGNED_BYTES (ZIP_SIGNATURE_BYTES + ZIP_DESCRIPTOR_BYTES)
#define ZIP_DESCRIPTOR_CRC 0
#define ZIP_DESCRIPTOR_COMPRESSED 4
#define ZIP_DESCRIPTOR_SIZE 8

/* Local file header fields. */
#define ZIP_LOCAL_VERSION 4
#define ZIP_LOCAL_FLAGS 6
#define ZIP_LOCAL_METHOD 8
#define ZIP_LOCAL_TIME 10
#define ZIP_LOCAL_DATE 12
#define ZIP_LOCAL_CRC 14
#define ZIP_LOCAL_COMPRESSED 18
#define ZIP_LOCAL_SIZE 22
#define ZIP_LOCAL_NAME_LENGTH 26
#define ZIP_LOCAL_EXTRA_LENGTH 28

/* Central directory header fields. */
#define ZIP_CENTRAL_MADE_BY 4
#define ZIP_CENTRAL_VERSION 6
#define ZIP_CENTRAL_FLAGS 8
#define ZIP_CENTRAL_METHOD 10
#define ZIP_CENTRAL_TIME 12
#define ZIP_CENTRAL_DATE 14
#define ZIP_CENTRAL_CRC 16
#define ZIP_CENTRAL_COMPRESSED 20
#define ZIP_CENTRAL_SIZE 24
#define ZIP_CENTRAL_NAME_LENGTH 28
#define ZIP_CENTRAL_EXTRA_LENGTH 30
#define ZIP_CENTRAL_COMMENT_LENGTH 32
#define ZIP_CENTRAL_DISK 34
#define ZIP_CENTRAL_INTERNAL 36
#define ZIP_CENTRAL_EXTERNAL 38
#define ZIP_CENTRAL_OFFSET 42

/* End of central directory fields. */
#define ZIP_END_DISK 4
#define ZIP_END_DIRECTORY_DISK 6
#define ZIP_END_DISK_ENTRIES 8
#define ZIP_END_ENTRIES 10
#define ZIP_END_DIRECTORY_SIZE 12
#define ZIP_END_DIRECTORY_OFFSET 16
#define ZIP_END_COMMENT_LENGTH 20

#define ZIP_METHOD_STORED 0
#define ZIP_METHOD_DEFLATE 8
/* "Version 2.0", the lowest that has folders and deflate; made by MS-DOS (high byte 0). */
#define ZIP_VERSION_20 20
/* MS-DOS date 1980-01-01 (day 1, month 1, year 0 from 1980) at time 00:00:00. */
#define ZIP_DOS_DATE_1980_01_01 0x0021U
#define ZIP_DOS_TIME_MIDNIGHT 0
#define ZIP_FLAG_ENCRYPTED 0x0001U
#define ZIP_FLAG_DESCRIPTOR 0x0008U
#define ZIP_FLAG_STRONG_ENCRYPTION 0x0040U
#define ZIP_FLAG_ENCRYPTED_DIRECTORY 0x2000U
/* What a field holds when the real value is in a ZIP64 record (APPNOTE 4.4.8). */
#define ZIP_ZIP64_U16 0xFFFFU
#define ZIP_ZIP64_U32 0xFFFFFFFFU
/* The extra field that carries ZIP64 sizes (APPNOTE 4.5.3), and every extra field's header. */
#define ZIP_EXTRA_ZIP64 0x0001U
#define ZIP_EXTRA_HEADER_BYTES 4
#define ZIP_EXTRA_ID 0
#define ZIP_EXTRA_LENGTH 2

static inline uint16_t skiff_zip_le16(const unsigned char *bytes) {
    return (uint16_t)(bytes[0] | bytes[1] << SKIFF_ZIP_BITS_PER_BYTE);
}

static inline uint32_t skiff_zip_le32(const unsigned char *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << SKIFF_ZIP_BITS_PER_BYTE |
           (uint32_t)bytes[2] << (2 * SKIFF_ZIP_BITS_PER_BYTE) |
           (uint32_t)bytes[3] << (3 * SKIFF_ZIP_BITS_PER_BYTE);
}

#endif
