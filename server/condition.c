/*
 * Conditional ACE evaluation
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "condition.h"

/* [MS-DTYP] 2.4.4.17: the expression is a postfix byte stream. Keep a
 * missing value distinct from an invalid expression: the former participates
 * in three-valued logic; the latter invalidates the entire expression. */
enum opcode
{
    OP_INT8 = 0x01, OP_INT16, OP_INT32, OP_INT64,
    OP_STRING = 0x10, OP_OCTETS = 0x18, OP_COMPOSITE = 0x50, OP_SID,
    OP_EQUAL = 0x80, OP_NOT_EQUAL, OP_LESS, OP_LESS_EQUAL, OP_GREATER, OP_GREATER_EQUAL,
    OP_CONTAINS, OP_EXISTS, OP_ANY, OP_MEMBER, OP_DEVICE_MEMBER, OP_MEMBER_ANY,
    OP_DEVICE_MEMBER_ANY, OP_NOT_EXISTS, OP_NOT_CONTAINS, OP_NOT_ANY,
    OP_NOT_MEMBER, OP_NOT_DEVICE_MEMBER, OP_NOT_MEMBER_ANY, OP_NOT_DEVICE_MEMBER_ANY,
    OP_AND = 0xa0, OP_OR, OP_NOT
};

enum operand_source { SOURCE_LITERAL, SOURCE_RESULT };

struct operand
{
    unsigned int source;
    int present;
    struct condition_attribute attribute;
    struct condition_value scalar;
    enum condition_result result;
};

struct reader
{
    const unsigned char *ptr, *end;
    WCHAR *strings;
    size_t strings_left;
    struct condition_value *values;
    size_t values_left;
    enum condition_status error;
};

static unsigned int read_uint32( const unsigned char *data )
{
    return data[0] | (unsigned int)data[1] << 8 | (unsigned int)data[2] << 16 |
           (unsigned int)data[3] << 24;
}

static int read_blob( struct reader *reader, const unsigned char **data, size_t *size )
{
    if (reader->end - reader->ptr < 4) return 0;
    *size = read_uint32( reader->ptr );
    reader->ptr += 4;
    if (*size > reader->end - reader->ptr) return 0;
    *data = reader->ptr;
    reader->ptr += *size;
    return 1;
}

static int read_string( struct reader *reader, const WCHAR **str, size_t *size )
{
    const unsigned char *data;
    size_t i;

    if (!read_blob( reader, &data, size ) || *size % sizeof(WCHAR) ||
        *size > reader->strings_left) return 0;
    *str = reader->strings;
    for (i = 0; i < *size / sizeof(WCHAR); i++)
        reader->strings[i] = data[2 * i] | (unsigned int)data[2 * i + 1] << 8;
    reader->strings += *size / sizeof(WCHAR);
    reader->strings_left -= *size;
    return 1;
}

static int valid_sid( const unsigned char *data, size_t size )
{
    return size >= 8 && data[0] == 1 && data[1] <= 15 && size == 8 + 4 * data[1];
}

static int read_scalar( struct reader *reader, unsigned int code, struct condition_value *value )
{
    const unsigned char *data;
    const WCHAR *str;
    ULONGLONG bits;
    size_t size;
    unsigned int sign, base;

    switch (code)
    {
    case OP_INT8: case OP_INT16: case OP_INT32: case OP_INT64:
        if (reader->end - reader->ptr < 10) return 0;
        bits = read_uint32( reader->ptr ) | (ULONGLONG)read_uint32( reader->ptr + 4 ) << 32;
        sign = reader->ptr[8];
        base = reader->ptr[9];
        reader->ptr += 10;
        if (sign < 1 || sign > 3 || base < 1 || base > 3) return 0;
        value->type = CONDITION_INTEGER;
        value->u.integer.negative = sign == 2 && bits != 0;
        value->u.integer.magnitude = value->u.integer.negative && (bits >> 63) ? -bits : bits;
        if (code != OP_INT64)
        {
            unsigned int width = 1u << (code + 2);
            ULONGLONG limit = (ULONGLONG)1 << (width - 1);
            if (value->u.integer.magnitude > limit - !value->u.integer.negative) return 0;
        }
        return 1;
    case OP_STRING:
        if (!read_string( reader, &str, &size )) return 0;
        value->type = CONDITION_STRING;
        value->u.bytes.data = str;
        value->u.bytes.size = size;
        return 1;
    case OP_OCTETS: case OP_SID:
        if (!read_blob( reader, &data, &size )) return 0;
        if (code == OP_SID && !valid_sid( data, size )) return 0;
        value->type = code == OP_SID ? CONDITION_SID : CONDITION_OCTETS;
        value->u.bytes.data = data;
        value->u.bytes.size = size;
        return 1;
    default:
        return 0;
    }
}

static int read_operand( struct reader *reader, unsigned int code,
                         const struct condition_context *context, struct operand *operand )
{
    const unsigned char *data, *end;
    const WCHAR *name;
    size_t size;
    int present;

    memset( operand, 0, sizeof(*operand) );
    if (code >= CONDITION_LOCAL && code <= CONDITION_DEVICE)
    {
        if (!read_string( reader, &name, &size ) || !size) return 0;
        operand->source = code;
        present = context->lookup ? context->lookup( context->data, code, name,
                                                     size / sizeof(WCHAR), &operand->attribute ) : 0;
        if (present == -2)
        {
            reader->error = CONDITION_UNSUPPORTED;
            return 0;
        }
        if (present < 0 || (operand->attribute.count && !operand->attribute.values)) return 0;
        operand->present = !!present;
        return 1;
    }
    operand->source = SOURCE_LITERAL;
    operand->present = 1;
    if (code != OP_COMPOSITE)
    {
        if (!read_scalar( reader, code, &operand->scalar )) return 0;
        operand->attribute.values = &operand->scalar;
        operand->attribute.count = 1;
        return 1;
    }
    if (!read_blob( reader, &data, &size ) || !size) return 0;
    end = reader->end;
    reader->ptr = data;
    reader->end = data + size;
    operand->attribute.values = reader->values;
    /* A composite contains literal values, not operators or nested expressions. */
    while (reader->ptr < reader->end)
    {
        code = *reader->ptr++;
        if (!reader->values_left || !read_scalar( reader, code, reader->values )) return 0;
        reader->values++;
        reader->values_left--;
        operand->attribute.count++;
    }
    reader->end = end;
    return 1;
}

static int logical_value( const struct operand *operand, enum condition_result *result )
{
    const struct condition_value *value;

    if (operand->source == SOURCE_RESULT)
    {
        *result = operand->result;
        return 1;
    }
    if (operand->source == SOURCE_LITERAL) return 0;
    *result = CONDITION_UNKNOWN;
    if (!operand->present) return 1;
    if (operand->attribute.count != 1) return 0;
    value = operand->attribute.values;
    switch (value->type)
    {
    case CONDITION_INTEGER: case CONDITION_BOOLEAN:
        *result = !!value->u.integer.magnitude;
        return 1;
    case CONDITION_STRING:
        *result = !!value->u.bytes.size;
        return 1;
    default:
        return 0;
    }
}

static enum condition_result invert_result( enum condition_result result )
{
    return result == CONDITION_UNKNOWN ? result : !result;
}

static int compare_values( const struct condition_context *context,
                           const struct condition_value *left, const struct condition_value *right,
                           unsigned int code, unsigned int right_source, int case_sensitive, int *result )
{
    size_t size, i;
    const WCHAR *a, *b;
    int compare;

    if (left->type == CONDITION_INTEGER || left->type == CONDITION_BOOLEAN)
    {
        if (right->type != CONDITION_INTEGER && right->type != CONDITION_BOOLEAN) return 0;
        /* The LHS is an attribute. The cross-type Boolean exception applies
         * only to integer literals, never to integer attributes. */
        if (left->type != right->type &&
            (left->type != CONDITION_BOOLEAN || right_source != SOURCE_LITERAL)) return 0;
        if (left->type == CONDITION_BOOLEAN || right->type == CONDITION_BOOLEAN)
        {
            if (code != OP_EQUAL && code != OP_NOT_EQUAL) return 0;
            if (left->u.integer.negative || right->u.integer.negative ||
                left->u.integer.magnitude > 1 || right->u.integer.magnitude > 1) return 0;
        }
        if (left->u.integer.negative != right->u.integer.negative)
            *result = left->u.integer.negative ? -1 : 1;
        else
        {
            *result = (left->u.integer.magnitude > right->u.integer.magnitude) -
                      (left->u.integer.magnitude < right->u.integer.magnitude);
            if (left->u.integer.negative) *result = -*result;
        }
        return 1;
    }
    if (left->type != right->type) return 0;
    size = min( left->u.bytes.size, right->u.bytes.size );
    if (left->type == CONDITION_STRING)
    {
        if (left->u.bytes.size % sizeof(WCHAR) || right->u.bytes.size % sizeof(WCHAR)) return 0;
        a = left->u.bytes.data;
        b = right->u.bytes.data;
        compare = 0;
        if (!case_sensitive)
        {
            if (!context->compare) return 0;
            compare = context->compare( context->data, a, b, size / sizeof(WCHAR) );
        }
        else for (i = 0; i < size / sizeof(WCHAR); i++)
        {
            /* Strings are compared byte by byte in UTF-16LE order, regardless
             * of the host byte order used to store WCHARs. */
            if ((compare = (a[i] & 0xff) - (b[i] & 0xff))) break;
            if ((compare = (a[i] >> 8) - (b[i] >> 8))) break;
        }
    }
    else if (left->type == CONDITION_OCTETS || left->type == CONDITION_SID)
        compare = size ? memcmp( left->u.bytes.data, right->u.bytes.data, size ) : 0;
    else return 0;
    *result = compare ? compare : (left->u.bytes.size > right->u.bytes.size) -
                                 (left->u.bytes.size < right->u.bytes.size);
    return 1;
}

static int relational( const struct condition_context *context, unsigned int code,
                       const struct operand *left, const struct operand *right,
                       enum condition_result *result )
{
    size_t i, j;
    int compare, found, all = 1, any = 0, reverse_all = 1;
    int case_sensitive = left->attribute.case_sensitive || right->attribute.case_sensitive;

    if (!((code >= OP_EQUAL && code <= OP_CONTAINS) || code == OP_ANY ||
          code == OP_NOT_CONTAINS || code == OP_NOT_ANY)) return 0;
    if (left->source < CONDITION_LOCAL || right->source == SOURCE_RESULT ||
        right->source == CONDITION_LOCAL) return 0;
    *result = CONDITION_UNKNOWN;
    if (!left->present || !right->present) return 1;
    if (!left->attribute.count || !right->attribute.count) return 1;
    if (code != OP_EQUAL && code != OP_CONTAINS && code != OP_ANY &&
        (left->attribute.count != 1 || right->attribute.count != 1)) return 1;

    if (code >= OP_LESS && code <= OP_GREATER_EQUAL)
    {
        if (!compare_values( context, left->attribute.values, right->attribute.values,
                             code, right->source, case_sensitive, &compare )) return 0;
        switch (code)
        {
        case OP_LESS:          *result = compare < 0; break;
        case OP_LESS_EQUAL:    *result = compare <= 0; break;
        case OP_GREATER:       *result = compare > 0; break;
        case OP_GREATER_EQUAL: *result = compare >= 0; break;
        }
        return 1;
    }

    /* Validate every comparison even after finding a match: a type error must
     * not be hidden by a true subexpression or an earlier set member. */
    for (j = 0; j < right->attribute.count; j++)
    {
        found = 0;
        for (i = 0; i < left->attribute.count; i++)
        {
            if (!compare_values( context, left->attribute.values + i, right->attribute.values + j,
                                 code, right->source, case_sensitive, &compare )) return 0;
            if (!compare) found = 1;
        }
        all &= found;
        any |= found;
    }
    if (code == OP_EQUAL || code == OP_NOT_EQUAL)
    {
        for (i = 0; i < left->attribute.count; i++)
        {
            found = 0;
            for (j = 0; j < right->attribute.count; j++)
            {
                if (!compare_values( context, left->attribute.values + i, right->attribute.values + j,
                                     code, right->source, case_sensitive, &compare )) return 0;
                if (!compare) found = 1;
            }
            reverse_all &= found;
        }
        *result = all && reverse_all;
        if (code == OP_NOT_EQUAL) *result = invert_result( *result );
    }
    else if (code == OP_CONTAINS || code == OP_NOT_CONTAINS)
        *result = code == OP_CONTAINS ? all : !all;
    else if (code == OP_ANY || code == OP_NOT_ANY)
        *result = code == OP_ANY ? any : !any;
    else return 0;
    return 1;
}

static int membership( const struct condition_context *context, unsigned int code,
                       const struct operand *operand, enum condition_result *result )
{
    const struct condition_value *value;
    enum condition_result member;
    unsigned int operation = code >= OP_NOT_MEMBER ? code - OP_NOT_MEMBER : code - OP_MEMBER;
    size_t i;
    int any = operation >= 2, device = operation & 1, unknown = 0, matched = !any;

    if (operand->source != SOURCE_LITERAL || !operand->attribute.count) return 0;
    for (i = 0; i < operand->attribute.count; i++)
    {
        value = operand->attribute.values + i;
        if (value->type != CONDITION_SID) return 0;
        member = context->member ? context->member( context->data, device, value->u.bytes.data,
                                                    value->u.bytes.size ) : CONDITION_UNKNOWN;
        if (member < CONDITION_UNKNOWN || member > CONDITION_TRUE) return 0;
        if (member == CONDITION_UNKNOWN) unknown = 1;
        else if (any) matched |= member;
        else matched &= member;
    }
    *result = unknown && matched == !any ? CONDITION_UNKNOWN : matched;
    if (code >= OP_NOT_MEMBER) *result = invert_result( *result );
    return 1;
}

enum condition_status evaluate_condition( const void *data, size_t size,
                                          const struct condition_context *context,
                                          enum condition_result *result )
{
    struct operand *stack, *left, *right;
    struct reader reader;
    size_t capacity, depth = 0, remaining;
    unsigned int code;
    enum condition_result a, b, value;
    enum condition_status status = CONDITION_INVALID;

    if (!result) return CONDITION_INVALID;
    *result = CONDITION_UNKNOWN;
    /* An ACE has a 16-bit size. This also bounds scratch allocation and parsing. */
    if (!data || !context || size < 4 || size > 0xffff || memcmp( data, "artx", 4 ))
        return CONDITION_INVALID;
    capacity = size / 5 + 1;  /* the shortest operand has a byte code and DWORD length */
    if (!(stack = calloc( 1, capacity * (sizeof(*stack) + sizeof(*reader.values)) + size )))
        return CONDITION_NO_MEMORY;
    reader.values = (struct condition_value *)(stack + capacity);
    reader.values_left = capacity;
    reader.strings = (WCHAR *)(reader.values + capacity);
    reader.strings_left = size;
    reader.ptr = (const unsigned char *)data + 4;
    reader.end = (const unsigned char *)data + size;
    reader.error = CONDITION_INVALID;

    while (reader.ptr < reader.end)
    {
        code = *reader.ptr++;
        if (!code)
        {
            remaining = reader.end - reader.ptr;
            if (remaining > 2 || size % 4) goto done;
            while (reader.ptr < reader.end) if (*reader.ptr++) goto done;
            break;
        }
        if (code <= OP_INT64 || code == OP_STRING || code == OP_OCTETS || code == OP_COMPOSITE ||
            code == OP_SID || (code >= CONDITION_LOCAL && code <= CONDITION_DEVICE))
        {
            if (depth == capacity) goto done;
            if (!read_operand( &reader, code, context, stack + depth ))
            {
                status = reader.error;
                goto done;
            }
            depth++;
            continue;
        }
        if (!depth) goto done;
        right = stack + depth - 1;
        if (code == OP_NOT)
        {
            if (!logical_value( right, &value )) goto done;
            value = invert_result( value );
        }
        else if (code == OP_EXISTS || code == OP_NOT_EXISTS)
        {
            if (right->source != CONDITION_LOCAL && right->source != CONDITION_RESOURCE) goto done;
            value = right->present;
            if (code == OP_NOT_EXISTS) value = invert_result( value );
        }
        else if ((code >= OP_MEMBER && code <= OP_DEVICE_MEMBER_ANY) ||
                 (code >= OP_NOT_MEMBER && code <= OP_NOT_DEVICE_MEMBER_ANY))
        {
            if (!membership( context, code, right, &value )) goto done;
        }
        else
        {
            if (depth < 2) goto done;
            left = stack + depth - 2;
            if (code == OP_AND || code == OP_OR)
            {
                if (!logical_value( left, &a ) || !logical_value( right, &b )) goto done;
                if (code == OP_AND)
                    value = a == CONDITION_FALSE || b == CONDITION_FALSE ? CONDITION_FALSE :
                            a == CONDITION_UNKNOWN || b == CONDITION_UNKNOWN ? CONDITION_UNKNOWN : CONDITION_TRUE;
                else
                    value = a == CONDITION_TRUE || b == CONDITION_TRUE ? CONDITION_TRUE :
                            a == CONDITION_UNKNOWN || b == CONDITION_UNKNOWN ? CONDITION_UNKNOWN : CONDITION_FALSE;
            }
            else if (!relational( context, code, left, right, &value )) goto done;
            depth--;
            right = left;
        }
        right->source = SOURCE_RESULT;
        right->result = value;
    }
    if (depth != 1 || !logical_value( stack, &value )) goto done;
    *result = value;
    status = CONDITION_SUCCESS;
done:
    free( stack );
    return status;
}
