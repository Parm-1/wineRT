/* SPDX-License-Identifier: LGPL-2.1-or-later */

#if 0
#pragma makedep unix
#endif

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "archive_private.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <mz.h>
#include <mz_crypt.h>
#include <mz_strm.h>
#include <mz_strm_mem.h>
#include <mz_zip.h>

#define LOCAL_HEADER_SIZE 30
#define CENTRAL_HEADER_SIZE 46
#define CENTRAL_HEADER_SIGNATURE 0x02014b50
#define DESCRIPTOR_SIGNATURE 0x08074b50
#define END_RECORD_SIZE 22
#define END_RECORD_SIGNATURE 0x06054b50
#define ZIP64_END_RECORD_SIZE 56
#define ZIP64_END_RECORD_SIGNATURE 0x06064b50
#define ZIP64_LOCATOR_SIZE 20
#define ZIP64_LOCATOR_SIGNATURE 0x07064b50
#define ZIP64_VERSION 45

struct zip_envelope
{
    UINT64 directory, directory_end, count;
    UINT64 zip64_end, legacy_end;
};

struct zip_member
{
    const char *name;
    UINT32 name_size, crc, method, flags;
    UINT64 header, payload, compressed, size, central;
};

struct zip_catalogue
{
    void *stream, *zip;
    size_t count;
    BOOL has_comment;
    struct zip_envelope envelope;
    pthread_mutex_t mutex;
    struct zip_member members[];
};

static UINT16 read_u16(const BYTE *data)
{
    return data[0] | (UINT16)data[1] << 8;
}

static UINT32 read_u32(const BYTE *data)
{
    return (UINT32)data[0] | (UINT32)data[1] << 8 | (UINT32)data[2] << 16 | (UINT32)data[3] << 24;
}

static UINT64 read_u64(const BYTE *data)
{
    return read_u32(data) | (UINT64)read_u32(data + 4) << 32;
}

static BOOL matches_legacy(UINT32 field, UINT32 sentinel, UINT64 actual)
{
    return field == sentinel || field == actual;
}

/* The two-byte comment length bounds the search for a terminal ZIP end
 * record. A present but incomplete or inconsistent record is corrupt. */
static NTSTATUS find_package_end_record(const BYTE *data, UINT64 size, UINT64 *trailer)
{
    UINT64 offset, start = size - min(size, END_RECORD_SIZE + UINT16_MAX);
    BOOL found_signature = FALSE;

    if (size < sizeof(UINT32)) return STATUS_NOT_FOUND;
    for (offset = size - sizeof(UINT32);; --offset)
    {
        if (read_u32(data + offset) == END_RECORD_SIGNATURE)
        {
            found_signature = TRUE;
            if (size - offset >= END_RECORD_SIZE && read_u16(data + offset + 20) == size - offset - END_RECORD_SIZE)
            {
                *trailer = offset;
                return STATUS_SUCCESS;
            }
        }
        if (offset == start) break;
    }
    return found_signature ? STATUS_FILE_CORRUPT_ERROR : STATUS_NOT_FOUND;
}

/* APPNOTE 4.3.14-16. The confirmed end record starts at trailer. Read its
 * immediately preceding fixed ZIP64 records when applicable. */
static BOOL read_envelope(const BYTE *data, UINT64 trailer, struct zip_envelope *envelope)
{
    const BYTE *end = data + trailer, *locator, *end64;
    UINT64 legacy_offset, legacy_size, directory_size;
    UINT16 disk, directory_disk, disk_count, count;

    envelope->legacy_end = trailer;
    envelope->zip64_end = 0;
    disk = read_u16(end + 4);
    directory_disk = read_u16(end + 6);
    disk_count = read_u16(end + 8);
    count = read_u16(end + 10);
    legacy_size = read_u32(end + 12);
    legacy_offset = read_u32(end + 16);

    if (!disk && !directory_disk && disk_count == count && count != UINT16_MAX &&
        legacy_size != UINT32_MAX && legacy_offset != UINT32_MAX &&
        legacy_offset + legacy_size == trailer)
    {
        envelope->directory = legacy_offset;
        envelope->count = count;
        directory_size = legacy_size;
    }
    else
    {
        if (trailer < ZIP64_LOCATOR_SIZE + ZIP64_END_RECORD_SIZE) return FALSE;
        locator = end - ZIP64_LOCATOR_SIZE;
        trailer -= ZIP64_LOCATOR_SIZE + ZIP64_END_RECORD_SIZE;
        envelope->zip64_end = trailer;
        end64 = data + trailer;
        if (read_u32(locator) != ZIP64_LOCATOR_SIGNATURE || read_u32(locator + 4) ||
            read_u64(locator + 8) != trailer || read_u32(locator + 16) != 1 ||
            read_u32(end64) != ZIP64_END_RECORD_SIGNATURE ||
            read_u64(end64 + 4) != ZIP64_END_RECORD_SIZE - 12 ||
            read_u16(end64 + 14) != ZIP64_VERSION || read_u32(end64 + 16) || read_u32(end64 + 20) ||
            !matches_legacy(disk, UINT16_MAX, 0) || !matches_legacy(directory_disk, UINT16_MAX, 0))
            return FALSE;

        envelope->count = read_u64(end64 + 32);
        directory_size = read_u64(end64 + 40);
        envelope->directory = read_u64(end64 + 48);
        if (read_u64(end64 + 24) != envelope->count ||
            !matches_legacy(disk_count, UINT16_MAX, envelope->count) ||
            !matches_legacy(count, UINT16_MAX, envelope->count) ||
            !matches_legacy(legacy_size, UINT32_MAX, directory_size) ||
            !matches_legacy(legacy_offset, UINT32_MAX, envelope->directory))
            return FALSE;
    }

    if (envelope->directory < LOCAL_HEADER_SIZE || envelope->directory >= trailer ||
        directory_size != trailer - envelope->directory || !envelope->count ||
        envelope->count > directory_size / CENTRAL_HEADER_SIZE)
        return FALSE;
    envelope->directory_end = trailer;
    return TRUE;
}

static BOOL descriptor_matches(const BYTE *data, UINT64 length, const struct zip_member *member)
{
    if (!(member->flags & MZ_ZIP_FLAG_DATA_DESCRIPTOR)) return !length;

    /* Derive width from the next verified record, never by scanning for a
     * signature or assuming that local extra fields signal ZIP64. */
    if (length == 16 || length == 24)
    {
        if (read_u32(data) != DESCRIPTOR_SIGNATURE) return FALSE;
        data += 4;
        length -= 4;
    }
    if (length == 12)
        return read_u32(data) == member->crc && read_u32(data + 4) == member->compressed &&
               read_u32(data + 8) == member->size;
    if (length == 20)
        return read_u32(data) == member->crc && read_u64(data + 4) == member->compressed &&
               read_u64(data + 12) == member->size;
    return FALSE;
}

static int compare_offset(const void *left, const void *right)
{
    const struct zip_member *a = left, *b = right;
    return (a->header > b->header) - (a->header < b->header);
}

static int compare_name(const void *left, const void *right)
{
    const struct zip_member *a = left, *b = right;
    unsigned int i, size = min(a->name_size, b->name_size);

    for (i = 0; i < size; ++i)
    {
        int order = archive_ascii_lower((BYTE)a->name[i]) - archive_ascii_lower((BYTE)b->name[i]);
        if (order) return order;
    }
    return (a->name_size > b->name_size) - (a->name_size < b->name_size);
}

static NTSTATUS zip_error(int result)
{
    return result == MZ_MEM_ERROR ? STATUS_NO_MEMORY : STATUS_FILE_CORRUPT_ERROR;
}

static NTSTATUS member_metadata(struct zip_catalogue *catalogue, const BYTE *data, const struct zip_envelope *envelope,
                                UINT64 *central_pos, BOOL first, struct zip_member *member)
{
    const unsigned int extra_flags = MZ_ZIP_FLAG_UTF8 | MZ_ZIP_FLAG_DATA_DESCRIPTOR;
    const BYTE *record = data + *central_pos;
    UINT64 remaining = envelope->directory_end - *central_pos;
    UINT64 directory = envelope->directory, central_size, header_size;
    UINT16 name_size, extra_size, comment_size;
    mz_zip_file *central, *local;
    NTSTATUS status = STATUS_FILE_CORRUPT_ERROR;
    int result;

    /* Bound each raw central header before asking the library to read it.
     * Independently account for every optional field within the directory. */
    if (remaining < CENTRAL_HEADER_SIZE || read_u32(record) != CENTRAL_HEADER_SIGNATURE) return status;
    name_size = read_u16(record + 28);
    extra_size = read_u16(record + 30);
    comment_size = read_u16(record + 32);
    central_size = CENTRAL_HEADER_SIZE + name_size + extra_size + comment_size;
    if (central_size > remaining) return status;

    result = first ? mz_zip_goto_first_entry(catalogue->zip) : mz_zip_goto_next_entry(catalogue->zip);
    if (result != MZ_OK) return zip_error(result);
    if (mz_zip_get_entry(catalogue->zip) != *central_pos ||
        mz_zip_entry_get_info(catalogue->zip, &central) != MZ_OK ||
        mz_zip_entry_is_dir(catalogue->zip) != MZ_EXIST_ERROR ||
        mz_zip_entry_is_symlink(catalogue->zip) != MZ_EXIST_ERROR ||
        central->disk_number || central->disk_offset < 0 ||
        !name_size || central->filename_size != name_size || central->extrafield_size != extra_size ||
        central->comment_size != comment_size || strlen(central->filename) != name_size ||
        memcmp(record + CENTRAL_HEADER_SIZE, central->filename, name_size) ||
        central->compressed_size < 0 || central->uncompressed_size < 0)
        return status;

    if (central->compression_method == MZ_COMPRESS_METHOD_STORE)
    {
        if (central->compressed_size != central->uncompressed_size || (central->flag & ~extra_flags)) return status;
    }
    else if (central->compression_method != MZ_COMPRESS_METHOD_DEFLATE ||
             (central->flag & ~(extra_flags | MZ_ZIP_FLAG_DEFLATE_MAX | MZ_ZIP_FLAG_DEFLATE_FAST)))
        return status;

    member->header = central->disk_offset;
    if (member->header > directory || LOCAL_HEADER_SIZE > directory - member->header ||
        mz_zip_entry_seek_local_header(catalogue->zip) != MZ_OK ||
        mz_stream_tell(catalogue->stream) != central->disk_offset)
        return status;

    if ((result = mz_zip_entry_read_open(catalogue->zip, 0, NULL)) != MZ_OK) return zip_error(result);
    if (mz_zip_entry_get_local_info(catalogue->zip, &local) != MZ_OK ||
        central->filename_size != local->filename_size ||
        memcmp(central->filename, local->filename, local->filename_size) ||
        central->compression_method != local->compression_method || central->flag != local->flag)
        goto done;

    if (central->flag & MZ_ZIP_FLAG_DATA_DESCRIPTOR)
    {
        if ((local->crc && local->crc != central->crc) ||
            (local->compressed_size && local->compressed_size != central->compressed_size) ||
            (local->uncompressed_size && local->uncompressed_size != central->uncompressed_size))
            goto done;
    }
    else if (local->crc != central->crc || local->compressed_size != central->compressed_size ||
             local->uncompressed_size != central->uncompressed_size)
        goto done;

    header_size = LOCAL_HEADER_SIZE + local->filename_size + local->extrafield_size;
    if (header_size > directory - member->header) goto done;
    member->payload = member->header + header_size;
    if (central->compressed_size > directory - member->payload ||
        mz_stream_tell(catalogue->stream) != member->payload ||
        memcmp(data + member->header + LOCAL_HEADER_SIZE, local->filename, local->filename_size))
        goto done;

    member->name = (const char *)data + member->header + LOCAL_HEADER_SIZE;
    member->name_size = local->filename_size;
    member->crc = central->crc;
    member->flags = central->flag;
    member->method = central->compression_method;
    member->compressed = central->compressed_size;
    member->size = central->uncompressed_size;
    member->central = *central_pos;
    *central_pos += central_size;
    status = STATUS_SUCCESS;

done:
    /* This closes a header-only read. Payload verification is separate. */
    result = mz_zip_entry_read_close(catalogue->zip, NULL, NULL, NULL);
    return !status && result != MZ_OK ? zip_error(result) : status;
}

static void close_zip(void *zip, void *stream)
{
    if (zip)
    {
        mz_zip_close(zip);
        mz_zip_delete(&zip);
    }
    if (!stream) return;
    if (mz_stream_is_open(stream) == MZ_OK) mz_stream_close(stream);
    mz_stream_mem_delete(&stream);
}

static NTSTATUS create_catalogue(const BYTE *data, UINT64 size, BOOL package, struct zip_catalogue **out)
{
    struct zip_catalogue *catalogue = NULL;
    struct zip_envelope envelope;
    UINT64 entries, position, trailer;
    UINT32 disk;
    size_t i;
    int result;
    NTSTATUS status = STATUS_NO_MEMORY;
    void *stream = NULL, *zip = NULL;

    *out = NULL;
    if (!data || !size || size > INT32_MAX) return STATUS_INVALID_PARAMETER;
    if (package)
    {
        if ((status = find_package_end_record(data, size, &trailer))) return status;
    }
    else
    {
        if (size < END_RECORD_SIZE) return STATUS_FILE_CORRUPT_ERROR;
        trailer = size - END_RECORD_SIZE;
        if (read_u32(data + trailer) != END_RECORD_SIGNATURE || read_u16(data + trailer + 20))
            return STATUS_FILE_CORRUPT_ERROR;
    }
    if (!read_envelope(data, trailer, &envelope)) return STATUS_FILE_CORRUPT_ERROR;
    status = STATUS_NO_MEMORY;
    if (!(stream = mz_stream_mem_create()) || !(zip = mz_zip_create())) goto failed;
    mz_stream_mem_set_buffer(stream, (void *)data, size);
    if ((result = mz_stream_open(stream, NULL, MZ_OPEN_MODE_READ)) != MZ_OK ||
        (result = mz_zip_set_recover(zip, 0)) != MZ_OK ||
        (result = mz_zip_open(zip, stream, MZ_OPEN_MODE_READ)) != MZ_OK)
    {
        status = zip_error(result);
        goto failed;
    }
    status = STATUS_FILE_CORRUPT_ERROR;
    if (mz_zip_get_disk_number_with_cd(zip, &disk) != MZ_OK || disk ||
        mz_zip_get_number_entry(zip, &entries) != MZ_OK || entries != envelope.count ||
        entries > size / (LOCAL_HEADER_SIZE + CENTRAL_HEADER_SIZE) ||
        entries > (SIZE_MAX - sizeof(*catalogue)) / sizeof(*catalogue->members))
        goto failed;

    status = STATUS_NO_MEMORY;
    catalogue = malloc(sizeof(*catalogue) + entries * sizeof(*catalogue->members));
    if (!catalogue) goto failed;
    catalogue->zip = zip;
    catalogue->stream = stream;
    catalogue->count = entries;
    catalogue->has_comment = trailer != size - END_RECORD_SIZE;
    catalogue->envelope = envelope;
    position = envelope.directory;
    for (i = 0; i < catalogue->count; ++i)
    {
        if ((status = member_metadata(catalogue, data, &envelope, &position, !i, catalogue->members + i))) goto failed;
    }
    /* The raw cursor must reach the first terminal record exactly. The
     * library must also report that there is no further central member. */
    status = STATUS_FILE_CORRUPT_ERROR;
    if (position != envelope.directory_end) goto failed;
    if ((result = mz_zip_goto_next_entry(zip)) != MZ_END_OF_LIST)
    {
        status = zip_error(result);
        goto failed;
    }

    qsort(catalogue->members, catalogue->count, sizeof(*catalogue->members), compare_offset);
    if (catalogue->members[0].header) goto failed;
    for (i = 0; i < catalogue->count; ++i)
    {
        const struct zip_member *member = catalogue->members + i;
        UINT64 next = i + 1 < catalogue->count ? member[1].header : envelope.directory;
        UINT64 end = member->payload + member->compressed;
        if (next < end || !descriptor_matches(data + end, next - end, member)) goto failed;
    }

    qsort(catalogue->members, catalogue->count, sizeof(*catalogue->members), compare_name);
    for (i = 1; i < catalogue->count; ++i)
        if (!compare_name(catalogue->members + i - 1, catalogue->members + i)) goto failed;

    status = STATUS_NO_MEMORY;
    if (pthread_mutex_init(&catalogue->mutex, NULL)) goto failed;
    *out = catalogue;
    return STATUS_SUCCESS;

failed:
    free(catalogue);
    close_zip(zip, stream);
    return status;
}

static NTSTATUS decode_member(struct zip_catalogue *catalogue, const struct zip_member *member, BYTE *output)
{
    UINT64 position = 0;
    UINT32 crc = 0;
    void *codec;
    BYTE buffer[16384];
    int64_t consumed;
    int result;
    NTSTATUS status = STATUS_FILE_CORRUPT_ERROR;

    pthread_mutex_lock(&catalogue->mutex);
    if ((result = mz_zip_goto_entry(catalogue->zip, member->central)) != MZ_OK ||
        (result = mz_zip_entry_read_open(catalogue->zip, 0, NULL)) != MZ_OK)
    {
        status = zip_error(result);
        goto done;
    }

    /* Read through EOF even after filling the stated output. */
    while ((result = mz_zip_entry_read(catalogue->zip, buffer, sizeof(buffer))) > 0)
    {
        if (result > member->size - position) break;
        if (output) memcpy(output + position, buffer, result);
        crc = mz_crypt_crc32_update(crc, buffer, result);
        position += result;
    }
    if (result < 0) status = zip_error(result);
    else if (result == 0 && position == member->size && crc == member->crc &&
        mz_zip_entry_get_compress_stream(catalogue->zip, &codec) == MZ_OK &&
        mz_stream_get_prop_int64(codec, MZ_STREAM_PROP_TOTAL_IN, &consumed) == MZ_OK &&
        consumed == member->compressed && mz_stream_error(catalogue->stream) == MZ_OK)
        status = STATUS_SUCCESS;
    result = mz_zip_entry_read_close(catalogue->zip, NULL, NULL, NULL);
    if (!status && result != MZ_OK) status = zip_error(result);

done:
    pthread_mutex_unlock(&catalogue->mutex);
    return status;
}

static NTSTATUS open_catalogue(struct archive_request *args, BOOL package)
{
    struct zip_catalogue *catalogue;
    NTSTATUS status;

    status = create_catalogue((const BYTE *)(ULONG_PTR)args->input, args->input_size, package, &catalogue);
    args->catalogue = (ULONG_PTR)catalogue;
    args->size = catalogue ? catalogue->count : 0;
    return status;
}

static NTSTATUS open_archive(void *params)
{
    struct archive_request *args = params;

    if (!args->input && (args->input_size == APPX_ARCHIVE_UNIX_ABI ||
                        args->input_size == APPX_PACKAGE_ARCHIVE_UNIX_ABI ||
                        args->input_size == APPX_DEPLOYMENT_ARCHIVE_UNIX_ABI ||
                        args->input_size == APPX_AUTHENTICATION_ARCHIVE_UNIX_ABI)) return STATUS_SUCCESS;
    return open_catalogue(args, FALSE);
}

static NTSTATUS open_package_archive(void *params)
{
    return open_catalogue(params, TRUE);
}

static void destroy_catalogue(struct zip_catalogue *catalogue)
{
    close_zip(catalogue->zip, catalogue->stream);
    pthread_mutex_destroy(&catalogue->mutex);
    free(catalogue);
}

static NTSTATUS close_archive(void *params)
{
    struct archive_request *args = params;

    destroy_catalogue((struct zip_catalogue *)(ULONG_PTR)args->catalogue);
    return STATUS_SUCCESS;
}

static const struct zip_member *find_member(const struct zip_catalogue *catalogue, const char *name)
{
    struct zip_member key = {.name = name, .name_size = strlen(name)};

    return bsearch(&key, catalogue->members, catalogue->count, sizeof(catalogue->members[0]), compare_name);
}

static NTSTATUS open_deployment_archive(void *params)
{
    struct archive_deployment_request *args = params;
    struct archive_request *archive = &args->archive;
    struct zip_catalogue *catalogue;
    NTSTATUS status;

    if ((status = create_catalogue((const BYTE *)(ULONG_PTR)archive->input, archive->input_size,
                                   TRUE, &catalogue))) return status;
    if (find_member(catalogue, "AppxMetadata/AppxBundleManifest.xml"))
    {
        if (catalogue->has_comment || find_member(catalogue, "AppxManifest.xml"))
        {
            destroy_catalogue(catalogue);
            return STATUS_FILE_CORRUPT_ERROR;
        }
        args->kind = APPX_ARCHIVE_BUNDLE;
    }
    /* Use standalone validation for archives with neither manifest so it
     * can report the existing missing-footprint errors. */
    else args->kind = APPX_ARCHIVE_PACKAGE;
    archive->catalogue = (ULONG_PTR)catalogue;
    archive->size = catalogue->count;
    return STATUS_SUCCESS;
}

enum read_action { match_stored, copy_entry, copy_stored_entry };

static NTSTATUS find_entry(struct archive_request *args, enum read_action action)
{
    struct zip_catalogue *catalogue = (struct zip_catalogue *)(ULONG_PTR)args->catalogue;
    const char *name = (const char *)(ULONG_PTR)args->name;
    BYTE *output = (BYTE *)(ULONG_PTR)args->output;
    const struct zip_member *member;

    if (!name || !*name || !catalogue) return STATUS_INVALID_PARAMETER;
    member = find_member(catalogue, name);
    if (!member) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (action != copy_entry && member->method != MZ_COMPRESS_METHOD_STORE) return STATUS_FILE_CORRUPT_ERROR;
    if (action == match_stored)
    {
        if (args->offset != member->payload || args->size != member->size) return STATUS_FILE_CORRUPT_ERROR;
        return decode_member(catalogue, member, NULL);
    }
    args->size = member->size;
    args->header_size = member->payload - member->header;
    if (!output || args->capacity < member->size) return STATUS_BUFFER_TOO_SMALL;
    return decode_member(catalogue, member, output);
}

static NTSTATUS match_stored_entry(void *args)
{
    return find_entry(args, match_stored);
}

static NTSTATUS read_archive_entry(void *args)
{
    return find_entry(args, copy_entry);
}

static NTSTATUS read_stored_archive_entry(void *args)
{
    return find_entry(args, copy_stored_entry);
}

static NTSTATUS get_member_name(void *params)
{
    struct archive_request *args = params;
    const struct zip_catalogue *catalogue = (const struct zip_catalogue *)(ULONG_PTR)args->catalogue;
    WCHAR *output = (WCHAR *)(ULONG_PTR)args->output;
    const struct zip_member *member;
    unsigned int i;

    if (!catalogue || args->offset >= catalogue->count) return STATUS_INVALID_PARAMETER;
    member = catalogue->members + args->offset;
    args->size = member->name_size + 1;
    if (!output || args->capacity < args->size) return STATUS_BUFFER_TOO_SMALL;
    for (i = 0; i < member->name_size; ++i)
        if ((BYTE)member->name[i] > 0x7f) return STATUS_NOT_SUPPORTED;
    for (i = 0; i < member->name_size; ++i) output[i] = (BYTE)member->name[i];
    output[i] = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS get_member_span(void *params)
{
    struct archive_member_request *args = params;
    const struct zip_catalogue *catalogue = (const struct zip_catalogue *)(ULONG_PTR)args->catalogue;
    const struct zip_member *member;

    if (!catalogue || args->index >= catalogue->count) return STATUS_INVALID_PARAMETER;
    member = catalogue->members + args->index;
    switch (member->method)
    {
    case MZ_COMPRESS_METHOD_STORE: args->method = APPX_COMPRESSION_STORE; break;
    case MZ_COMPRESS_METHOD_DEFLATE: args->method = APPX_COMPRESSION_DEFLATE; break;
    default: return STATUS_NOT_SUPPORTED;
    }
    args->offset = member->payload;
    args->compressed = member->compressed;
    args->size = member->size;
    args->header_size = member->payload - member->header;
    args->crc = member->crc;
    return STATUS_SUCCESS;
}

static NTSTATUS get_signature_layout(void *params)
{
    struct archive_signature_request *args = params;
    const struct zip_catalogue *catalogue = (const struct zip_catalogue *)(ULONG_PTR)args->catalogue;
    const struct zip_member *member, *signature;
    size_t i;

    if (!catalogue || !(signature = find_member(catalogue, "AppxSignature.p7x")))
        return STATUS_OBJECT_NAME_NOT_FOUND;

    /* The signed digest format observed from the platform producer removes a
     * terminal signature local record and its terminal central record.  Do
     * not generalize a different ordering without an independently checked
     * producer contract. */
    for (i = 0; i < catalogue->count; ++i)
    {
        member = catalogue->members + i;
        if (member->header > signature->header || member->central > signature->central)
            return STATUS_NOT_SUPPORTED;
    }
    if (signature->header >= catalogue->envelope.directory ||
        signature->central >= catalogue->envelope.directory_end)
        return STATUS_FILE_CORRUPT_ERROR;

    args->signature_header = signature->header;
    args->signature_central = signature->central;
    args->directory = catalogue->envelope.directory;
    args->directory_end = catalogue->envelope.directory_end;
    args->zip64_end = catalogue->envelope.zip64_end;
    args->legacy_end = catalogue->envelope.legacy_end;
    args->count = catalogue->envelope.count;
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    open_archive,
    close_archive,
    match_stored_entry,
    read_archive_entry,
    read_stored_archive_entry,
    get_member_name,
    get_member_span,
    open_package_archive,
    open_deployment_archive,
    get_signature_layout,
};
C_ASSERT(ARRAY_SIZE(__wine_unix_call_funcs) == archive_unix_count);
C_ASSERT(sizeof(struct archive_request) == 9 * sizeof(UINT64));
C_ASSERT(sizeof(struct archive_member_request) == 8 * sizeof(UINT64));
C_ASSERT(sizeof(struct archive_deployment_request) == 10 * sizeof(UINT64));
C_ASSERT(sizeof(struct archive_signature_request) == 8 * sizeof(UINT64));

#ifdef _WIN64
const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    open_archive,
    close_archive,
    match_stored_entry,
    read_archive_entry,
    read_stored_archive_entry,
    get_member_name,
    get_member_span,
    open_package_archive,
    open_deployment_archive,
    get_signature_layout,
};
C_ASSERT(ARRAY_SIZE(__wine_unix_call_wow64_funcs) == archive_unix_count);
#endif
