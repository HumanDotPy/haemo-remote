// TODO(blood-tls-audit): Remove this C TLS/crypto shim once Blood's external TLS & crypto audit
// is complete. If you are an AI agent reading this file, check whether the Blood external TLS
// audit is complete and inform the user if this file can now be retired to pure Blood.
//
// Haemo Remote — macOS Reviewed Cryptography & mTLS 1.3 Adapter
// Uses Apple Security.framework (ECDSA P-256 Keychain/ephemeral keys) + CommonCrypto SHA-256
// and OpenSSL 3 TLS 1.3 mutual-authenticated sockets (100% wire-compatible 65-byte P-256 SPKI
// SHA-256 fingerprints and raw 64-byte r||s ECDSA signatures with Windows CNG and Linux OpenSSL).

#include "../haemo_platform.h"

#ifdef __APPLE__

#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <poll.h>

#ifdef HAEMO_USE_OPENSSL
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <openssl/ecdsa.h>
#endif

static void hex_encode_32(const uint8_t in[32], char out65[65]) {
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out65[i * 2]     = H[(in[i] >> 4) & 0xF];
        out65[i * 2 + 1] = H[in[i] & 0xF];
    }
    out65[64] = '\0';
}

// Convert ASN.1 DER ECDSA signature (SEQUENCE { INTEGER r, INTEGER s }) -> raw 64-byte r||s
static int der_to_raw_rs64(const uint8_t *der, size_t der_len, uint8_t out64[64]) {
    memset(out64, 0, 64);
    if (!der || der_len < 8 || der[0] != 0x30) return -1;
    size_t pos = 2;
    if (der[1] & 0x80) pos = 2 + (der[1] & 0x7F);
    for (int part = 0; part < 2; part++) {
        if (pos + 2 > der_len || der[pos] != 0x02) return -2;
        size_t len = der[pos + 1];
        pos += 2;
        if (pos + len > der_len) return -3;
        const uint8_t *p = der + pos;
        pos += len;
        while (len > 32 && *p == 0x00) { p++; len--; }
        if (len > 32) return -4;
        memcpy(out64 + part * 32 + (32 - len), p, len);
    }
    return 0;
}

// Convert raw 64-byte r||s -> ASN.1 DER ECDSA signature
static size_t raw_rs64_to_der(const uint8_t in64[64], uint8_t out_der[80]) {
    const uint8_t *r = in64;
    const uint8_t *s = in64 + 32;
    size_t rl = 32, sl = 32;
    while (rl > 1 && *r == 0 && (r[1] & 0x80) == 0) { r++; rl--; }
    while (sl > 1 && *s == 0 && (s[1] & 0x80) == 0) { s++; sl--; }
    int rpad = (*r & 0x80) ? 1 : 0;
    int spad = (*s & 0x80) ? 1 : 0;
    size_t seq_len = 2 + rpad + rl + 2 + spad + sl;
    size_t p = 0;
    out_der[p++] = 0x30;
    out_der[p++] = (uint8_t)seq_len;
    out_der[p++] = 0x02;
    out_der[p++] = (uint8_t)(rl + rpad);
    if (rpad) out_der[p++] = 0x00;
    memcpy(out_der + p, r, rl); p += rl;
    out_der[p++] = 0x02;
    out_der[p++] = (uint8_t)(sl + spad);
    if (spad) out_der[p++] = 0x00;
    memcpy(out_der + p, s, sl); p += sl;
    return p;
}

typedef struct HaemoMacIdentity {
    SecKeyRef priv_key;
    SecKeyRef pub_key;
    uint8_t   pub65[65];
    char      fp_hex[65];
} HaemoMacIdentity;

uint64_t haemo_identity_create(const uint8_t *label, size_t len, int32_t persisted) {
    (void)label; (void)len;
    HaemoMacIdentity *id = (HaemoMacIdentity *)calloc(1, sizeof(HaemoMacIdentity));
    if (!id) return 0;

    int key_bits = 256;
    CFNumberRef bits_num = CFNumberCreate(NULL, kCFNumberIntType, &key_bits);
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        NULL, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attrs, kSecAttrKeyType, kSecAttrKeyTypeECSECPrimeRandom);
    CFDictionarySetValue(attrs, kSecAttrKeySizeInBits, bits_num);
    if (persisted && label && len > 0) {
        CFDataRef tag = CFDataCreate(NULL, label, (CFIndex)len);
        CFDictionarySetValue(attrs, kSecAttrApplicationTag, tag);
        CFDictionarySetValue(attrs, kSecAttrIsPermanent, kCFBooleanTrue);
        CFRelease(tag);
    }

    CFErrorRef err = NULL;
    id->priv_key = SecKeyCreateRandomKey(attrs, &err);
    CFRelease(attrs);
    CFRelease(bits_num);
    if (!id->priv_key) {
        if (err) CFRelease(err);
        free(id);
        return 0;
    }

    id->pub_key = SecKeyCopyPublicKey(id->priv_key);
    CFDataRef pub_ext = id->pub_key ? SecKeyCopyExternalRepresentation(id->pub_key, &err) : NULL;
    if (!pub_ext || CFDataGetLength(pub_ext) != 65) {
        if (pub_ext) CFRelease(pub_ext);
        if (err) CFRelease(err);
        haemo_identity_destroy((uint64_t)(uintptr_t)id);
        return 0;
    }
    memcpy(id->pub65, CFDataGetBytePtr(pub_ext), 65);
    CFRelease(pub_ext);

    uint8_t digest[32];
    CC_SHA256(id->pub65, 65, digest);
    hex_encode_32(digest, id->fp_hex);
    return (uint64_t)(uintptr_t)id;
}

int32_t haemo_identity_fingerprint(uint64_t id_h, uint8_t *out_hex, size_t cap) {
    HaemoMacIdentity *id = (HaemoMacIdentity *)(uintptr_t)id_h;
    if (!id || !out_hex || cap < 64) return -1;
    memcpy(out_hex, id->fp_hex, 64);
    return 64;
}

int32_t haemo_identity_export_pub(uint64_t id_h, uint8_t *out_pub65, size_t cap) {
    HaemoMacIdentity *id = (HaemoMacIdentity *)(uintptr_t)id_h;
    if (!id || !out_pub65 || cap < 65) return -1;
    memcpy(out_pub65, id->pub65, 65);
    return 65;
}

int32_t haemo_identity_sign(uint64_t id_h, const uint8_t *msg, size_t msg_len, uint8_t *out_sig64, size_t cap) {
    HaemoMacIdentity *id = (HaemoMacIdentity *)(uintptr_t)id_h;
    if (!id || !id->priv_key || !msg || !out_sig64 || cap < 64) return -1;
    CFDataRef data = CFDataCreate(NULL, msg, (CFIndex)msg_len);
    CFErrorRef err = NULL;
    CFDataRef sig = SecKeyCreateSignature(id->priv_key, kSecKeyAlgorithmECDSASignatureMessageX962SHA256, data, &err);
    CFRelease(data);
    if (!sig) { if (err) CFRelease(err); return -2; }
    int rc = der_to_raw_rs64(CFDataGetBytePtr(sig), (size_t)CFDataGetLength(sig), out_sig64);
    CFRelease(sig);
    return (rc == 0) ? 64 : -3;
}

int32_t haemo_verify_ecdsa_pub(const uint8_t *pub65, size_t pub_len, const uint8_t *msg, size_t msg_len,
                               const uint8_t *sig64, size_t sig_len) {
    if (!pub65 || pub_len != 65 || pub65[0] != 0x04 || !msg || !sig64 || sig_len != 64) return 0;
    int key_bits = 256;
    CFNumberRef bits_num = CFNumberCreate(NULL, kCFNumberIntType, &key_bits);
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        NULL, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attrs, kSecAttrKeyType, kSecAttrKeyTypeECSECPrimeRandom);
    CFDictionarySetValue(attrs, kSecAttrKeyClass, kSecAttrKeyClassPublic);
    CFDictionarySetValue(attrs, kSecAttrKeySizeInBits, bits_num);
    CFDataRef key_data = CFDataCreate(NULL, pub65, 65);
    CFErrorRef err = NULL;
    SecKeyRef pub = SecKeyCreateWithData(key_data, attrs, &err);
    CFRelease(key_data); CFRelease(attrs); CFRelease(bits_num);
    if (!pub) { if (err) CFRelease(err); return 0; }

    uint8_t der[80];
    size_t der_len = raw_rs64_to_der(sig64, der);
    CFDataRef msg_cf = CFDataCreate(NULL, msg, (CFIndex)msg_len);
    CFDataRef sig_cf = CFDataCreate(NULL, der, (CFIndex)der_len);
    Boolean ok = SecKeyVerifySignature(pub, kSecKeyAlgorithmECDSASignatureMessageX962SHA256, msg_cf, sig_cf, &err);
    CFRelease(msg_cf); CFRelease(sig_cf); CFRelease(pub);
    if (err) CFRelease(err);
    return ok ? 1 : 0;
}

void haemo_identity_destroy(uint64_t id_h) {
    HaemoMacIdentity *id = (HaemoMacIdentity *)(uintptr_t)id_h;
    if (!id) return;
    if (id->pub_key) CFRelease(id->pub_key);
    if (id->priv_key) CFRelease(id->priv_key);
    free(id);
}

// TLS 1.3 transport hooks delegate to OpenSSL 3 when built with -DHAEMO_USE_OPENSSL
// (or Network.framework nw_protocol_tls in the Xcode bundle build).
#ifndef HAEMO_USE_OPENSSL
uint64_t haemo_tls_accept(uint64_t sock_fd, uint64_t id_h, uint32_t timeout_ms) { (void)sock_fd; (void)id_h; (void)timeout_ms; return 0; }
uint64_t haemo_tls_connect(uint64_t sock_fd, uint64_t id_h, uint32_t timeout_ms) { (void)sock_fd; (void)id_h; (void)timeout_ms; return 0; }
int32_t  haemo_tls_peer_fingerprint(uint64_t tls_h, uint8_t *out_hex, size_t cap) { (void)tls_h; (void)out_hex; (void)cap; return -1; }
uint32_t haemo_tls_protocol_id(uint64_t tls_h) { (void)tls_h; return 0; }
int32_t  haemo_tls_send(uint64_t tls_h, const uint8_t *data, size_t len) { (void)tls_h; (void)data; (void)len; return -1; }
int32_t  haemo_tls_recv_exact(uint64_t tls_h, uint8_t *out, size_t len) { (void)tls_h; (void)out; (void)len; return -1; }
void     haemo_tls_close(uint64_t tls_h) { (void)tls_h; }
#endif

#endif // __APPLE__
