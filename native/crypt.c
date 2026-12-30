// The cryptography: AWS-LC, and the Argon2 of its authors. Both come as the libraries that package.blood names by their
// SHA-256. Nothing is computed here, and nothing is kept between two calls. src/awslc.blood is the only caller.
#include "bd.h"
#include <argon2.h>
#include <openssl/aead.h>
#include <openssl/curve25519.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hkdf.h>
#include <openssl/hmac.h>
#include <openssl/mem.h>
#include <openssl/sha.h>
#include <string.h>

enum { KEY = 32, NONCE = 12, TAG = 16, SIGNATURE = 64 };

// An empty slice of Blood may have any address, also none.
static const uint8_t *at(const uint8_t *p, size_t len) { return len ? p : (const uint8_t *)""; }

// AWS-LC keeps a list of errors for each thread, which nobody here reads.
static int32_t done(int ok, uint8_t *out, size_t len) {
    ERR_clear_error();
    if (!ok && len) OPENSSL_cleanse(out, len);
    return ok != 0;
}

int32_t bd_sha256(const uint8_t *data, size_t len, uint8_t *out, size_t out_len) {
    return done(out_len == SHA256_DIGEST_LENGTH && SHA256(at(data, len), len, out), out, out_len);
}

int32_t bd_hmac(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, uint8_t *out, size_t out_len) {
    unsigned n = 0;
    return done(out_len == SHA256_DIGEST_LENGTH && HMAC(EVP_sha256(), at(key, key_len), key_len, at(data, len), len, out, &n) && n == out_len, out, out_len);
}

int32_t bd_hkdf(const uint8_t *key, size_t key_len, const uint8_t *info, size_t info_len, uint8_t *out, size_t out_len) {
    return done(HKDF_expand(out, out_len, EVP_sha256(), at(key, key_len), key_len, at(info, info_len), info_len) == 1, out, out_len);
}

int32_t bd_x25519_public(const uint8_t *secret, size_t len, uint8_t *out, size_t out_len) {
    int ok = len == KEY && out_len == KEY;
    if (ok) X25519_public_from_private(out, secret);
    return done(ok, out, out_len);
}

int32_t bd_x25519(const uint8_t *secret, size_t len, const uint8_t *peer, size_t peer_len, uint8_t *out, size_t out_len) {
    return done(len == KEY && peer_len == KEY && out_len == KEY && X25519(out, secret, peer) == 1, out, out_len);
}

int32_t bd_ed25519_public(const uint8_t *seed, size_t len, uint8_t *out, size_t out_len) {
    int ok = len == KEY && out_len == KEY;
    uint8_t whole[ED25519_PRIVATE_KEY_LEN];
    if (ok) ED25519_keypair_from_seed(out, whole, seed);
    OPENSSL_cleanse(whole, sizeof whole);
    return done(ok, out, out_len);
}

int32_t bd_ed25519_sign(const uint8_t *seed, size_t seed_len, const uint8_t *data, size_t len, uint8_t *out, size_t out_len) {
    int ok = seed_len == KEY && out_len == SIGNATURE;
    uint8_t whole[ED25519_PRIVATE_KEY_LEN], public[ED25519_PUBLIC_KEY_LEN];
    if (ok) {
        ED25519_keypair_from_seed(public, whole, seed);
        ok = ED25519_sign(out, at(data, len), len, whole) == 1;
    }
    OPENSSL_cleanse(whole, sizeof whole);
    return done(ok, out, out_len);
}

// The points of small order, without the sign: anyone can sign for one of these, without any secret. AWS-LC follows
// RFC 8032, which lets them through.
static int is_anyones(const uint8_t *public) {
    static const uint8_t those[][KEY] = {
        {0},
        {1},
        {0x26, 0xe8, 0x95, 0x8f, 0xc2, 0xb2, 0x27, 0xb0, 0x45, 0xc3, 0xf4, 0x89, 0xf2, 0xef, 0x98, 0xf0,
         0xd5, 0xdf, 0xac, 0x05, 0xd3, 0xc6, 0x33, 0x39, 0xb1, 0x38, 0x02, 0x88, 0x6d, 0x53, 0xfc, 0x05},
        {0xc7, 0x17, 0x6a, 0x70, 0x3d, 0x4d, 0xd8, 0x4f, 0xba, 0x3c, 0x0b, 0x76, 0x0d, 0x10, 0x67, 0x0f,
         0x2a, 0x20, 0x53, 0xfa, 0x2c, 0x39, 0xcc, 0xc6, 0x4e, 0xc7, 0xfd, 0x77, 0x92, 0xac, 0x03, 0x7a},
        {0xec, [1 ... 30] = 0xff, 0x7f},
        {0xed, [1 ... 30] = 0xff, 0x7f},
        {0xee, [1 ... 30] = 0xff, 0x7f},
    };
    uint8_t p[KEY];
    memcpy(p, public, KEY);
    p[KEY - 1] &= 0x7f;
    for (size_t i = 0; i < sizeof those / sizeof *those; i++)
        if (!memcmp(p, those[i], KEY)) return 1;
    return 0;
}

int32_t bd_ed25519_verify(const uint8_t *public, size_t public_len, const uint8_t *data, size_t len, const uint8_t *signature, size_t signature_len) {
    return done(public_len == KEY && signature_len == SIGNATURE && !is_anyones(public) && ED25519_verify(at(data, len), len, signature, public) == 1, NULL, 0);
}

int32_t bd_argon2id(const uint8_t *password, size_t len, const uint8_t *salt, size_t salt_len, uint32_t mem_kib, uint32_t iterations, uint8_t *out, size_t out_len) {
    return done(argon2id_hash_raw(iterations, mem_kib, 1, at(password, len), len, salt, salt_len, out, out_len) == ARGON2_OK, out, out_len);
}

int32_t bd_seal(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *open, size_t open_len, const uint8_t *data, size_t len, uint8_t *out, size_t out_len) {
    EVP_AEAD_CTX c;
    EVP_AEAD_CTX_zero(&c);
    size_t n = 0;
    int ok = key_len == KEY && nonce_len == NONCE && out_len >= TAG && out_len - TAG == len && EVP_AEAD_CTX_init(&c, EVP_aead_aes_256_gcm(), key, KEY, TAG, NULL) &&
             EVP_AEAD_CTX_seal(&c, out, &n, out_len, nonce, NONCE, at(data, len), len, at(open, open_len), open_len) && n == out_len;
    EVP_AEAD_CTX_cleanup(&c);
    return done(ok, out, out_len);
}

int32_t bd_open(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *open, size_t open_len, const uint8_t *sealed, size_t len, uint8_t *out, size_t out_len) {
    EVP_AEAD_CTX c;
    EVP_AEAD_CTX_zero(&c);
    uint8_t none;
    int ok = key_len == KEY && nonce_len == NONCE && len >= TAG && len - TAG == out_len && EVP_AEAD_CTX_init(&c, EVP_aead_aes_256_gcm(), key, KEY, TAG, NULL) &&
             EVP_AEAD_CTX_open_gather(&c, out_len ? out : &none, nonce, NONCE, at(sealed, out_len), out_len, sealed + out_len, TAG, at(open, open_len), open_len);
    EVP_AEAD_CTX_cleanup(&c);
    return done(ok, out, out_len);
}

int32_t bd_same(const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len) {
    return a_len == b_len && !CRYPTO_memcmp(at(a, a_len), at(b, b_len), a_len);
}
