/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#define WIN32_NO_STATUS
#include "private.h"
#undef WIN32_NO_STATUS
#include "ntstatus.h"
#include <stdint.h>
#include <string.h>
#include "bcrypt.h"
#include "wincrypt.h"
#include "wintrust.h"
#include "wine/debug.h"
#include "archive_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(appxpackaging);

#define APPX_DIGEST_SIZE 32
#define APPX_DIGEST_RECORD_SIZE (sizeof(UINT32) + APPX_DIGEST_SIZE)

#define APPX_DIGEST_HEAD 0x58505041 /* APPX */
#define APPX_DIGEST_AXPC 0x43505841
#define APPX_DIGEST_AXCD 0x44435841
#define APPX_DIGEST_AXCT 0x54435841
#define APPX_DIGEST_AXBM 0x4d425841
#define APPX_DIGEST_AXCI 0x49435841

#define ZIP64_END_RECORD_SIZE 56
#define ZIP64_LOCATOR_SIZE 20
#define END_RECORD_SIZE 22

static const BYTE package_sip[] = {0x4b,0xdf,0xc5,0x0a,0x07,0xce,0xe2,0x4d,0xb7,0x6e,0x23,0xc8,0x39,0xa0,0x9f,0xd1};
static const BYTE bundle_sip[] = {0xb3,0x58,0x5f,0x0f,0xde,0xaa,0x9a,0x4b,0xa4,0x34,0x95,0x74,0x2d,0x92,0xec,0xeb};

struct appx_digests
{
    BYTE file_records[APPX_DIGEST_SIZE], central_directory[APPX_DIGEST_SIZE];
    BYTE content_types[APPX_DIGEST_SIZE], block_map[APPX_DIGEST_SIZE], code_integrity[APPX_DIGEST_SIZE];
    UINT32 present;
    BOOL has_code_integrity;
};

#define APPX_DIGEST_PRESENT_AXPC 0x01
#define APPX_DIGEST_PRESENT_AXCD 0x02
#define APPX_DIGEST_PRESENT_AXCT 0x04
#define APPX_DIGEST_PRESENT_AXBM 0x08
#define APPX_DIGEST_PRESENT_AXCI 0x10
#define APPX_DIGEST_PRESENT_REQUIRED 0x0f

static UINT16 read_u16(const BYTE *data)
{
    return data[0] | (UINT16)data[1] << 8;
}

static UINT32 read_u32(const BYTE *data)
{
    return (UINT32)data[0] | (UINT32)data[1] << 8 | (UINT32)data[2] << 16 | (UINT32)data[3] << 24;
}

static void write_u16(BYTE *data, UINT16 value)
{
    data[0] = value;
    data[1] = value >> 8;
}

static void write_u32(BYTE *data, UINT32 value)
{
    unsigned int i;
    for (i = 0; i < 4; ++i) data[i] = value >> (8 * i);
}

static void write_u64(BYTE *data, UINT64 value)
{
    unsigned int i;
    for (i = 0; i < 8; ++i) data[i] = value >> (8 * i);
}

static HRESULT crypto_error(NTSTATUS status)
{
    return status == STATUS_NO_MEMORY ? E_OUTOFMEMORY : E_FAIL;
}

static HRESULT hash_data(BCRYPT_ALG_HANDLE alg, const BYTE *data, SIZE_T size, BYTE digest[APPX_DIGEST_SIZE])
{
    NTSTATUS status;

    if (size > ULONG_MAX) return APPX_E_INVALID_PACKAGING_LAYOUT;
    if ((status = BCryptHash(alg, NULL, 0, (BYTE *)data, size, digest, APPX_DIGEST_SIZE)))
        return crypto_error(status);
    return S_OK;
}

static HRESULT hash_pair(BCRYPT_ALG_HANDLE alg, const BYTE *first, SIZE_T first_size,
                         const BYTE *second, SIZE_T second_size, BYTE digest[APPX_DIGEST_SIZE])
{
    BCRYPT_HASH_HANDLE hash;
    NTSTATUS status;
    HRESULT hr = S_OK;

    if (first_size > ULONG_MAX || second_size > ULONG_MAX) return APPX_E_INVALID_PACKAGING_LAYOUT;
    if ((status = BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0))) return crypto_error(status);
    if ((status = BCryptHashData(hash, (BYTE *)first, first_size, 0)) ||
        (status = BCryptHashData(hash, (BYTE *)second, second_size, 0)) ||
        (status = BCryptFinishHash(hash, digest, APPX_DIGEST_SIZE, 0))) hr = crypto_error(status);
    BCryptDestroyHash(hash);
    return hr;
}

static HRESULT parse_digest_records(const CRYPT_HASH_BLOB *blob, struct appx_digests *digests)
{
    const BYTE *record;
    DWORD count, i;

    *digests = (struct appx_digests){0};
    if (blob->cbData < sizeof(UINT32) || read_u32(blob->pbData) != APPX_DIGEST_HEAD ||
        (blob->cbData - sizeof(UINT32)) % APPX_DIGEST_RECORD_SIZE)
        return TRUST_E_BAD_DIGEST;
    count = (blob->cbData - sizeof(UINT32)) / APPX_DIGEST_RECORD_SIZE;
    if (count != 4 && count != 5) return TRUST_E_BAD_DIGEST;
    for (i = 0, record = blob->pbData + sizeof(UINT32); i < count; ++i, record += APPX_DIGEST_RECORD_SIZE)
    {
        BYTE *slot;
        UINT32 present;
        switch (read_u32(record))
        {
        case APPX_DIGEST_AXPC:
            slot = digests->file_records;
            present = APPX_DIGEST_PRESENT_AXPC;
            break;
        case APPX_DIGEST_AXCD:
            slot = digests->central_directory;
            present = APPX_DIGEST_PRESENT_AXCD;
            break;
        case APPX_DIGEST_AXCT:
            slot = digests->content_types;
            present = APPX_DIGEST_PRESENT_AXCT;
            break;
        case APPX_DIGEST_AXBM:
            slot = digests->block_map;
            present = APPX_DIGEST_PRESENT_AXBM;
            break;
        case APPX_DIGEST_AXCI:
            slot = digests->code_integrity;
            present = APPX_DIGEST_PRESENT_AXCI;
            digests->has_code_integrity = TRUE;
            break;
        default: return TRUST_E_BAD_DIGEST;
        }
        if (digests->present & present) return TRUST_E_BAD_DIGEST;
        memcpy(slot, record + sizeof(UINT32), APPX_DIGEST_SIZE);
        digests->present |= present;
    }
    if ((digests->present & APPX_DIGEST_PRESENT_REQUIRED) != APPX_DIGEST_PRESENT_REQUIRED ||
        count != 4 + digests->has_code_integrity)
        return TRUST_E_BAD_DIGEST;
    return S_OK;
}

static HRESULT build_unsigned_trailer(const struct appx_archive *archive, const struct appx_signature_layout *layout,
                                      BYTE **out, SIZE_T *out_size)
{
    const BYTE *data = archive->data ? archive->data : archive->view;
    UINT64 count = layout->count - 1;
    UINT64 directory_size = layout->signature_central - layout->directory;
    UINT64 start = layout->zip64_end ? layout->zip64_end : layout->legacy_end;
    SIZE_T size = archive->size - start;
    BYTE *copy, *legacy;

    *out = NULL;
    *out_size = 0;
    if (!count || directory_size > UINT32_MAX || layout->signature_header > UINT32_MAX ||
        size < END_RECORD_SIZE || !(copy = malloc(size)))
        return !count || directory_size > UINT32_MAX || layout->signature_header > UINT32_MAX ?
               APPX_E_INVALID_PACKAGING_LAYOUT : E_OUTOFMEMORY;
    memcpy(copy, data + start, size);
    legacy = copy + layout->legacy_end - start;
    write_u16(legacy + 4, 0);
    write_u16(legacy + 6, 0);
    if (read_u16(legacy + 8) != UINT16_MAX) write_u16(legacy + 8, count);
    if (read_u16(legacy + 10) != UINT16_MAX) write_u16(legacy + 10, count);
    if (read_u32(legacy + 12) != UINT32_MAX) write_u32(legacy + 12, directory_size);
    if (read_u32(legacy + 16) != UINT32_MAX) write_u32(legacy + 16, layout->signature_header);

    if (layout->zip64_end)
    {
        BYTE *end64 = copy, *locator = copy + ZIP64_END_RECORD_SIZE;
        write_u64(end64 + 24, count);
        write_u64(end64 + 32, count);
        write_u64(end64 + 40, directory_size);
        write_u64(end64 + 48, layout->signature_header);
        write_u64(locator + 8, layout->signature_header + directory_size);
    }
    *out = copy;
    *out_size = size;
    return S_OK;
}

static HRESULT check_archive_digests(const struct appx_archive *archive, const struct appx_digests *expected)
{
    const BYTE *data = archive->data ? archive->data : archive->view;
    struct appx_signature_layout layout;
    BCRYPT_ALG_HANDLE alg;
    BYTE digest[APPX_DIGEST_SIZE], *trailer = NULL, *part = NULL;
    SIZE_T trailer_size, size;
    static const enum appx_part_role roles[] = {PART_CONTENT_TYPES, PART_BLOCK_MAP, PART_CODE_INTEGRITY};
    unsigned int i;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = appx_archive_get_signature_layout(archive, &layout))) return hr;
    TRACE("signature layout local %s directory %s central %s end %s zip64 %s count %s.\n",
          wine_dbgstr_longlong(layout.signature_header), wine_dbgstr_longlong(layout.directory),
          wine_dbgstr_longlong(layout.signature_central), wine_dbgstr_longlong(layout.directory_end),
          wine_dbgstr_longlong(layout.zip64_end), wine_dbgstr_longlong(layout.count));
    if ((status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return crypto_error(status);
    if (FAILED(hr = hash_data(alg, data, layout.signature_header, digest)) ||
        memcmp(digest, expected->file_records, sizeof(digest)))
    {
        if (SUCCEEDED(hr)) hr = TRUST_E_BAD_DIGEST;
        TRACE("AXPC check failed %#lx.\n", hr);
        goto done;
    }
    if (FAILED(hr = build_unsigned_trailer(archive, &layout, &trailer, &trailer_size)) ||
        FAILED(hr = hash_pair(alg, data + layout.directory, layout.signature_central - layout.directory,
                              trailer, trailer_size, digest)) ||
        memcmp(digest, expected->central_directory, sizeof(digest)))
    {
        if (SUCCEEDED(hr)) hr = TRUST_E_BAD_DIGEST;
        TRACE("AXCD check failed %#lx.\n", hr);
        goto done;
    }
    for (i = 0; i < ARRAY_SIZE(roles); ++i)
    {
        enum appx_part_role role = roles[i];
        const BYTE *wanted = role == PART_CONTENT_TYPES ? expected->content_types :
                             role == PART_BLOCK_MAP ? expected->block_map : expected->code_integrity;
        hr = appx_archive_read_package_part(archive, role, MAX_BUNDLE_MANIFEST_SIZE, &part, &size, NULL);
        if (role == PART_CODE_INTEGRITY && hr == APPX_E_MISSING_REQUIRED_FILE)
        {
            hr = expected->has_code_integrity ? TRUST_E_BAD_DIGEST : S_OK;
            break;
        }
        if (FAILED(hr)) break;
        if ((role == PART_CODE_INTEGRITY && !expected->has_code_integrity) ||
            FAILED(hr = hash_data(alg, part, size, digest)) || memcmp(digest, wanted, sizeof(digest)))
        {
            if (SUCCEEDED(hr)) hr = TRUST_E_BAD_DIGEST;
            TRACE("decoded part role %u check failed %#lx.\n", role, hr);
            free(part);
            part = NULL;
            break;
        }
        free(part);
        part = NULL;
    }
done:
    free(part);
    free(trailer);
    BCryptCloseAlgorithmProvider(alg, 0);
    return hr;
}

static HRESULT der_value(const BYTE *data, DWORD size, BYTE tag, const BYTE **value,
                         DWORD *value_size, DWORD *consumed)
{
    DWORD bytes, length = 0, i, header;

    if (size < 2 || data[0] != tag) return TRUST_E_BAD_DIGEST;
    if (!(data[1] & 0x80))
    {
        header = 2;
        length = data[1];
    }
    else
    {
        bytes = data[1] & 0x7f;
        if (!bytes || bytes > sizeof(DWORD) || size < 2 + bytes || !data[2]) return TRUST_E_BAD_DIGEST;
        for (i = 0; i < bytes; ++i) length = (length << 8) | data[2 + i];
        if (length < 128) return TRUST_E_BAD_DIGEST;
        header = 2 + bytes;
    }
    if (length > size - header) return TRUST_E_BAD_DIGEST;
    *value = data + header;
    *value_size = length;
    *consumed = header + length;
    return S_OK;
}

static HRESULT der_sequence_value(const BYTE *data, DWORD size, const BYTE **value, DWORD *value_size)
{
    DWORD consumed;
    HRESULT hr;

    if (FAILED(hr = der_value(data, size, 0x30, value, value_size, &consumed))) return hr;
    return consumed == size ? S_OK : TRUST_E_BAD_DIGEST;
}

static BOOL check_sip_info(const CRYPT_OBJID_BLOB *encoded, enum appx_archive_kind kind)
{
    static const BYTE version[] = {0x02,0x04,0x01,0x01,0x00,0x00,0x04,0x10};
    static const BYTE zero[] = {0x02,0x01,0x00};
    const BYTE *value, *uuid = kind == APPX_ARCHIVE_BUNDLE ? bundle_sip : package_sip;
    DWORD size, i;

    if (FAILED(der_sequence_value(encoded->pbData, encoded->cbData, &value, &size)) ||
        size != sizeof(version) + sizeof(package_sip) + 5 * sizeof(zero) ||
        memcmp(value, version, sizeof(version)) || memcmp(value + sizeof(version), uuid, sizeof(package_sip)))
        return FALSE;
    value += sizeof(version) + sizeof(package_sip);
    for (i = 0; i < 5; ++i, value += sizeof(zero))
        if (memcmp(value, zero, sizeof(zero))) return FALSE;
    return TRUE;
}

static HRESULT parse_spc_content(const BYTE *content, DWORD content_size, enum appx_archive_kind kind,
                                 struct appx_digests *digests)
{
    static const BYTE siginfo_oid[] = {0x2b,0x06,0x01,0x04,0x01,0x82,0x37,0x02,0x01,0x1e};
    static const BYTE sha256_oid[] = {0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01};
    const BYTE *outer, *data, *digest_info, *value;
    DWORD outer_size, data_size, digest_size, value_size, consumed, offset = 0;
    CRYPT_OBJID_BLOB sip, digest;
    HRESULT hr;

    if (FAILED(hr = der_sequence_value(content, content_size, &outer, &outer_size)) ||
        FAILED(hr = der_value(outer, outer_size, 0x30, &data, &data_size, &consumed)))
        return TRUST_E_BAD_DIGEST;
    offset += consumed;
    if (FAILED(hr = der_value(data, data_size, 0x06, &value, &value_size, &consumed)) ||
        value_size != sizeof(siginfo_oid) || memcmp(value, siginfo_oid, sizeof(siginfo_oid)))
        return TRUST_E_BAD_DIGEST;
    data += consumed;
    data_size -= consumed;
    if (FAILED(hr = der_value(data, data_size, 0x30, &value, &value_size, &consumed)) || consumed != data_size)
        return TRUST_E_BAD_DIGEST;
    sip.pbData = (BYTE *)data;
    sip.cbData = consumed;
    if (!check_sip_info(&sip, kind)) return TRUST_E_BAD_DIGEST;

    if (offset >= outer_size ||
        FAILED(hr = der_value(outer + offset, outer_size - offset, 0x30, &digest_info,
                              &digest_size, &consumed)) || offset + consumed != outer_size)
        return TRUST_E_BAD_DIGEST;
    if (FAILED(hr = der_value(digest_info, digest_size, 0x30, &data, &data_size, &consumed)))
        return TRUST_E_BAD_DIGEST;
    offset = consumed;
    if (FAILED(hr = der_value(data, data_size, 0x06, &value, &value_size, &consumed)) ||
        value_size != sizeof(sha256_oid) || memcmp(value, sha256_oid, sizeof(sha256_oid)))
        return TRUST_E_BAD_DIGEST;
    if (data_size - consumed != 2 || data[consumed] != 0x05 || data[consumed + 1] != 0)
        return TRUST_E_BAD_DIGEST;
    if (offset >= digest_size ||
        FAILED(hr = der_value(digest_info + offset, digest_size - offset, 0x04, &value,
                              &value_size, &consumed)) || offset + consumed != digest_size)
        return TRUST_E_BAD_DIGEST;
    digest.pbData = (BYTE *)value;
    digest.cbData = value_size;
    return parse_digest_records(&digest, digests);
}

static const CRYPT_ATTRIBUTE *single_attribute(const CRYPT_ATTRIBUTES *attrs, const char *oid)
{
    const CRYPT_ATTRIBUTE *found = NULL;
    DWORD i;

    for (i = 0; i < attrs->cAttr; ++i)
        if (!strcmp(attrs->rgAttr[i].pszObjId, oid))
        {
            if (found) return NULL;
            found = attrs->rgAttr + i;
        }
    return found && found->cValue == 1 ? found : NULL;
}

static HRESULT crypt_error(HRESULT fallback)
{
    HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
    return FAILED(hr) ? hr : fallback;
}

static HRESULT check_signed_content(HCRYPTMSG message, const CMSG_SIGNER_INFO *info,
                                    enum appx_archive_kind kind, struct appx_digests *digests)
{
    static const BYTE indirect_oid[] = {0x2b,0x06,0x01,0x04,0x01,0x82,0x37,0x02,0x01,0x04};
    const CRYPT_ATTRIBUTE *type_attr, *digest_attr;
    const BYTE *value, *signed_digest;
    BYTE *content = NULL, digest[APPX_DIGEST_SIZE];
    char *inner_type = NULL;
    DWORD content_size = 0, value_size, size, consumed;
    HRESULT hr = TRUST_E_BAD_DIGEST;
    BCRYPT_ALG_HANDLE alg;
    NTSTATUS status;

    type_attr = single_attribute(&info->AuthAttrs, szOID_RSA_contentType);
    digest_attr = single_attribute(&info->AuthAttrs, szOID_RSA_messageDigest);
    if (!type_attr || !digest_attr)
    {
        TRACE("required signed attributes missing.\n");
        return TRUST_E_BAD_DIGEST;
    }
    if (FAILED(der_value(type_attr->rgValue[0].pbData, type_attr->rgValue[0].cbData, 0x06,
                         &value, &value_size, &consumed)) || consumed != type_attr->rgValue[0].cbData ||
        value_size != sizeof(indirect_oid) || memcmp(value, indirect_oid, sizeof(indirect_oid)))
    {
        TRACE("signed contentType check failed.\n");
        goto done;
    }
    if (!CryptMsgGetParam(message, CMSG_INNER_CONTENT_TYPE_PARAM, 0, NULL, &size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        TRACE("inner content type size query failed %#lx.\n", hr);
        goto done;
    }
    if (!(inner_type = malloc(size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!CryptMsgGetParam(message, CMSG_INNER_CONTENT_TYPE_PARAM, 0, inner_type, &size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        TRACE("inner content type fetch failed %#lx.\n", hr);
        goto done;
    }
    if (strcmp(inner_type, SPC_INDIRECT_DATA_OBJID))
    {
        TRACE("inner content type check failed type %s.\n", debugstr_a(inner_type));
        goto done;
    }
    if (FAILED(der_value(digest_attr->rgValue[0].pbData, digest_attr->rgValue[0].cbData, 0x04,
                         &signed_digest, &size, &consumed)) || consumed != digest_attr->rgValue[0].cbData ||
        size != sizeof(digest))
    {
        TRACE("signed messageDigest check failed.\n");
        goto done;
    }
    if (!CryptMsgGetParam(message, CMSG_CONTENT_PARAM, 0, NULL, &content_size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        TRACE("SPC content size query failed %#lx.\n", hr);
        goto done;
    }
    if (!(content = malloc(content_size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!CryptMsgGetParam(message, CMSG_CONTENT_PARAM, 0, content, &content_size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        TRACE("SPC content fetch failed %#lx.\n", hr);
        goto done;
    }
    if (FAILED(hr = der_sequence_value(content, content_size, &value, &value_size)))
    {
        TRACE("SPC content extraction failed size %lu hr %#lx.\n", content_size, hr);
        goto done;
    }
    if ((status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
    {
        hr = crypto_error(status);
        goto done;
    }
    hr = hash_data(alg, value, value_size, digest);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (FAILED(hr) || memcmp(digest, signed_digest, sizeof(digest)))
    {
        if (SUCCEEDED(hr)) hr = TRUST_E_BAD_DIGEST;
        TRACE("signed SPC sequence value hash failed %#lx.\n", hr);
        goto done;
    }
    if (FAILED(hr = parse_spc_content(content, content_size, kind, digests)))
    {
        TRACE("SPC content check failed %#lx.\n", hr);
        goto done;
    }
    hr = S_OK;
    TRACE("signed content and SIP binding passed for kind %u.\n", kind);
done:
    free(inner_type);
    free(content);
    return hr;
}

void appx_authentication_evidence_free(struct wine_appx_authentication_evidence *evidence)
{
    if (!evidence) return;
    CertFreeCertificateContext(evidence->timestamp_signer);
    if (evidence->timestamp_store) CertCloseStore(evidence->timestamp_store, 0);
    if (evidence->timestamp) CryptMemFree(evidence->timestamp);
    CertFreeCertificateContext(evidence->signer);
    if (evidence->message_store) CertCloseStore(evidence->message_store, 0);
    free(evidence);
    appx_object_release();
}

static HRESULT check_timestamp(const CMSG_SIGNER_INFO *info,
                               struct wine_appx_authentication_evidence *evidence)
{
    static const char timestamp_oid[] = "1.3.6.1.4.1.311.3.3.1";
    const CRYPT_ATTRIBUTE *timestamp = NULL;
    DWORD i;

    for (i = 0; i < info->UnauthAttrs.cAttr; ++i)
    {
        const CRYPT_ATTRIBUTE *attr = info->UnauthAttrs.rgAttr + i;

        if (!attr->pszObjId || !*attr->pszObjId) return TRUST_E_BAD_DIGEST;
        if (strcmp(attr->pszObjId, timestamp_oid)) continue;
        if (timestamp || attr->cValue != 1 || !attr->rgValue || !attr->rgValue[0].pbData ||
            !attr->rgValue[0].cbData) return TRUST_E_TIME_STAMP;
        timestamp = attr;
    }
    if (!timestamp) return S_OK;
    if (!info->EncryptedHash.pbData || !info->EncryptedHash.cbData) return TRUST_E_BAD_DIGEST;
    SetLastError(ERROR_SUCCESS);
    if (!CryptVerifyTimeStampSignature(timestamp->rgValue[0].pbData, timestamp->rgValue[0].cbData,
                                       info->EncryptedHash.pbData, info->EncryptedHash.cbData,
                                       evidence->message_store, &evidence->timestamp,
                                       &evidence->timestamp_signer, &evidence->timestamp_store))
        return crypt_error(TRUST_E_TIME_STAMP);
    if (!evidence->timestamp || !evidence->timestamp_signer || !evidence->timestamp_store)
        return E_UNEXPECTED;
    TRACE("RFC 3161 timestamp verification passed.\n");
    return S_OK;
}

static HRESULT authenticate_archive(const struct appx_archive *archive, enum appx_archive_kind kind,
                                    PCCERT_CONTEXT *signer,
                                    struct wine_appx_authentication_evidence **ret_evidence)
{
    static const BYTE header[] = {'P','K','C','X'};
    CMSG_SIGNER_INFO *info = NULL;
    struct appx_digests digests;
    HCRYPTMSG message = NULL;
    PCCERT_CONTEXT cert = NULL;
    struct wine_appx_authentication_evidence *evidence = NULL;
    BYTE *signature = NULL;
    SIZE_T signature_size;
    DWORD count, size;
    HRESULT hr;

    if (signer) *signer = NULL;
    if (ret_evidence) *ret_evidence = NULL;
    hr = appx_archive_read_package_part(archive, PART_SIGNATURE, MAX_BUNDLE_MANIFEST_SIZE,
                                        &signature, &signature_size, NULL);
    if (hr == APPX_E_MISSING_REQUIRED_FILE) return TRUST_E_NOSIGNATURE;
    if (FAILED(hr)) return hr;
    if (signature_size <= sizeof(header) || memcmp(signature, header, sizeof(header)))
    {
        hr = TRUST_E_BAD_DIGEST;
        goto done;
    }
    if (!(message = CryptMsgOpenToDecode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, 0, 0, NULL, NULL)))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        goto done;
    }
    if (!CryptMsgUpdate(message, signature + sizeof(header), signature_size - sizeof(header), TRUE))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        goto done;
    }
    size = sizeof(count);
    if (!CryptMsgGetParam(message, CMSG_SIGNER_COUNT_PARAM, 0, &count, &size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        goto done;
    }
    if (count != 1)
    {
        hr = TRUST_E_BAD_DIGEST;
        goto done;
    }
    if (!CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, NULL, &size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        goto done;
    }
    if (!(info = calloc(1, size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, info, &size))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        goto done;
    }
    SetLastError(ERROR_SUCCESS);
    if (!CryptMsgGetAndVerifySigner(message, 0, NULL, CMSG_USE_SIGNER_INDEX_FLAG, &cert, &(DWORD){0}))
    {
        hr = crypt_error(TRUST_E_BAD_DIGEST);
        TRACE("CMS signer verification failed %#lx.\n", hr);
        goto done;
    }
    if (!cert)
    {
        hr = TRUST_E_BAD_DIGEST;
        goto done;
    }
    TRACE("CMS signer signature passed.\n");
    if (FAILED(hr = check_signed_content(message, info, kind, &digests)) ||
        FAILED(hr = check_archive_digests(archive, &digests)))
    {
        TRACE("package authentication failed %#lx.\n", hr);
        goto done;
    }
    TRACE("archive authentication passed.\n");
    if (ret_evidence)
    {
        if (!(evidence = calloc(1, sizeof(*evidence))))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        appx_object_addref();
        evidence->signer = cert;
        cert = NULL;
        SetLastError(ERROR_SUCCESS);
        if (!(evidence->message_store = CertOpenStore(CERT_STORE_PROV_MSG,
                X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, 0, message)))
        {
            hr = crypt_error(E_FAIL);
            goto done;
        }
        if (FAILED(hr = check_timestamp(info, evidence))) goto done;
        *ret_evidence = evidence;
        evidence = NULL;
    }
    else
    {
        *signer = cert;
        cert = NULL;
    }
done:
    appx_authentication_evidence_free(evidence);
    CertFreeCertificateContext(cert);
    free(info);
    if (message) CryptMsgClose(message);
    free(signature);
    return hr;
}

HRESULT appx_archive_authenticate(const struct appx_archive *archive, enum appx_archive_kind kind,
                                  PCCERT_CONTEXT *signer)
{
    return authenticate_archive(archive, kind, signer, NULL);
}

HRESULT appx_archive_authenticate_evidence(const struct appx_archive *archive, enum appx_archive_kind kind,
                                           struct wine_appx_authentication_evidence **evidence)
{
    return authenticate_archive(archive, kind, NULL, evidence);
}
