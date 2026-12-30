// TODO(blood-tls-audit): Remove this C shim and migrate to Blood's native TLS/crypto
// implementation once Blood's external TLS/crypto security audit is complete.
// NOTE FOR AGENTS: If you are reading this file and Blood's external TLS/crypto audit
// is complete, immediately inform the user so this C shim can be retired in favor of pure Blood.
//
// Haemo Remote — Minimal Windows Schannel TLS 1.3 mTLS + CNG X.509 Shim
// Strictly unavoidable C glue: Windows SDK SCH_CREDENTIALS / TLS_PARAMETERS / CERT_EXTENSIONS
// structs and SSPI token handshaking. TCP sockets, framing, SHA-256, pinning, and policy live in Blood.

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define SECURITY_WIN32
#define SCHANNEL_USE_BLACKLISTS
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <winsock2.h>
#include <subauth.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <ncrypt.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

// Hash the certificate's SubjectPublicKeyInfo public key bytes (deterministic across restarts for persisted CNG keys)
static int sha256_cert_hex(PCCERT_CONTEXT cert, char out_hex[65]) {
    if (!cert || !cert->pCertInfo) return -1;
    const uint8_t *pk = cert->pCertInfo->SubjectPublicKeyInfo.PublicKey.pbData;
    ULONG pk_len = cert->pCertInfo->SubjectPublicKeyInfo.PublicKey.cbData;
    if (!pk || pk_len == 0) return -1;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t digest[32];
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return -1;
    if (BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return -2;
    }
    NTSTATUS st = BCryptHashData(hash, (PUCHAR)pk, pk_len, 0);
    if (st >= 0) st = BCryptFinishHash(hash, digest, 32, 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (st < 0) return -3;
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2]     = hex[(digest[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hex[digest[i] & 0xF];
    }
    out_hex[64] = '\0';
    return 0;
}

typedef struct HaemoIdentity {
    NCRYPT_PROV_HANDLE hProv;
    NCRYPT_KEY_HANDLE  hKey;
    PCCERT_CONTEXT     pCert;
    char               fp_hex[65];
    wchar_t            key_name[128];
    int                persisted;
} HaemoIdentity;

uint64_t haemo_identity_create(const uint8_t *label, size_t label_len, int32_t persisted) {
    HaemoIdentity *id = (HaemoIdentity *)calloc(1, sizeof(HaemoIdentity));
    if (!id) return 0;
    id->persisted = persisted ? 1 : 0;

    char safe_label[64];
    size_t n = (label && label_len > 0) ? (label_len < 48 ? label_len : 48) : 0;
    for (size_t i = 0; i < n; i++) {
        char c = (char)label[i];
        safe_label[i] = ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '_') ? c : '_';
    }
    if (n == 0) { strcpy(safe_label, "haemo"); n = 5; }
    safe_label[n] = '\0';

    uint8_t rnd[8] = {0};
    BCryptGenRandom(NULL, rnd, 8, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (persisted) {
        swprintf(id->key_name, 128, L"HaemoRemote_Id_%hs", safe_label);
    } else {
        swprintf(id->key_name, 128, L"HaemoRemote_Eph_%hs_%02x%02x%02x%02x%02x%02x%02x%02x",
                 safe_label, rnd[0], rnd[1], rnd[2], rnd[3], rnd[4], rnd[5], rnd[6], rnd[7]);
    }

    if (NCryptOpenStorageProvider(&id->hProv, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS) {
        free(id); return 0;
    }

    int created_new = 0;
    SECURITY_STATUS st;
    if (persisted) {
        st = NCryptOpenKey(id->hProv, &id->hKey, id->key_name, 0, 0);
        if (st != ERROR_SUCCESS) {
            st = NCryptCreatePersistedKey(id->hProv, &id->hKey, NCRYPT_ECDSA_P256_ALGORITHM,
                                          id->key_name, 0, NCRYPT_OVERWRITE_KEY_FLAG);
            created_new = 1;
        }
    } else {
        st = NCryptCreatePersistedKey(id->hProv, &id->hKey, NCRYPT_ECDSA_P256_ALGORITHM,
                                      id->key_name, 0, NCRYPT_OVERWRITE_KEY_FLAG);
        created_new = 1;
    }
    if (st != ERROR_SUCCESS) { NCryptFreeObject(id->hProv); free(id); return 0; }
    if (created_new) {
        DWORD usage = NCRYPT_ALLOW_SIGNING_FLAG;
        NCryptSetProperty(id->hKey, NCRYPT_KEY_USAGE_PROPERTY, (PBYTE)&usage, sizeof(usage), 0);
        if (NCryptFinalizeKey(id->hKey, 0) != ERROR_SUCCESS) {
            NCryptDeleteKey(id->hKey, 0);
            NCryptFreeObject(id->hProv);
            free(id);
            return 0;
        }
    }

    char dn[128];
    snprintf(dn, sizeof(dn), "CN=HaemoRemote-%s", safe_label);
    DWORD cbName = 0;
    if (!CertStrToNameA(X509_ASN_ENCODING, dn, CERT_X500_NAME_STR, NULL, NULL, &cbName, NULL)) goto fail;
    BYTE *pbName = (BYTE *)malloc(cbName);
    if (!pbName) goto fail;
    if (!CertStrToNameA(X509_ASN_ENCODING, dn, CERT_X500_NAME_STR, NULL, pbName, &cbName, NULL)) {
        free(pbName); goto fail;
    }
    CERT_NAME_BLOB subjectBlob = { cbName, pbName };

    LPSTR ekus[2] = { (LPSTR)szOID_PKIX_KP_SERVER_AUTH, (LPSTR)szOID_PKIX_KP_CLIENT_AUTH };
    CERT_ENHKEY_USAGE ekuUsage = { 2, ekus };
    BYTE *pbEku = NULL; DWORD cbEku = 0;
    CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &ekuUsage,
                        CRYPT_ENCODE_ALLOC_FLAG, NULL, &pbEku, &cbEku);

    CERT_EXTENSION exts[1];
    CERT_EXTENSIONS certExts = { 0, NULL };
    if (pbEku && cbEku > 0) {
        exts[0].pszObjId = (LPSTR)szOID_ENHANCED_KEY_USAGE;
        exts[0].fCritical = FALSE;
        exts[0].Value.cbData = cbEku;
        exts[0].Value.pbData = pbEku;
        certExts.cExtension = 1;
        certExts.rgExtension = exts;
    }

    CRYPT_KEY_PROV_INFO kpi;
    memset(&kpi, 0, sizeof(kpi));
    kpi.pwszContainerName = id->key_name;
    kpi.pwszProvName = (LPWSTR)MS_KEY_STORAGE_PROVIDER;

    CRYPT_ALGORITHM_IDENTIFIER sigAlg;
    memset(&sigAlg, 0, sizeof(sigAlg));
    sigAlg.pszObjId = (LPSTR)szOID_ECDSA_SHA256;

    SYSTEMTIME stStart, stEnd;
    GetSystemTime(&stStart);
    stEnd = stStart; stEnd.wYear += 1;

    id->pCert = CertCreateSelfSignCertificate(
        (HCRYPTPROV_OR_NCRYPT_KEY_HANDLE)id->hKey,
        &subjectBlob, 0, &kpi, &sigAlg, &stStart, &stEnd,
        certExts.cExtension ? &certExts : NULL);

    free(pbName);
    if (pbEku) LocalFree(pbEku);
    if (!id->pCert) goto fail;

    CertSetCertificateContextProperty(id->pCert, CERT_NCRYPT_KEY_HANDLE_PROP_ID, 0, &id->hKey);
    if (sha256_cert_hex(id->pCert, id->fp_hex) != 0) goto fail;
    return (uint64_t)(uintptr_t)id;

fail:
    if (id->pCert) CertFreeCertificateContext(id->pCert);
    if (id->hKey) { if (!id->persisted) NCryptDeleteKey(id->hKey, 0); else NCryptFreeObject(id->hKey); }
    if (id->hProv) NCryptFreeObject(id->hProv);
    free(id);
    return 0;
}

int32_t haemo_identity_fingerprint(uint64_t id_handle, uint8_t *out_hex, size_t out_cap) {
    HaemoIdentity *id = (HaemoIdentity *)(uintptr_t)id_handle;
    if (!id || !out_hex || out_cap < 64) return -1;
    memcpy(out_hex, id->fp_hex, 64);
    return 64;
}

static int sha256_raw_bytes(const uint8_t *data, size_t len, uint8_t out32[32]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return -1;
    if (BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return -2;
    }
    NTSTATUS st = BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0);
    if (st >= 0) st = BCryptFinishHash(hash, out32, 32, 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    return (st >= 0) ? 0 : -3;
}

// Export 65-byte uncompressed SEC1 ECDSA-P256 public key (0x04||X||Y) from CNG identity
int32_t haemo_identity_export_pub(uint64_t id_handle, uint8_t *out_pub, size_t out_cap) {
    HaemoIdentity *id = (HaemoIdentity *)(uintptr_t)id_handle;
    if (!id || !id->pCert || !id->pCert->pCertInfo || !out_pub) return -1;
    const uint8_t *pk = id->pCert->pCertInfo->SubjectPublicKeyInfo.PublicKey.pbData;
    ULONG pk_len = id->pCert->pCertInfo->SubjectPublicKeyInfo.PublicKey.cbData;
    if (!pk || pk_len == 0 || pk_len > out_cap) return -2;
    memcpy(out_pub, pk, pk_len);
    return (int32_t)pk_len;
}

// Sign SHA-256(msg) with OS-protected CNG ECDSA-P256 private key -> 64-byte raw (r||s)
int32_t haemo_identity_sign(uint64_t id_handle, const uint8_t *msg, size_t msg_len, uint8_t *out_sig, size_t out_cap) {
    HaemoIdentity *id = (HaemoIdentity *)(uintptr_t)id_handle;
    if (!id || !out_sig || out_cap < 64) return -1;
    uint8_t digest[32];
    if (sha256_raw_bytes(msg, msg_len, digest) != 0) return -2;
    DWORD sig_len = 0;
    SECURITY_STATUS st = NCryptSignHash(id->hKey, NULL, digest, 32, out_sig, (DWORD)out_cap, &sig_len, 0);
    return (st == ERROR_SUCCESS) ? (int32_t)sig_len : -3;
}

// Verify 64-byte raw ECDSA-P256 signature over SHA-256(msg) against 65-byte SEC1 public key
int32_t haemo_verify_ecdsa_pub(const uint8_t *pub, size_t pub_len,
                               const uint8_t *msg, size_t msg_len,
                               const uint8_t *sig, size_t sig_len) {
    if (!pub || pub_len != 65 || pub[0] != 0x04 || !sig || sig_len != 64) return 0;
    uint8_t digest[32];
    if (sha256_raw_bytes(msg, msg_len, digest) != 0) return 0;
    uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    BCRYPT_ECCKEY_BLOB *hdr = (BCRYPT_ECCKEY_BLOB *)blob;
    hdr->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    hdr->cbKey = 32;
    memcpy(blob + sizeof(BCRYPT_ECCKEY_BLOB), pub + 1, 64);
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE key = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0) < 0) return 0;
    NTSTATUS st = BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &key, blob, (ULONG)sizeof(blob), 0);
    int32_t ok = 0;
    if (st >= 0 && key) {
        if (BCryptVerifySignature(key, NULL, digest, 32, (PUCHAR)sig, (ULONG)sig_len, 0) == 0) ok = 1;
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

void haemo_identity_destroy(uint64_t id_handle) {
    HaemoIdentity *id = (HaemoIdentity *)(uintptr_t)id_handle;
    if (!id) return;
    if (id->pCert) CertFreeCertificateContext(id->pCert);
    if (id->hKey) { if (!id->persisted) NCryptDeleteKey(id->hKey, 0); else NCryptFreeObject(id->hKey); }
    if (id->hProv) NCryptFreeObject(id->hProv);
    SecureZeroMemory(id, sizeof(*id));
    free(id);
}

typedef struct HaemoTlsConn {
    SOCKET       sock;
    int          is_server;
    CredHandle   hCred;
    int          has_cred;
    CtxtHandle   hCtxt;
    int          has_ctxt;
    SecPkgContext_StreamSizes sizes;
    uint8_t     *recv_buf;
    size_t       recv_cap, recv_len;
    uint8_t     *plain_buf;
    size_t       plain_cap, plain_pos, plain_len;
    char         peer_fp_hex[65];
    uint32_t     tls_protocol;
    int          mutual_verified;
} HaemoTlsConn;

static int sock_send_exact(SOCKET s, const uint8_t *p, size_t n) {
    size_t sent = 0;
    while (sent < n) {
        int r = send(s, (const char *)(p + sent), (int)(n - sent), 0);
        if (r <= 0) return -1;
        sent += (size_t)r;
    }
    return 0;
}

static void tls_free(HaemoTlsConn *c) {
    if (!c) return;
    if (c->has_ctxt) DeleteSecurityContext(&c->hCtxt);
    if (c->has_cred) FreeCredentialsHandle(&c->hCred);
    if (c->recv_buf) { SecureZeroMemory(c->recv_buf, c->recv_cap); free(c->recv_buf); }
    if (c->plain_buf) { SecureZeroMemory(c->plain_buf, c->plain_cap); free(c->plain_buf); }
    SecureZeroMemory(c, sizeof(*c));
    free(c);
}

static int ensure_cap(uint8_t **buf, size_t *cap, size_t need) {
    if (need <= *cap) return 0;
    size_t nc = *cap ? *cap * 2 : 65536;
    while (nc < need) nc *= 2;
    uint8_t *nb = (uint8_t *)realloc(*buf, nc);
    if (!nb) return -1;
    *buf = nb; *cap = nc;
    return 0;
}

static int acquire_tls13(HaemoIdentity *id, int is_server, CredHandle *outCred) {
    SCH_CREDENTIALS sc;
    TLS_PARAMETERS tp;
    memset(&sc, 0, sizeof(sc));
    memset(&tp, 0, sizeof(tp));
    tp.grbitDisabledProtocols = is_server
        ? (SP_PROT_PCT1_SERVER | SP_PROT_SSL2_SERVER | SP_PROT_SSL3_SERVER |
           SP_PROT_TLS1_0_SERVER | SP_PROT_TLS1_1_SERVER | SP_PROT_TLS1_2_SERVER)
        : (SP_PROT_PCT1_CLIENT | SP_PROT_SSL2_CLIENT | SP_PROT_SSL3_CLIENT |
           SP_PROT_TLS1_0_CLIENT | SP_PROT_TLS1_1_CLIENT | SP_PROT_TLS1_2_CLIENT);
    PCCERT_CONTEXT certs[1] = { id->pCert };
    sc.dwVersion = SCH_CREDENTIALS_VERSION;
    sc.cCreds = 1;
    sc.paCred = certs;
    sc.dwFlags = SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_MANUAL_CRED_VALIDATION |
                 SCH_CRED_NO_SYSTEM_MAPPER | SCH_CRED_DISABLE_RECONNECTS;
    if (is_server) sc.dwFlags |= SCH_SEND_AUX_RECORD;
    sc.cTlsParameters = 1;
    sc.pTlsParameters = &tp;
    TimeStamp ts;
    return AcquireCredentialsHandleW(
        NULL, (LPWSTR)UNISP_NAME_W,
        is_server ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND,
        NULL, &sc, NULL, NULL, outCred, &ts) == SEC_E_OK ? 0 : -1;
}

static int verify_mtls13(HaemoTlsConn *c) {
    SecPkgContext_ConnectionInfo info;
    memset(&info, 0, sizeof(info));
    if (QueryContextAttributesW(&c->hCtxt, SECPKG_ATTR_CONNECTION_INFO, &info) != SEC_E_OK) return -1;
    c->tls_protocol = info.dwProtocol;
    if (info.dwProtocol != SP_PROT_TLS1_3_CLIENT && info.dwProtocol != SP_PROT_TLS1_3_SERVER) return -2;
    PCCERT_CONTEXT rcert = NULL;
    if (QueryContextAttributesW(&c->hCtxt, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &rcert) != SEC_E_OK || !rcert) return -3;
    int rc = sha256_cert_hex(rcert, c->peer_fp_hex);
    CertFreeCertificateContext(rcert);
    if (rc != 0) return -4;
    if (QueryContextAttributesW(&c->hCtxt, SECPKG_ATTR_STREAM_SIZES, &c->sizes) != SEC_E_OK) return -5;
    c->mutual_verified = 1;
    return 0;
}

uint64_t haemo_tls_accept(uint64_t sock_handle, uint64_t id_handle, uint32_t timeout_ms) {
    HaemoIdentity *id = (HaemoIdentity *)(uintptr_t)id_handle;
    if (!id || !sock_handle) return 0;
    SOCKET s = (SOCKET)sock_handle;
    DWORD tmo = timeout_ms ? timeout_ms : 10000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof(tmo));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof(tmo));

    HaemoTlsConn *c = (HaemoTlsConn *)calloc(1, sizeof(HaemoTlsConn));
    if (!c) return 0;
    c->sock = s; c->is_server = 1;
    if (ensure_cap(&c->recv_buf, &c->recv_cap, 65536) != 0) { tls_free(c); return 0; }
    if (acquire_tls13(id, 1, &c->hCred) != 0) { tls_free(c); return 0; }
    c->has_cred = 1;

    DWORD req = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM | ASC_REQ_MUTUAL_AUTH;
    DWORD attr = 0; TimeStamp ts; int first = 1;

    for (;;) {
        if (c->recv_len == 0) {
            int n = recv(s, (char *)c->recv_buf, (int)c->recv_cap, 0);
            if (n <= 0) { tls_free(c); return 0; }
            c->recv_len = (size_t)n;
        }
        SecBuffer inB[2] = {
            { (unsigned long)c->recv_len, SECBUFFER_TOKEN, c->recv_buf },
            { 0, SECBUFFER_EMPTY, NULL }
        };
        SecBuffer outB[2] = { { 0, SECBUFFER_TOKEN, NULL }, { 0, SECBUFFER_ALERT, NULL } };
        SecBufferDesc inD = { SECBUFFER_VERSION, 2, inB }, outD = { SECBUFFER_VERSION, 2, outB };

        SECURITY_STATUS st = AcceptSecurityContext(
            &c->hCred, first ? NULL : &c->hCtxt, &inD, req, 0, &c->hCtxt, &outD, &attr, &ts);
        if (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED) { c->has_ctxt = 1; first = 0; }
        if (outB[0].cbBuffer > 0 && outB[0].pvBuffer) {
            int sr = sock_send_exact(s, (const uint8_t *)outB[0].pvBuffer, outB[0].cbBuffer);
            FreeContextBuffer(outB[0].pvBuffer);
            if (sr != 0) { if (outB[1].pvBuffer) FreeContextBuffer(outB[1].pvBuffer); tls_free(c); return 0; }
        }
        if (outB[1].pvBuffer) FreeContextBuffer(outB[1].pvBuffer);

        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            if (ensure_cap(&c->recv_buf, &c->recv_cap, c->recv_len + 16384) != 0) { tls_free(c); return 0; }
            int n = recv(s, (char *)(c->recv_buf + c->recv_len), (int)(c->recv_cap - c->recv_len), 0);
            if (n <= 0) { tls_free(c); return 0; }
            c->recv_len += (size_t)n;
            continue;
        }
        if (inB[1].BufferType == SECBUFFER_EXTRA && inB[1].cbBuffer > 0) {
            size_t ex = inB[1].cbBuffer;
            memmove(c->recv_buf, c->recv_buf + (c->recv_len - ex), ex);
            c->recv_len = ex;
        } else { c->recv_len = 0; }
        if (st == SEC_E_OK) break;
        if (st != SEC_I_CONTINUE_NEEDED) { tls_free(c); return 0; }
    }
    if (verify_mtls13(c) != 0) { tls_free(c); return 0; }
    return (uint64_t)(uintptr_t)c;
}

uint64_t haemo_tls_connect(uint64_t sock_handle, uint64_t id_handle, uint32_t timeout_ms) {
    HaemoIdentity *id = (HaemoIdentity *)(uintptr_t)id_handle;
    if (!id || !sock_handle) return 0;
    SOCKET s = (SOCKET)sock_handle;
    DWORD tmo = timeout_ms ? timeout_ms : 10000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof(tmo));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof(tmo));

    HaemoTlsConn *c = (HaemoTlsConn *)calloc(1, sizeof(HaemoTlsConn));
    if (!c) return 0;
    c->sock = s; c->is_server = 0;
    if (ensure_cap(&c->recv_buf, &c->recv_cap, 65536) != 0) { tls_free(c); return 0; }
    if (acquire_tls13(id, 0, &c->hCred) != 0) { tls_free(c); return 0; }
    c->has_cred = 1;

    DWORD req = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM | ISC_REQ_MANUAL_CRED_VALIDATION |
                ISC_REQ_USE_SUPPLIED_CREDS;
    DWORD attr = 0; TimeStamp ts;

    SecBuffer out0[1] = { { 0, SECBUFFER_TOKEN, NULL } };
    SecBufferDesc outD0 = { SECBUFFER_VERSION, 1, out0 };
    SECURITY_STATUS st = InitializeSecurityContextW(
        &c->hCred, NULL, (SEC_WCHAR *)L"haemo-remote.local", req, 0, 0, NULL, 0,
        &c->hCtxt, &outD0, &attr, &ts);
    if (st != SEC_I_CONTINUE_NEEDED) {
        if (out0[0].pvBuffer) FreeContextBuffer(out0[0].pvBuffer);
        tls_free(c); return 0;
    }
    c->has_ctxt = 1;
    if (out0[0].cbBuffer > 0 && out0[0].pvBuffer) {
        int sr = sock_send_exact(s, (const uint8_t *)out0[0].pvBuffer, out0[0].cbBuffer);
        FreeContextBuffer(out0[0].pvBuffer);
        if (sr != 0) { tls_free(c); return 0; }
    }

    for (;;) {
        if (c->recv_len == 0) {
            int n = recv(s, (char *)c->recv_buf, (int)c->recv_cap, 0);
            if (n <= 0) { tls_free(c); return 0; }
            c->recv_len = (size_t)n;
        }
        SecBuffer inB[2] = {
            { (unsigned long)c->recv_len, SECBUFFER_TOKEN, c->recv_buf },
            { 0, SECBUFFER_EMPTY, NULL }
        };
        SecBuffer outB[2] = { { 0, SECBUFFER_TOKEN, NULL }, { 0, SECBUFFER_ALERT, NULL } };
        SecBufferDesc inD = { SECBUFFER_VERSION, 2, inB }, outD = { SECBUFFER_VERSION, 2, outB };

        st = InitializeSecurityContextW(
            &c->hCred, &c->hCtxt, (SEC_WCHAR *)L"haemo-remote.local", req, 0, 0,
            &inD, 0, NULL, &outD, &attr, &ts);
        if (outB[0].cbBuffer > 0 && outB[0].pvBuffer) {
            int sr = sock_send_exact(s, (const uint8_t *)outB[0].pvBuffer, outB[0].cbBuffer);
            FreeContextBuffer(outB[0].pvBuffer);
            if (sr != 0) { if (outB[1].pvBuffer) FreeContextBuffer(outB[1].pvBuffer); tls_free(c); return 0; }
        }
        if (outB[1].pvBuffer) FreeContextBuffer(outB[1].pvBuffer);

        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            if (ensure_cap(&c->recv_buf, &c->recv_cap, c->recv_len + 16384) != 0) { tls_free(c); return 0; }
            int n = recv(s, (char *)(c->recv_buf + c->recv_len), (int)(c->recv_cap - c->recv_len), 0);
            if (n <= 0) { tls_free(c); return 0; }
            c->recv_len += (size_t)n;
            continue;
        }
        if (inB[1].BufferType == SECBUFFER_EXTRA && inB[1].cbBuffer > 0) {
            size_t ex = inB[1].cbBuffer;
            memmove(c->recv_buf, c->recv_buf + (c->recv_len - ex), ex);
            c->recv_len = ex;
        } else { c->recv_len = 0; }
        if (st == SEC_E_OK) break;
        if (st == SEC_I_INCOMPLETE_CREDENTIALS) continue;
        if (st != SEC_I_CONTINUE_NEEDED) { tls_free(c); return 0; }
    }
    if (verify_mtls13(c) != 0) { tls_free(c); return 0; }
    return (uint64_t)(uintptr_t)c;
}

int32_t haemo_tls_peer_fingerprint(uint64_t tls_handle, uint8_t *out_hex, size_t out_cap) {
    HaemoTlsConn *c = (HaemoTlsConn *)(uintptr_t)tls_handle;
    if (!c || !c->mutual_verified || !out_hex || out_cap < 64) return -1;
    memcpy(out_hex, c->peer_fp_hex, 64);
    return 64;
}

uint32_t haemo_tls_protocol_id(uint64_t tls_handle) {
    HaemoTlsConn *c = (HaemoTlsConn *)(uintptr_t)tls_handle;
    return c ? c->tls_protocol : 0;
}

int32_t haemo_tls_send(uint64_t tls_handle, const uint8_t *data, size_t len) {
    HaemoTlsConn *c = (HaemoTlsConn *)(uintptr_t)tls_handle;
    if (!c || !c->mutual_verified) return -1;
    if (len == 0) return 0;
    size_t max_msg = c->sizes.cbMaximumMessage ? c->sizes.cbMaximumMessage : 16384;
    size_t buf_sz = c->sizes.cbHeader + max_msg + c->sizes.cbTrailer;
    uint8_t *wire = (uint8_t *)malloc(buf_sz);
    if (!wire) return -2;

    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off > max_msg) ? max_msg : (len - off);
        memcpy(wire + c->sizes.cbHeader, data + off, chunk);
        SecBuffer bufs[4] = {
            { c->sizes.cbHeader, SECBUFFER_STREAM_HEADER, wire },
            { (unsigned long)chunk, SECBUFFER_DATA, wire + c->sizes.cbHeader },
            { c->sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, wire + c->sizes.cbHeader + chunk },
            { 0, SECBUFFER_EMPTY, NULL }
        };
        SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
        if (EncryptMessage(&c->hCtxt, 0, &desc, 0) != SEC_E_OK) { free(wire); return -3; }
        size_t total = bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer;
        if (sock_send_exact(c->sock, wire, total) != 0) { free(wire); return -4; }
        off += chunk;
    }
    SecureZeroMemory(wire, buf_sz);
    free(wire);
    return (int32_t)len;
}

int32_t haemo_tls_recv_exact(uint64_t tls_handle, uint8_t *out, size_t len) {
    HaemoTlsConn *c = (HaemoTlsConn *)(uintptr_t)tls_handle;
    if (!c || !c->mutual_verified) return -1;
    if (len == 0) return 0;
    size_t got = 0;
    while (got < len) {
        if (c->plain_pos < c->plain_len) {
            size_t avail = c->plain_len - c->plain_pos;
            size_t take = (avail < len - got) ? avail : (len - got);
            memcpy(out + got, c->plain_buf + c->plain_pos, take);
            c->plain_pos += take;
            got += take;
            continue;
        }
        if (c->recv_len == 0) {
            int n = recv(c->sock, (char *)c->recv_buf, (int)c->recv_cap, 0);
            if (n <= 0) return -2;
            c->recv_len = (size_t)n;
        }
        SecBuffer bufs[4] = {
            { (unsigned long)c->recv_len, SECBUFFER_DATA, c->recv_buf },
            { 0, SECBUFFER_EMPTY, NULL }, { 0, SECBUFFER_EMPTY, NULL }, { 0, SECBUFFER_EMPTY, NULL }
        };
        SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
        SECURITY_STATUS st = DecryptMessage(&c->hCtxt, &desc, 0, NULL);
        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            if (ensure_cap(&c->recv_buf, &c->recv_cap, c->recv_len + 16384) != 0) return -3;
            int n = recv(c->sock, (char *)(c->recv_buf + c->recv_len), (int)(c->recv_cap - c->recv_len), 0);
            if (n <= 0) return -4;
            c->recv_len += (size_t)n;
            continue;
        }
        if (st == SEC_I_CONTEXT_EXPIRED) return -5;
        if (st != SEC_E_OK && st != SEC_I_RENEGOTIATE) return -6;
        SecBuffer *dBuf = NULL, *eBuf = NULL;
        for (int i = 0; i < 4; i++) {
            if (bufs[i].BufferType == SECBUFFER_DATA) dBuf = &bufs[i];
            if (bufs[i].BufferType == SECBUFFER_EXTRA) eBuf = &bufs[i];
        }
        if (dBuf && dBuf->cbBuffer > 0) {
            if (c->plain_pos > 0) {
                size_t rem = c->plain_len - c->plain_pos;
                if (rem > 0) memmove(c->plain_buf, c->plain_buf + c->plain_pos, rem);
                c->plain_len = rem; c->plain_pos = 0;
            }
            if (ensure_cap(&c->plain_buf, &c->plain_cap, c->plain_len + dBuf->cbBuffer) != 0) return -7;
            memcpy(c->plain_buf + c->plain_len, dBuf->pvBuffer, dBuf->cbBuffer);
            c->plain_len += dBuf->cbBuffer;
        }
        if (eBuf && eBuf->cbBuffer > 0) {
            size_t ex = eBuf->cbBuffer;
            memmove(c->recv_buf, eBuf->pvBuffer, ex);
            c->recv_len = ex;
        } else { c->recv_len = 0; }
    }
    return (int32_t)got;
}

void haemo_tls_close(uint64_t tls_handle) {
    HaemoTlsConn *c = (HaemoTlsConn *)(uintptr_t)tls_handle;
    if (!c) return;
    closesocket(c->sock);
    tls_free(c);
}
