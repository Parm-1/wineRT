/*
 * RFC 3161 timestamp signature verification.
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

#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "wincrypt.h"
#include "bcrypt.h"
#include "snmp.h"
#include "crypt32_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(crypt);

#define TIMESTAMP_ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define ASN_CONSTRUCTED_CONTEXT(n) (ASN_CONTEXT | ASN_CONSTRUCTOR | (n))
#define TIMESTAMP_CONTENT_TYPE "1.2.840.113549.1.9.16.1.4"
#define SIGNING_CERTIFICATE "1.2.840.113549.1.9.16.2.12"
#define SIGNING_CERTIFICATE_V2 "1.2.840.113549.1.9.16.2.47"

struct timestamp_token
{
    CRYPT_DATA_BLOB signed_data, info, digest_algorithm, signer_digest, signature_algorithm, attrs, certificates;
};

struct timestamp_digest
{
    const char *oid, *rsa_oid;
    const WCHAR *algorithm;
    DWORD size;
};

enum { TIMESTAMP_SHA1, TIMESTAMP_SHA256 };

static const struct timestamp_digest timestamp_digests[] =
{
    { szOID_OIWSEC_sha1, szOID_RSA_SHA1RSA, BCRYPT_SHA1_ALGORITHM, 20 },
    { szOID_NIST_sha256, szOID_RSA_SHA256RSA, BCRYPT_SHA256_ALGORITHM, 32 },
    { szOID_NIST_sha384, szOID_RSA_SHA384RSA, BCRYPT_SHA384_ALGORITHM, 48 },
    { szOID_NIST_sha512, szOID_RSA_SHA512RSA, BCRYPT_SHA512_ALGORITHM, 64 },
};

struct timestamp_cert_id
{
    const struct timestamp_digest *digest;
    CRYPT_DATA_BLOB hash, issuer;
    CRYPT_INTEGER_BLOB *serial;
};

static BOOL timestamp_error(DWORD error)
{
    SetLastError(error);
    return FALSE;
}

/* Advance only after consuming a bounded, definite-length DER element. */
static BOOL timestamp_take_der(CRYPT_DATA_BLOB *input, BYTE tag, CRYPT_DATA_BLOB *encoded,
                               CRYPT_DATA_BLOB *value)
{
    const BYTE *bytes = input->pbData;
    DWORD i, count, header = 2, length;

    if (input->cbData < header || bytes[0] != tag)
        return timestamp_error(CRYPT_E_ASN1_CORRUPT);

    length = bytes[1];
    if (length & 0x80)
    {
        count = length & 0x7f;
        if (!count || count > sizeof(length) || count > input->cbData - header || !bytes[header])
            return timestamp_error(CRYPT_E_ASN1_CORRUPT);
        length = 0;
        for (i = 0; i < count; i++) length = (length << 8) | bytes[header + i];
        if (length < 128) return timestamp_error(CRYPT_E_ASN1_CORRUPT);
        header += count;
    }

    if (length > input->cbData - header) return timestamp_error(CRYPT_E_ASN1_CORRUPT);
    if (encoded)
    {
        encoded->pbData = input->pbData;
        encoded->cbData = header + length;
    }
    if (value)
    {
        value->pbData = input->pbData + header;
        value->cbData = length;
    }
    input->pbData += header + length;
    input->cbData -= header + length;
    return TRUE;
}

static BOOL timestamp_unwrap_der(CRYPT_DATA_BLOB blob, BYTE tag, CRYPT_DATA_BLOB *value)
{
    return timestamp_take_der(&blob, tag, NULL, value) &&
           (!blob.cbData || timestamp_error(CRYPT_E_ASN1_CORRUPT));
}

static BOOL timestamp_oid_equal(const CRYPT_DATA_BLOB *encoded, const char *oid)
{
    BYTE der[32];
    DWORD len = sizeof(der);

    return CRYPT_AsnEncodeOid(0, NULL, oid, 0, NULL, der, &len) &&
           encoded->cbData == len && !memcmp(encoded->pbData, der, len);
}

static BOOL timestamp_algorithm_oid(CRYPT_DATA_BLOB algorithm, CRYPT_DATA_BLOB *oid)
{
    CRYPT_DATA_BLOB parameters;

    if (!timestamp_unwrap_der(algorithm, ASN_SEQUENCEOF, &algorithm) ||
        !timestamp_take_der(&algorithm, ASN_OBJECTIDENTIFIER, oid, NULL))
        return FALSE;
    if (!algorithm.cbData) return TRUE;
    /* For the accepted algorithms, parameters are absent or ASN.1 NULL. */
    return timestamp_unwrap_der(algorithm, ASN_NULL, &parameters) &&
           (!parameters.cbData || timestamp_error(CRYPT_E_ASN1_CORRUPT));
}

static BOOL timestamp_read_token(CRYPT_DATA_BLOB encoded, struct timestamp_token *token)
{
    CRYPT_DATA_BLOB oid, content, data, digests, signer, signers;

    if (!timestamp_unwrap_der(encoded, ASN_SEQUENCEOF, &encoded) ||
        !timestamp_take_der(&encoded, ASN_OBJECTIDENTIFIER, &oid, NULL))
        return FALSE;
    if (!timestamp_oid_equal(&oid, szOID_RSA_signedData))
        return timestamp_error(CRYPT_E_INVALID_MSG_TYPE);

    if (!timestamp_unwrap_der(encoded, ASN_CONSTRUCTED_CONTEXT(0), &content) ||
        !timestamp_unwrap_der(content, ASN_SEQUENCEOF, &data) ||
        !timestamp_take_der(&data, ASN_INTEGER, NULL, NULL) ||
        !timestamp_take_der(&data, ASN_CONSTRUCTOR | ASN_SETOF, NULL, &digests) ||
        !timestamp_unwrap_der(digests, ASN_SEQUENCEOF, NULL) ||
        !timestamp_take_der(&data, ASN_SEQUENCEOF, NULL, &encoded) ||
        !timestamp_take_der(&encoded, ASN_OBJECTIDENTIFIER, &oid, NULL))
        return FALSE;
    if (!timestamp_oid_equal(&oid, TIMESTAMP_CONTENT_TYPE))
        return timestamp_error(CRYPT_E_INVALID_MSG_TYPE);
    token->signed_data = content;
    token->digest_algorithm = digests;

    if (!timestamp_unwrap_der(encoded, ASN_CONSTRUCTED_CONTEXT(0), &encoded) ||
        !timestamp_unwrap_der(encoded, ASN_OCTETSTRING, &token->info) ||
        !timestamp_unwrap_der(token->info, ASN_SEQUENCEOF, NULL))
        return FALSE;

    if (data.cbData && data.pbData[0] == ASN_CONSTRUCTED_CONTEXT(0) &&
        !timestamp_take_der(&data, ASN_CONSTRUCTED_CONTEXT(0), NULL, &token->certificates))
        return FALSE;
    if (data.cbData && data.pbData[0] == ASN_CONSTRUCTED_CONTEXT(1) &&
        !timestamp_take_der(&data, ASN_CONSTRUCTED_CONTEXT(1), NULL, NULL))
        return FALSE;
    if (!timestamp_unwrap_der(data, ASN_CONSTRUCTOR | ASN_SETOF, &signers) ||
        !timestamp_unwrap_der(signers, ASN_SEQUENCEOF, &signer) ||
        !timestamp_take_der(&signer, ASN_INTEGER, NULL, NULL))
        return FALSE;

    if (signer.cbData && signer.pbData[0] == ASN_CONTEXT)
    {
        if (!timestamp_take_der(&signer, ASN_CONTEXT, NULL, NULL)) return FALSE;
    }
    else if (!timestamp_take_der(&signer, ASN_SEQUENCEOF, NULL, NULL))
        return FALSE;

    if (!timestamp_take_der(&signer, ASN_SEQUENCEOF, &token->signer_digest, NULL) ||
        !timestamp_take_der(&signer, ASN_CONSTRUCTED_CONTEXT(0), &token->attrs, NULL) ||
        !timestamp_take_der(&signer, ASN_SEQUENCEOF, &token->signature_algorithm, NULL) ||
        !timestamp_take_der(&signer, ASN_OCTETSTRING, NULL, NULL))
        return FALSE;

    return !signer.cbData || timestamp_unwrap_der(signer, ASN_CONSTRUCTED_CONTEXT(1), NULL);
}

static const struct timestamp_digest *timestamp_digest_from_oid(const CRYPT_DATA_BLOB *oid)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(timestamp_digests); i++)
        if (timestamp_oid_equal(oid, timestamp_digests[i].oid)) return &timestamp_digests[i];
    SetLastError(NTE_BAD_ALGID);
    return NULL;
}

static const struct timestamp_digest *timestamp_signer_algorithms(const struct timestamp_token *token)
{
    CRYPT_DATA_BLOB oid;
    const struct timestamp_digest *digest;

    if (!timestamp_algorithm_oid(token->signer_digest, &oid) ||
        !(digest = timestamp_digest_from_oid(&oid)) ||
        !timestamp_algorithm_oid(token->digest_algorithm, &oid))
        return NULL;
    if (!timestamp_oid_equal(&oid, digest->oid))
    {
        SetLastError(NTE_BAD_ALGID);
        return NULL;
    }
    if (!timestamp_algorithm_oid(token->signature_algorithm, &oid)) return NULL;
    if (!timestamp_oid_equal(&oid, szOID_RSA_RSA) && !timestamp_oid_equal(&oid, digest->rsa_oid))
    {
        SetLastError(NTE_BAD_ALGID);
        return NULL;
    }
    return digest;
}

static BOOL timestamp_check_digest(const struct timestamp_digest *digest, const BYTE *data, DWORD len,
                                   const CRYPT_DATA_BLOB *expected, DWORD error)
{
    BYTE hash[64];
    DWORD size = sizeof(hash);

    if (expected->cbData != digest->size) return timestamp_error(error);
    if (!CryptHashCertificate2(digest->algorithm, 0, NULL, data, len, hash, &size)) return FALSE;
    return (size == expected->cbData && !memcmp(hash, expected->pbData, size)) ||
           timestamp_error(error);
}

static BOOL timestamp_read_cert_id_entry(CRYPT_DATA_BLOB entry, BOOL v2, struct timestamp_cert_id *id)
{
    CRYPT_DATA_BLOB alg, oid, issuer_serial, names, name, serial;
    DWORD size;

    id->digest = &timestamp_digests[v2 ? TIMESTAMP_SHA256 : TIMESTAMP_SHA1];
    if (v2 && entry.cbData && entry.pbData[0] == ASN_SEQUENCEOF)
    {
        if (!timestamp_take_der(&entry, ASN_SEQUENCEOF, &alg, NULL) ||
            !timestamp_algorithm_oid(alg, &oid) ||
            !(id->digest = timestamp_digest_from_oid(&oid)))
            return FALSE;
    }
    if (!timestamp_take_der(&entry, ASN_OCTETSTRING, NULL, &id->hash)) return FALSE;
    if (id->hash.cbData != id->digest->size) return timestamp_error(CRYPT_E_HASH_VALUE);
    if (!entry.cbData) return TRUE;

    if (!timestamp_unwrap_der(entry, ASN_SEQUENCEOF, &issuer_serial) ||
        !timestamp_take_der(&issuer_serial, ASN_SEQUENCEOF, NULL, &names) ||
        !timestamp_unwrap_der(names, ASN_CONSTRUCTED_CONTEXT(4), &name) ||
        !timestamp_unwrap_der(name, ASN_SEQUENCEOF, NULL) ||
        !timestamp_take_der(&issuer_serial, ASN_INTEGER, &serial, NULL) ||
        issuer_serial.cbData)
        return timestamp_error(CRYPT_E_ASN1_CORRUPT);
    id->issuer = name;
    return CryptDecodeObjectEx(X509_ASN_ENCODING, X509_MULTI_BYTE_INTEGER, serial.pbData, serial.cbData,
                               CRYPT_DECODE_ALLOC_FLAG, NULL, &id->serial, &size);
}

static BOOL timestamp_read_cert_id(CRYPT_DATA_BLOB encoded, BOOL v2, struct timestamp_cert_id *id)
{
    CRYPT_DATA_BLOB list, entry;
    struct timestamp_cert_id additional;

    if (!timestamp_unwrap_der(encoded, ASN_SEQUENCEOF, &encoded) ||
        !timestamp_take_der(&encoded, ASN_SEQUENCEOF, NULL, &list) ||
        !timestamp_take_der(&list, ASN_SEQUENCEOF, NULL, &entry))
        return FALSE;

    /* The first ESSCertID binds the signer. Later IDs constrain path or
     * authorization validation, which this API leaves to the caller. */
    if (encoded.cbData) return timestamp_error(ERROR_NOT_SUPPORTED);
    if (!timestamp_read_cert_id_entry(entry, v2, id)) return FALSE;
    while (list.cbData)
    {
        memset(&additional, 0, sizeof(additional));
        if (!timestamp_take_der(&list, ASN_SEQUENCEOF, NULL, &entry) ||
            !timestamp_read_cert_id_entry(entry, v2, &additional))
        {
            LocalFree(additional.serial);
            return FALSE;
        }
        LocalFree(additional.serial);
    }
    return TRUE;
}

static BOOL timestamp_check_attrs(const struct timestamp_token *token, const CRYPT_ATTRIBUTES *attrs,
                                  const struct timestamp_digest *digest, struct timestamp_cert_id ids[2])
{
    static const char *const oids[] =
    {
        szOID_RSA_contentType, szOID_RSA_messageDigest, SIGNING_CERTIFICATE, SIGNING_CERTIFICATE_V2,
    };
    const CRYPT_DATA_BLOB *values[ARRAY_SIZE(oids)] = {0};
    CRYPT_DATA_BLOB hash;
    BYTE *encoded;
    DWORD size, i, j;
    BOOL matches;

    /* Require the signed attributes to be canonical DER. Compare the
     * sorted SET OF encoding with the original [0] IMPLICIT field, which
     * differs only in the tag. CryptMsg still verifies the signature. */
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, PKCS_ATTRIBUTES, attrs, CRYPT_ENCODE_ALLOC_FLAG,
                             NULL, &encoded, &size))
        return FALSE;
    matches = size > 1 && size == token->attrs.cbData &&
              encoded[0] == (ASN_CONSTRUCTOR | ASN_SETOF) &&
              !memcmp(encoded + 1, token->attrs.pbData + 1, size - 1);
    LocalFree(encoded);
    if (!matches) return timestamp_error(CRYPT_E_ASN1_CORRUPT);

    for (i = 0; i < attrs->cAttr; i++)
    {
        const CRYPT_ATTRIBUTE *attr = &attrs->rgAttr[i];

        if (!attr->pszObjId || !*attr->pszObjId) return timestamp_error(CRYPT_E_ASN1_CORRUPT);
        for (j = 0; j < ARRAY_SIZE(oids); j++)
        {
            if (strcmp(attr->pszObjId, oids[j])) continue;
            if (values[j] || attr->cValue != 1) return timestamp_error(CRYPT_E_ASN1_CORRUPT);
            values[j] = attr->rgValue;
            break;
        }
    }
    if (!values[0] || !values[1] || (!values[2] && !values[3]))
        return timestamp_error(CRYPT_E_ATTRIBUTES_MISSING);
    if (!timestamp_oid_equal(values[0], TIMESTAMP_CONTENT_TYPE))
        return timestamp_error(CRYPT_E_INVALID_MSG_TYPE);
    if (!timestamp_unwrap_der(*values[1], ASN_OCTETSTRING, &hash) ||
        !timestamp_check_digest(digest, token->info.pbData, token->info.cbData, &hash, CRYPT_E_HASH_VALUE))
        return FALSE;
    return (!values[2] || timestamp_read_cert_id(*values[2], FALSE, &ids[0])) &&
           (!values[3] || timestamp_read_cert_id(*values[3], TRUE, &ids[1]));
}

static BOOL timestamp_match_cert(PCCERT_CONTEXT cert, const struct timestamp_cert_id ids[2])
{
    unsigned int i;

    for (i = 0; i < 2; i++)
    {
        CERT_NAME_BLOB issuer = ids[i].issuer;

        if (!ids[i].digest) continue;
        if (ids[i].serial &&
            (!CertCompareCertificateName(X509_ASN_ENCODING, &issuer, &cert->pCertInfo->Issuer) ||
             !CertCompareIntegerBlob(ids[i].serial, &cert->pCertInfo->SerialNumber)))
            return timestamp_error(CRYPT_E_NOT_FOUND);
        if (!timestamp_check_digest(ids[i].digest, cert->pbCertEncoded, cert->cbCertEncoded,
                                    &ids[i].hash, CRYPT_E_NOT_FOUND))
            return FALSE;
    }
    return TRUE;
}

static PCCERT_CONTEXT timestamp_find_signer(HCERTSTORE store, const CERT_ID *signer_id,
                                            const struct timestamp_cert_id ids[2])
{
    PCCERT_CONTEXT cert = NULL;

    while ((cert = CertFindCertificateInStore(store, TIMESTAMP_ENCODING, 0, CERT_FIND_CERT_ID, signer_id, cert)))
    {
        if (timestamp_match_cert(cert, ids)) return cert;
        if (GetLastError() != (DWORD)CRYPT_E_NOT_FOUND)
        {
            DWORD error = GetLastError();
            CertFreeCertificateContext(cert);
            SetLastError(error);
            return NULL;
        }
    }
    return NULL;
}

static HCERTSTORE timestamp_open_certificate_store(const CRYPT_DATA_BLOB *certificates)
{
    CRYPT_DATA_BLOB set = *certificates, encoded;
    HCERTSTORE store;
    BYTE tag;
    DWORD error;

    if (!(store = CertOpenStore(CERT_STORE_PROV_MEMORY, X509_ASN_ENCODING, 0, 0, NULL))) return NULL;
    while (set.cbData)
    {
        tag = set.pbData[0];
        if (!timestamp_take_der(&set, tag, &encoded, NULL)) goto error;
        if (tag == ASN_SEQUENCEOF)
        {
            if (!CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, encoded.pbData,
                                                  encoded.cbData, CERT_STORE_ADD_ALWAYS, NULL))
                goto error;
        }
        else if (tag < ASN_CONSTRUCTED_CONTEXT(0) || tag > ASN_CONSTRUCTED_CONTEXT(3))
        {
            timestamp_error(CRYPT_E_ASN1_CORRUPT);
            goto error;
        }
        /* Attribute and other CertificateChoices are not X.509 signer
         * certificates. The original token remains available to the caller. */
    }
    return store;

error:
    error = GetLastError();
    CertCloseStore(store, 0);
    SetLastError(error);
    return NULL;
}


static BOOL timestamp_null_parameters(const CRYPT_DATA_BLOB *parameters)
{
    return !parameters->cbData ||
           (parameters->cbData == 2 && parameters->pbData[0] == ASN_NULL && !parameters->pbData[1]);
}

static BOOL timestamp_check_imprint(const CRYPT_TIMESTAMP_INFO *info, const BYTE *data, DWORD size)
{
    const CRYPT_ALGORITHM_IDENTIFIER *alg = &info->HashAlgorithm;
    const struct timestamp_digest *digest;
    unsigned int i;

    if (info->dwVersion != TIMESTAMP_VERSION) return timestamp_error(CRYPT_E_ASN1_CORRUPT);
    if (!alg->pszObjId || !timestamp_null_parameters(&alg->Parameters))
        return timestamp_error(NTE_BAD_ALGID);

    for (i = 0; i < ARRAY_SIZE(timestamp_digests); i++)
        if (!strcmp(alg->pszObjId, timestamp_digests[i].oid)) break;
    if (i == ARRAY_SIZE(timestamp_digests)) return timestamp_error(NTE_BAD_ALGID);
    digest = &timestamp_digests[i];

    if (info->HashedMessage.cbData != digest->size) return timestamp_error(NTE_BAD_HASH);
    /* A supplied empty buffer is hashed. Only a null pointer omits the check. */
    return !data || timestamp_check_digest(digest, data, size, &info->HashedMessage, NTE_BAD_HASH);
}

static CRYPT_TIMESTAMP_CONTEXT *timestamp_create_context(const CRYPT_DATA_BLOB *message,
                                                         const CRYPT_DATA_BLOB *info,
                                                         const BYTE *data, DWORD data_size)
{
    CRYPT_TIMESTAMP_CONTEXT *context;
    DWORD size, error;

    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, TIMESTAMP_INFO, info->pbData, info->cbData,
                             0, NULL, NULL, &size))
        return NULL;
    if (size > MAXDWORD - sizeof(*context) || message->cbData > MAXDWORD - sizeof(*context) - size)
    {
        SetLastError(ERROR_ARITHMETIC_OVERFLOW);
        return NULL;
    }
    if (!(context = CryptMemAlloc(sizeof(*context) + size + message->cbData)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }
    /* Keep both structures pointer-aligned. Decode an owned copy and leave
     * no uninitialized bytes where the decoder preserves absent fields. */
    memset(context, 0, sizeof(*context) + size);
    context->pTimeStamp = (CRYPT_TIMESTAMP_INFO *)(context + 1);
    context->pbEncoded = (BYTE *)context->pTimeStamp + size;
    context->cbEncoded = message->cbData;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, TIMESTAMP_INFO, info->pbData, info->cbData,
                             0, NULL, context->pTimeStamp, &size) ||
        !timestamp_check_imprint(context->pTimeStamp, data, data_size))
    {
        error = GetLastError();
        CryptMemFree(context);
        SetLastError(error);
        return NULL;
    }
    memcpy(context->pbEncoded, message->pbData, message->cbData);
    return context;
}

BOOL WINAPI CryptVerifyTimeStampSignature(const BYTE *encoded, DWORD encoded_size, const BYTE *data,
                                           DWORD data_size, HCERTSTORE additional_store,
                                           PCRYPT_TIMESTAMP_CONTEXT *ret_context, PCCERT_CONTEXT *ret_signer,
                                           HCERTSTORE *ret_store)
{
    CMSG_CTRL_VERIFY_SIGNATURE_EX_PARA verify = { sizeof(verify), 0, 0, CMSG_VERIFY_SIGNER_CERT, NULL };
    struct timestamp_cert_id ids[2] = {0};
    struct timestamp_token token = {0};
    CRYPT_DATA_BLOB message = { encoded_size, NULL };
    CRYPT_TIMESTAMP_CONTEXT *context;
    const CRYPT_ALGORITHM_IDENTIFIER *key_alg;
    const struct timestamp_digest *digest;
    CMSG_CMS_SIGNER_INFO *signer = NULL;
    PCCERT_CONTEXT cert = NULL;
    HCERTSTORE store = NULL;
    HCRYPTMSG msg = NULL;
    DWORD error, size;
    BOOL ret = FALSE;

    TRACE("(%p, %lu, %p, %lu, %p, %p, %p, %p)\n", encoded, encoded_size, data, data_size,
          additional_store, ret_context, ret_signer, ret_store);

    if (!ret_context) return timestamp_error(ERROR_INVALID_PARAMETER);
    *ret_context = NULL;
    if (ret_signer) *ret_signer = NULL;
    if (ret_store) *ret_store = NULL;
    if (!encoded || (!data && data_size)) return timestamp_error(ERROR_INVALID_PARAMETER);
    if (!encoded_size) return timestamp_error(CRYPT_E_ASN1_CORRUPT);
    if (!(message.pbData = CryptMemAlloc(encoded_size))) return timestamp_error(ERROR_OUTOFMEMORY);
    /* Validate and return the same bytes. Keep the caller's input out of
     * the individual parsing, signature and result-construction passes. */
    memcpy(message.pbData, encoded, encoded_size);

    if (!timestamp_read_token(message, &token) || !(digest = timestamp_signer_algorithms(&token)))
        goto done;
    if (!(msg = CryptMsgOpenToDecode(TIMESTAMP_ENCODING, 0, CMSG_SIGNED, 0, NULL, NULL)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto done;
    }
    if (!CryptMsgUpdate(msg, token.signed_data.pbData, token.signed_data.cbData, TRUE) ||
        !CryptMsgGetParam(msg, CMSG_CMS_SIGNER_INFO_PARAM, 0, NULL, &size))
        goto done;

    if (!(signer = CryptMemAlloc(size)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto done;
    }
    if (!CryptMsgGetParam(msg, CMSG_CMS_SIGNER_INFO_PARAM, 0, signer, &size)) goto done;
    if (!signer->HashAlgorithm.pszObjId || strcmp(signer->HashAlgorithm.pszObjId, digest->oid))
    {
        SetLastError(NTE_BAD_ALGID);
        goto done;
    }
    if (!timestamp_check_attrs(&token, &signer->AuthAttrs, digest, ids)) goto done;

    if (!(store = timestamp_open_certificate_store(&token.certificates))) goto done;
    cert = timestamp_find_signer(store, &signer->SignerId, ids);
    if (!cert && GetLastError() == (DWORD)CRYPT_E_NOT_FOUND && additional_store)
        cert = timestamp_find_signer(additional_store, &signer->SignerId, ids);
    if (!cert)
    {
        if (GetLastError() == (DWORD)CRYPT_E_NOT_FOUND) SetLastError(CRYPT_E_SIGNER_NOT_FOUND);
        goto done;
    }
    key_alg = &cert->pCertInfo->SubjectPublicKeyInfo.Algorithm;
    if (!key_alg->pszObjId || strcmp(key_alg->pszObjId, szOID_RSA_RSA) ||
        !timestamp_null_parameters(&key_alg->Parameters))
    {
        SetLastError(NTE_BAD_ALGID);
        goto done;
    }
    verify.pvSigner = (void *)cert;
    if (!CryptMsgControl(msg, 0, CMSG_CTRL_VERIFY_SIGNATURE_EX, &verify)) goto done;

    if (!(context = timestamp_create_context(&message, &token.info, data, data_size))) goto done;
    *ret_context = context;
    if (ret_signer)
    {
        *ret_signer = cert;
        cert = NULL;
    }
    if (ret_store)
    {
        *ret_store = store;
        store = NULL;
    }
    ret = TRUE;

done:
    error = ret ? ERROR_SUCCESS : GetLastError();
    LocalFree(ids[0].serial);
    LocalFree(ids[1].serial);
    CryptMemFree(signer);
    if (cert) CertFreeCertificateContext(cert);
    if (store) CertCloseStore(store, 0);
    if (msg) CryptMsgClose(msg);
    CryptMemFree(message.pbData);
    SetLastError(error);
    return ret;
}
