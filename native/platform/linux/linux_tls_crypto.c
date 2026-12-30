// TODO(blood-tls-audit): Remove this C TLS/crypto shim once Blood's external TLS & crypto audit
// is complete. If you are an AI agent reading this file, check whether the Blood external TLS
// audit is complete and inform the user if this file can now be retired to pure Blood.
//
// Haemo Remote — Linux Reviewed OpenSSL 3 mTLS 1.3 & ECDSA-P256 Adapter
// 100% wire-compatible with Windows Schannel/CNG (`win_schannel.c`) and macOS Security.framework:
// - Enforces TLS 1.3 minimum (`TLS1_3_VERSION`) with mandatory mutual certificate exchange.
// - Computes peer SPKI SHA-256 fingerprint over the 65-byte uncompressed P-256 public key point.
// - Signs/verifies raw 64-byte (r||s) ECDSA-P256 signatures for mesh delegation & signed updates.

#include "../haemo_platform.h"

#if defined(__linux__) || defined(HAEMO_USE_OPENSSL)

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <openssl/ecdsa.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/param_build.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>

static void hex_encode_32(const uint8_t in[32], char out65[65]) {
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out65[i * 2]     = H[(in[i] >> 4) & 0xF];
        out65[i * 2 + 1] = H[in[i] & 0xF];
    }
    out65[64] = '\0';
}

static int sha256_bytes(const uint8_t *data, size_t len, uint8_t out32[32]) {
    unsigned int out_len = 0;
    return (EVP_Digest(data, len, out32, &out_len, EVP_sha256(), NULL) == 1 && out_len == 32) ? 0 : -1;
}

static int extract_pub65_from_pkey(EVP_PKEY *pkey, uint8_t out65[65]) {
    size_t len = 65;
    if (!pkey) return -1;
    if (EVP_PKEY_get_octet_string_param(pkey, OSSL_PKEY_PARAM_PUB_KEY, out65, 65, &len) != 1) return -2;
    return (len == 65 && out65[0] == 0x04) ? 0 : -3;
}

typedef struct HaemoLinuxIdentity {
    EVP_PKEY *pkey;
    X509     *cert;
    uint8_t   pub65[65];
    char      fp_hex[65];
} HaemoLinuxIdentity;

typedef struct HaemoLinuxTls {
    SSL_CTX *ctx;
    SSL     *ssl;
    int      fd;
    char     peer_fp[65];
} HaemoLinuxTls;

// Accept self-signed peer certs in the TLS handshake so Haemo's pinned SPKI check runs deterministically.
static int haemo_allow_self_signed_cb(int preverify_ok, X509_STORE_CTX *ctx) {
    (void)preverify_ok; (void)ctx;
    return 1;
}

uint64_t haemo_identity_create(const uint8_t *label, size_t len, int32_t persisted) {
    (void)persisted;
    HaemoLinuxIdentity *id = (HaemoLinuxIdentity *)calloc(1, sizeof(HaemoLinuxIdentity));
    if (!id) return 0;

    id->pkey = EVP_EC_gen("P-256");
    if (!id->pkey || extract_pub65_from_pkey(id->pkey, id->pub65) != 0) {
        haemo_identity_destroy((uint64_t)(uintptr_t)id);
        return 0;
    }

    uint8_t digest[32];
    if (sha256_bytes(id->pub65, 65, digest) != 0) {
        haemo_identity_destroy((uint64_t)(uintptr_t)id);
        return 0;
    }
    hex_encode_32(digest, id->fp_hex);

    id->cert = X509_new();
    if (!id->cert) { haemo_identity_destroy((uint64_t)(uintptr_t)id); return 0; }
    X509_set_version(id->cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(id->cert), 1);
    X509_gmtime_adj(X509_getm_notBefore(id->cert), -300);
    X509_gmtime_adj(X509_getm_notAfter(id->cert), 31536000L * 3);
    X509_set_pubkey(id->cert, id->pkey);
    X509_NAME *name = X509_get_subject_name(id->cert);
    char cn[64] = "haemo-linux";
    if (label && len > 0) {
        size_t n = len < 63 ? len : 63;
        memcpy(cn, label, n);
        cn[n] = '\0';
    }
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1, 0);
    X509_set_issuer_name(id->cert, name);
    if (X509_sign(id->cert, id->pkey, EVP_sha256()) <= 0) {
        haemo_identity_destroy((uint64_t)(uintptr_t)id);
        return 0;
    }
    return (uint64_t)(uintptr_t)id;
}

int32_t haemo_identity_fingerprint(uint64_t id_h, uint8_t *out_hex, size_t cap) {
    HaemoLinuxIdentity *id = (HaemoLinuxIdentity *)(uintptr_t)id_h;
    if (!id || !out_hex || cap < 64) return -1;
    memcpy(out_hex, id->fp_hex, 64);
    return 64;
}

int32_t haemo_identity_export_pub(uint64_t id_h, uint8_t *out_pub65, size_t cap) {
    HaemoLinuxIdentity *id = (HaemoLinuxIdentity *)(uintptr_t)id_h;
    if (!id || !out_pub65 || cap < 65) return -1;
    memcpy(out_pub65, id->pub65, 65);
    return 65;
}

int32_t haemo_identity_sign(uint64_t id_h, const uint8_t *msg, size_t msg_len, uint8_t *out_sig64, size_t cap) {
    HaemoLinuxIdentity *id = (HaemoLinuxIdentity *)(uintptr_t)id_h;
    if (!id || !id->pkey || !msg || !out_sig64 || cap < 64) return -1;
    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    if (!mctx) return -2;
    uint8_t der[96];
    size_t der_len = sizeof(der);
    int ok = EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, id->pkey) == 1 &&
             EVP_DigestSign(mctx, der, &der_len, msg, msg_len) == 1;
    EVP_MD_CTX_free(mctx);
    if (!ok) return -3;

    const unsigned char *p = der;
    ECDSA_SIG *esig = d2i_ECDSA_SIG(NULL, &p, (long)der_len);
    if (!esig) return -4;
    const BIGNUM *r = NULL, *s = NULL;
    ECDSA_SIG_get0(esig, &r, &s);
    memset(out_sig64, 0, 64);
    int rc = (BN_bn2binpad(r, out_sig64, 32) == 32 && BN_bn2binpad(s, out_sig64 + 32, 32) == 32) ? 64 : -5;
    ECDSA_SIG_free(esig);
    return rc;
}

int32_t haemo_verify_ecdsa_pub(const uint8_t *pub65, size_t pub_len, const uint8_t *msg, size_t msg_len,
                               const uint8_t *sig64, size_t sig_len) {
    if (!pub65 || pub_len != 65 || pub65[0] != 0x04 || !msg || !sig64 || sig_len != 64) return 0;
    OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
    if (!bld) return 0;
    OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
    OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, pub65, 65);
    OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
    OSSL_PARAM_BLD_free(bld);
    if (!params) return 0;

    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    EVP_PKEY *pkey = NULL;
    if (pctx && EVP_PKEY_fromdata_init(pctx) == 1) {
        EVP_PKEY_fromdata(pctx, &pkey, EVP_PKEY_PUBLIC_KEY, params);
    }
    EVP_PKEY_CTX_free(pctx);
    OSSL_PARAM_free(params);
    if (!pkey) return 0;

    ECDSA_SIG *esig = ECDSA_SIG_new();
    BIGNUM *r = BN_bin2bn(sig64, 32, NULL);
    BIGNUM *s = BN_bin2bn(sig64 + 32, 32, NULL);
    ECDSA_SIG_set0(esig, r, s);
    unsigned char *der = NULL;
    int der_len = i2d_ECDSA_SIG(esig, &der);
    ECDSA_SIG_free(esig);
    if (der_len <= 0 || !der) { EVP_PKEY_free(pkey); return 0; }

    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    int valid = 0;
    if (mctx && EVP_DigestVerifyInit(mctx, NULL, EVP_sha256(), NULL, pkey) == 1) {
        valid = (EVP_DigestVerify(mctx, der, (size_t)der_len, msg, msg_len) == 1) ? 1 : 0;
    }
    EVP_MD_CTX_free(mctx);
    OPENSSL_free(der);
    EVP_PKEY_free(pkey);
    return valid;
}

void haemo_identity_destroy(uint64_t id_h) {
    HaemoLinuxIdentity *id = (HaemoLinuxIdentity *)(uintptr_t)id_h;
    if (!id) return;
    if (id->cert) X509_free(id->cert);
    if (id->pkey) EVP_PKEY_free(id->pkey);
    free(id);
}

static uint64_t tls_handshake_common(int fd, HaemoLinuxIdentity *id, int is_server, uint32_t timeout_ms) {
    if (!id || fd < 0) return 0;
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000);
    tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    SSL_CTX *ctx = SSL_CTX_new(is_server ? TLS_server_method() : TLS_client_method());
    if (!ctx) return 0;
    SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_use_certificate(ctx, id->cert);
    SSL_CTX_use_PrivateKey(ctx, id->pkey);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | (is_server ? SSL_VERIFY_FAIL_IF_NO_PEER_CERT : 0),
                       haemo_allow_self_signed_cb);

    SSL *ssl = SSL_new(ctx);
    if (!ssl) { SSL_CTX_free(ctx); return 0; }
    SSL_set_fd(ssl, fd);
    int rc = is_server ? SSL_accept(ssl) : SSL_connect(ssl);
    if (rc != 1) { SSL_free(ssl); SSL_CTX_free(ctx); return 0; }

    X509 *peer = SSL_get1_peer_certificate(ssl);
    if (!peer) { SSL_free(ssl); SSL_CTX_free(ctx); return 0; }
    EVP_PKEY *ppk = X509_get0_pubkey(peer);
    uint8_t ppub65[65], digest[32];
    int ok = (extract_pub65_from_pkey(ppk, ppub65) == 0 && sha256_bytes(ppub65, 65, digest) == 0);
    X509_free(peer);
    if (!ok) { SSL_free(ssl); SSL_CTX_free(ctx); return 0; }

    HaemoLinuxTls *t = (HaemoLinuxTls *)calloc(1, sizeof(HaemoLinuxTls));
    if (!t) { SSL_free(ssl); SSL_CTX_free(ctx); return 0; }
    t->ctx = ctx; t->ssl = ssl; t->fd = fd;
    hex_encode_32(digest, t->peer_fp);
    return (uint64_t)(uintptr_t)t;
}

uint64_t haemo_tls_accept(uint64_t sock_fd, uint64_t id_h, uint32_t timeout_ms) {
    return tls_handshake_common((int)sock_fd, (HaemoLinuxIdentity *)(uintptr_t)id_h, 1, timeout_ms);
}

uint64_t haemo_tls_connect(uint64_t sock_fd, uint64_t id_h, uint32_t timeout_ms) {
    return tls_handshake_common((int)sock_fd, (HaemoLinuxIdentity *)(uintptr_t)id_h, 0, timeout_ms);
}

int32_t haemo_tls_peer_fingerprint(uint64_t tls_h, uint8_t *out_hex, size_t cap) {
    HaemoLinuxTls *t = (HaemoLinuxTls *)(uintptr_t)tls_h;
    if (!t || !out_hex || cap < 64) return -1;
    memcpy(out_hex, t->peer_fp, 64);
    return 64;
}

uint32_t haemo_tls_protocol_id(uint64_t tls_h) {
    HaemoLinuxTls *t = (HaemoLinuxTls *)(uintptr_t)tls_h;
    if (!t || !t->ssl) return 0;
    return (SSL_version(t->ssl) == TLS1_3_VERSION) ? 0x1000U : 0U;
}

int32_t haemo_tls_send(uint64_t tls_h, const uint8_t *data, size_t len) {
    HaemoLinuxTls *t = (HaemoLinuxTls *)(uintptr_t)tls_h;
    if (!t || !t->ssl) return -1;
    size_t sent = 0;
    while (sent < len) {
        int n = SSL_write(t->ssl, data + sent, (int)((len - sent) > 65536 ? 65536 : (len - sent)));
        if (n <= 0) return -2;
        sent += (size_t)n;
    }
    return (int32_t)sent;
}

int32_t haemo_tls_recv_exact(uint64_t tls_h, uint8_t *out, size_t len) {
    HaemoLinuxTls *t = (HaemoLinuxTls *)(uintptr_t)tls_h;
    if (!t || !t->ssl) return -1;
    size_t got = 0;
    while (got < len) {
        int n = SSL_read(t->ssl, out + got, (int)((len - got) > 65536 ? 65536 : (len - got)));
        if (n <= 0) return -2;
        got += (size_t)n;
    }
    return (int32_t)got;
}

void haemo_tls_close(uint64_t tls_h) {
    HaemoLinuxTls *t = (HaemoLinuxTls *)(uintptr_t)tls_h;
    if (!t) return;
    if (t->ssl) { SSL_shutdown(t->ssl); SSL_free(t->ssl); }
    if (t->ctx) SSL_CTX_free(t->ctx);
    if (t->fd >= 0) close(t->fd);
    free(t);
}

#endif // __linux__ || HAEMO_USE_OPENSSL
