/* SPDX-License-Identifier: LGPL-2.1-or-later */

#if 0
#pragma makedep unix
#endif

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "archive_private.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

enum read_action { match_stored, copy_entry, copy_stored_entry };

static NTSTATUS archive_result(struct archive *reader)
{
    return archive_errno(reader) == ENOMEM ? STATUS_NO_MEMORY : STATUS_FILE_CORRUPT_ERROR;
}

static NTSTATUS read_blocks(struct archive *reader, const BYTE *stored, BYTE *output, UINT64 size)
{
    const void *block;
    UINT64 position = 0;
    size_t count;
    la_int64_t offset;
    int result;

    while ((result = archive_read_data_block(reader, &block, &count, &offset)) == ARCHIVE_OK)
    {
        if (offset < 0 || (UINT64)offset != position || count > size - position)
            return STATUS_FILE_CORRUPT_ERROR;
        if (!count)
        {
            if (position != size) return STATUS_FILE_CORRUPT_ERROR;
            result = archive_read_data_block(reader, &block, &count, &offset);
            break;
        }

        /* A stored block must be backed by this exact extent of the input.
         * Do not infer storage type merely from equal lengths or contents. */
        if (stored && block != stored + position) return STATUS_FILE_CORRUPT_ERROR;
        if (output) memcpy(output + position, block, count);
        position += count;
    }
    if (result != ARCHIVE_EOF || position != size) return archive_result(reader);
    return STATUS_SUCCESS;
}

static NTSTATUS find_entry(struct archive_request *args, enum read_action action)
{
    const BYTE *input = (const BYTE *)(ULONG_PTR)args->input;
    const char *name = (const char *)(ULONG_PTR)args->name;
    BYTE *output = (BYTE *)(ULONG_PTR)args->output;
    struct archive_entry *entry;
    struct archive *reader;
    unsigned int matches = 0;
    NTSTATUS status;
    UINT64 found_size = 0;
    int result;

    if (!input || !args->input_size || args->input_size > SIZE_MAX || !name || !*name)
        return STATUS_INVALID_PARAMETER;
    if (!(reader = archive_read_new())) return STATUS_NO_MEMORY;
    if (archive_read_support_format_zip_seekable(reader) != ARCHIVE_OK ||
        archive_read_set_format_option(reader, "zip", "mac-ext", NULL) != ARCHIVE_OK ||
        archive_read_open_memory(reader, input, args->input_size) != ARCHIVE_OK)
    {
        status = archive_result(reader);
        goto done;
    }

    status = STATUS_OBJECT_NAME_NOT_FOUND;
    while ((result = archive_read_next_header(reader, &entry)) == ARCHIVE_OK)
    {
        const char *entry_name = archive_entry_pathname_utf8(entry);
        const BYTE *stored = NULL;
        la_int64_t length, position;

        if (!entry_name)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto done;
        }
        if (strcmp(entry_name, name)) continue;
        length = archive_entry_size(entry);
        if (++matches != 1 || archive_entry_filetype(entry) != AE_IFREG ||
            archive_entry_is_encrypted(entry) || !archive_entry_size_is_set(entry) ||
            length <= 0 || (UINT64)length > SIZE_MAX)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto done;
        }
        found_size = length;

        if (action != copy_entry)
        {
            /* The pinned seekable ZIP reader has consumed the local header
             * here. The block pointer check below confirms the extent. */
            position = archive_filter_bytes(reader, 0);
            if (position < 0 || (UINT64)position > args->input_size || found_size > args->input_size - position ||
                (action == match_stored && ((UINT64)position != args->offset || found_size != args->size)))
            {
                status = STATUS_FILE_CORRUPT_ERROR;
                goto done;
            }
            stored = input + position;
        }
        if (action != match_stored && (!output || args->capacity < found_size))
        {
            status = STATUS_BUFFER_TOO_SMALL;
            continue;
        }
        if ((status = read_blocks(reader, stored, output, found_size))) goto done;
    }
    if (result != ARCHIVE_EOF) status = archive_result(reader);
    if (action != match_stored && (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL))
        args->size = found_size;

done:
    if (archive_read_free(reader) != ARCHIVE_OK && !status) status = STATUS_FILE_CORRUPT_ERROR;
    return status;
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

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    match_stored_entry,
    read_archive_entry,
    read_stored_archive_entry,
};
C_ASSERT(ARRAY_SIZE(__wine_unix_call_funcs) == archive_unix_count);
C_ASSERT(sizeof(struct archive_request) == 7 * sizeof(UINT64));

#ifdef _WIN64
const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    match_stored_entry,
    read_archive_entry,
    read_stored_archive_entry,
};
C_ASSERT(ARRAY_SIZE(__wine_unix_call_wow64_funcs) == archive_unix_count);
#endif
