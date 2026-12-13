/*
 * M5Stack QuickJS OS — Native Cryptography Module (`crypto`)
 *
 * Exposes hardware RNG + ESP-IDF mbedtls primitives to JS:
 *   crypto.randomBytes(len)                     -> Uint8Array
 *   crypto.randomUUID()                         -> RFC 4122 v4 UUID string
 *   crypto.sha256(data, fmt?)                   -> hex | bytes | base64
 *   crypto.sha1(data, fmt?)                     -> hex | bytes | base64
 *   crypto.hmacSha256(key, data, fmt?)          -> hex | bytes | base64
 *   crypto.base64Encode(data, urlSafe?)         -> string
 *   crypto.base64Decode(str, asText?)           -> Uint8Array | string
 *   crypto.aesEncrypt(key, iv, plain)           -> Uint8Array (cipher + 16B GCM tag)
 *   crypto.aesDecrypt(key, iv, buf, asText?)    -> Uint8Array | string
 *   crypto.totp(secretB32, epoch?, digits?, step?) -> zero-padded string
 */

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/base64.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/sha1.h"
#include "mbedtls/sha256.h"

#include "js_crypto.h"

static const char *TAG = "js-crypto";

typedef struct {
    const uint8_t *ptr;
    size_t len;
    const char *str;
    JSValue ab;
} js_bytes_t;

static void free_input_bytes(JSContext *ctx, js_bytes_t *b)
{
    if (b->str) {
        JS_FreeCString(ctx, b->str);
        b->str = NULL;
    }
    if (!JS_IsUndefined(b->ab)) {
        JS_FreeValue(ctx, b->ab);
        b->ab = JS_UNDEFINED;
    }
    b->ptr = NULL;
    b->len = 0;
}

static int get_input_bytes(JSContext *ctx, JSValueConst val, js_bytes_t *out)
{
    out->ptr = NULL;
    out->len = 0;
    out->str = NULL;
    out->ab = JS_UNDEFINED;

    if (JS_IsString(val)) {
        size_t slen = 0;
        const char *s = JS_ToCStringLen(ctx, &slen, val);
        if (!s) return -1;
        out->ptr = (const uint8_t *)s;
        out->len = slen;
        out->str = s;
        return 0;
    }

    size_t blen = 0;
    uint8_t *buf = JS_GetArrayBuffer(ctx, &blen, val);
    if (buf) {
        out->ptr = buf;
        out->len = blen;
        return 0;
    }
    JS_FreeValue(ctx, JS_GetException(ctx));

    size_t off = 0, byte_len = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, val, &off, &byte_len, &bpe);
    if (!JS_IsException(ab)) {
        size_t ab_total = 0;
        uint8_t *ab_ptr = JS_GetArrayBuffer(ctx, &ab_total, ab);
        if (ab_ptr && off + byte_len <= ab_total) {
            out->ab = ab;
            out->ptr = ab_ptr + off;
            out->len = byte_len;
            return 0;
        }
        JS_FreeValue(ctx, ab);
    } else {
        JS_FreeValue(ctx, JS_GetException(ctx));
    }

    JS_ThrowTypeError(ctx, "expected string, ArrayBuffer, or TypedArray");
    return -1;
}

static JSValue new_u8_array(JSContext *ctx, const uint8_t *data, size_t len)
{
    JSValue ab = JS_NewArrayBufferCopy(ctx, data, len);
    if (JS_IsException(ab)) return JS_EXCEPTION;

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue ctor = JS_GetPropertyStr(ctx, global, "Uint8Array");
    JS_FreeValue(ctx, global);
    if (!JS_IsFunction(ctx, ctor)) {
        JS_FreeValue(ctx, ctor);
        return ab;
    }
    JSValue arr = JS_CallConstructor(ctx, ctor, 1, &ab);
    JS_FreeValue(ctx, ctor);
    JS_FreeValue(ctx, ab);
    return arr;
}

static uint8_t *crypto_alloc(size_t n)
{
    size_t sz = n ? n : 1;
    uint8_t *p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_malloc(sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p;
}

static JSValue format_digest(JSContext *ctx, const uint8_t *dig, size_t len, const char *fmt)
{
    if (!fmt || strcmp(fmt, "hex") == 0) {
        char hex[129];
        static const char H[] = "0123456789abcdef";
        for (size_t i = 0; i < len && i < 64; i++) {
            hex[i * 2] = H[(dig[i] >> 4) & 0xF];
            hex[i * 2 + 1] = H[dig[i] & 0xF];
        }
        hex[len * 2] = '\0';
        return JS_NewString(ctx, hex);
    }
    if (strcmp(fmt, "bytes") == 0) {
        return new_u8_array(ctx, dig, len);
    }
    if (strcmp(fmt, "base64") == 0) {
        char b64[128];
        size_t olen = 0;
        if (mbedtls_base64_encode((unsigned char *)b64, sizeof(b64), &olen, dig, len) != 0) {
            return JS_ThrowInternalError(ctx, "base64 encode failed");
        }
        return JS_NewStringLen(ctx, b64, olen);
    }
    return JS_ThrowTypeError(ctx, "fmt must be 'hex', 'bytes', or 'base64'");
}

static JSValue js_crypto_random_bytes(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t len = 0;
    if (argc < 1 || JS_ToInt32(ctx, &len, argv[0]) != 0 || len < 0 || len > 65536) {
        return JS_ThrowRangeError(ctx, "randomBytes(len): len must be 0..65536");
    }
    uint8_t *buf = crypto_alloc((size_t)len);
    if (!buf) return JS_ThrowOutOfMemory(ctx);
    if (len > 0) esp_fill_random(buf, (size_t)len);
    JSValue out = new_u8_array(ctx, buf, (size_t)len);
    heap_caps_free(buf);
    return out;
}

static JSValue js_crypto_random_uuid(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    uint8_t b[16];
    esp_fill_random(b, sizeof(b));
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80);
    char uuid[37];
    snprintf(uuid, sizeof(uuid),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return JS_NewString(ctx, uuid);
}

static JSValue js_crypto_random_float(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    (void)this_val;
    uint64_t r = 0;
    esp_fill_random(&r, sizeof(r));
    double u = (double)(r >> 11) * (1.0 / 9007199254740992.0); /* [0.0, 1.0) */
    if (argc == 0) return JS_NewFloat64(ctx, u);

    double a = 0.0, b = 1.0;
    if (argc == 1) {
        if (JS_ToFloat64(ctx, &b, argv[0]) != 0) return JS_EXCEPTION;
        return JS_NewFloat64(ctx, u * b);
    }
    if (JS_ToFloat64(ctx, &a, argv[0]) != 0) return JS_EXCEPTION;
    if (JS_ToFloat64(ctx, &b, argv[1]) != 0) return JS_EXCEPTION;
    return JS_NewFloat64(ctx, a + u * (b - a));
}

static JSValue js_crypto_random_int(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "randomInt(min, max?)");
    int32_t lo = 0, hi = 0;
    if (argc == 1) {
        if (JS_ToInt32(ctx, &hi, argv[0]) != 0 || hi <= 0) {
            return JS_ThrowRangeError(ctx, "randomInt(max): max must be > 0");
        }
        hi--;
    } else {
        if (JS_ToInt32(ctx, &lo, argv[0]) != 0 || JS_ToInt32(ctx, &hi, argv[1]) != 0 || hi < lo) {
            return JS_ThrowRangeError(ctx, "randomInt(min, max): require min <= max");
        }
    }
    uint64_t span = (uint64_t)((int64_t)hi - (int64_t)lo) + 1ULL;
    uint32_t limit = (uint32_t)(0x100000000ULL - (0x100000000ULL % span));
    uint32_t r = 0;
    do {
        esp_fill_random(&r, sizeof(r));
    } while (r >= limit && span <= 0xFFFFFFFFULL);
    return JS_NewInt32(ctx, (int32_t)((int64_t)lo + (int64_t)(r % span)));
}

static JSValue hash_common(JSContext *ctx, int argc, JSValueConst *argv, int is_sha1)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "expected data argument");
    js_bytes_t in;
    if (get_input_bytes(ctx, argv[0], &in) != 0) return JS_EXCEPTION;

    const char *fmt = NULL;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        fmt = JS_ToCString(ctx, argv[1]);
        if (!fmt) { free_input_bytes(ctx, &in); return JS_EXCEPTION; }
    }

    uint8_t dig[32];
    size_t dlen = is_sha1 ? 20 : 32;
    int rc = is_sha1
        ? mbedtls_sha1(in.ptr, in.len, dig)
        : mbedtls_sha256(in.ptr, in.len, dig, 0);
    free_input_bytes(ctx, &in);
    if (rc != 0) {
        if (fmt) JS_FreeCString(ctx, fmt);
        return JS_ThrowInternalError(ctx, "hash failed");
    }
    JSValue res = format_digest(ctx, dig, dlen, fmt);
    if (fmt) JS_FreeCString(ctx, fmt);
    return res;
}

static JSValue js_crypto_sha256(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    (void)this_val;
    return hash_common(ctx, argc, argv, 0);
}

static JSValue js_crypto_sha1(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)this_val;
    return hash_common(ctx, argc, argv, 1);
}

static JSValue js_crypto_hmac_sha256(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 2) return JS_ThrowTypeError(ctx, "hmacSha256(key, data, fmt?)");

    js_bytes_t key, msg;
    if (get_input_bytes(ctx, argv[0], &key) != 0) return JS_EXCEPTION;
    if (get_input_bytes(ctx, argv[1], &msg) != 0) {
        free_input_bytes(ctx, &key);
        return JS_EXCEPTION;
    }
    const char *fmt = NULL;
    if (argc >= 3 && !JS_IsUndefined(argv[2])) {
        fmt = JS_ToCString(ctx, argv[2]);
        if (!fmt) {
            free_input_bytes(ctx, &key);
            free_input_bytes(ctx, &msg);
            return JS_EXCEPTION;
        }
    }

    uint8_t dig[32];
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    int rc = mbedtls_md_hmac(info, key.ptr, key.len, msg.ptr, msg.len, dig);
    free_input_bytes(ctx, &key);
    free_input_bytes(ctx, &msg);
    if (rc != 0) {
        if (fmt) JS_FreeCString(ctx, fmt);
        return JS_ThrowInternalError(ctx, "hmac failed");
    }
    JSValue res = format_digest(ctx, dig, 32, fmt);
    if (fmt) JS_FreeCString(ctx, fmt);
    return res;
}

static JSValue js_crypto_base64_encode(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "base64Encode(data, urlSafe?)");
    js_bytes_t in;
    if (get_input_bytes(ctx, argv[0], &in) != 0) return JS_EXCEPTION;
    int url_safe = (argc >= 2) ? JS_ToBool(ctx, argv[1]) : 0;

    size_t max_len = ((in.len + 2) / 3) * 4 + 4;
    unsigned char *out = crypto_alloc(max_len);
    if (!out) { free_input_bytes(ctx, &in); return JS_ThrowOutOfMemory(ctx); }

    size_t olen = 0;
    int rc = mbedtls_base64_encode(out, max_len, &olen, in.ptr, in.len);
    free_input_bytes(ctx, &in);
    if (rc != 0) {
        heap_caps_free(out);
        return JS_ThrowInternalError(ctx, "base64 encode failed");
    }
    if (url_safe) {
        for (size_t i = 0; i < olen; i++) {
            if (out[i] == '+') out[i] = '-';
            else if (out[i] == '/') out[i] = '_';
        }
        while (olen > 0 && out[olen - 1] == '=') olen--;
    }
    JSValue s = JS_NewStringLen(ctx, (const char *)out, olen);
    heap_caps_free(out);
    return s;
}

static JSValue js_crypto_base64_decode(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "base64Decode(str, asText?)");
    size_t slen = 0;
    const char *s = JS_ToCStringLen(ctx, &slen, argv[0]);
    if (!s) return JS_EXCEPTION;
    int as_text = (argc >= 2) ? JS_ToBool(ctx, argv[1]) : 0;

    size_t pad_mod = slen % 4;
    size_t pad = (pad_mod == 0) ? 0 : (4 - pad_mod);
    char *norm = (char *)crypto_alloc(slen + pad + 1);
    if (!norm) { JS_FreeCString(ctx, s); return JS_ThrowOutOfMemory(ctx); }
    for (size_t i = 0; i < slen; i++) {
        char c = s[i];
        norm[i] = (c == '-') ? '+' : (c == '_') ? '/' : c;
    }
    for (size_t i = 0; i < pad; i++) norm[slen + i] = '=';
    norm[slen + pad] = '\0';
    JS_FreeCString(ctx, s);

    size_t total = slen + pad;
    uint8_t *out = crypto_alloc(total + 1);
    if (!out) { heap_caps_free(norm); return JS_ThrowOutOfMemory(ctx); }

    size_t olen = 0;
    int rc = mbedtls_base64_decode(out, total, &olen, (const unsigned char *)norm, total);
    heap_caps_free(norm);
    if (rc != 0) {
        heap_caps_free(out);
        return JS_ThrowSyntaxError(ctx, "invalid base64 input");
    }
    JSValue res = as_text
        ? JS_NewStringLen(ctx, (const char *)out, olen)
        : new_u8_array(ctx, out, olen);
    heap_caps_free(out);
    return res;
}

static JSValue js_crypto_aes_encrypt(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 3) return JS_ThrowTypeError(ctx, "aesEncrypt(key, iv, plaintext)");
    js_bytes_t key, iv, plain;
    if (get_input_bytes(ctx, argv[0], &key) != 0) return JS_EXCEPTION;
    if (get_input_bytes(ctx, argv[1], &iv) != 0) {
        free_input_bytes(ctx, &key); return JS_EXCEPTION;
    }
    if (get_input_bytes(ctx, argv[2], &plain) != 0) {
        free_input_bytes(ctx, &key); free_input_bytes(ctx, &iv); return JS_EXCEPTION;
    }

    if ((key.len != 16 && key.len != 24 && key.len != 32) || iv.len == 0) {
        free_input_bytes(ctx, &key); free_input_bytes(ctx, &iv); free_input_bytes(ctx, &plain);
        return JS_ThrowRangeError(ctx, "key must be 16/24/32 bytes and iv non-empty");
    }

    size_t plen = plain.len;
    uint8_t *out = crypto_alloc(plen + 16);
    if (!out) {
        free_input_bytes(ctx, &key); free_input_bytes(ctx, &iv); free_input_bytes(ctx, &plain);
        return JS_ThrowOutOfMemory(ctx);
    }

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key.ptr, (unsigned)(key.len * 8));
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, plen,
                                       iv.ptr, iv.len, NULL, 0,
                                       plain.ptr, out, 16, out + plen);
    }
    mbedtls_gcm_free(&gcm);
    free_input_bytes(ctx, &key);
    free_input_bytes(ctx, &iv);
    free_input_bytes(ctx, &plain);

    if (rc != 0) {
        heap_caps_free(out);
        return JS_ThrowInternalError(ctx, "AES-GCM encrypt failed");
    }
    JSValue res = new_u8_array(ctx, out, plen + 16);
    heap_caps_free(out);
    return res;
}

static JSValue js_crypto_aes_decrypt(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 3) return JS_ThrowTypeError(ctx, "aesDecrypt(key, iv, cipherAndTag, asText?)");
    js_bytes_t key, iv, cbuf;
    if (get_input_bytes(ctx, argv[0], &key) != 0) return JS_EXCEPTION;
    if (get_input_bytes(ctx, argv[1], &iv) != 0) {
        free_input_bytes(ctx, &key); return JS_EXCEPTION;
    }
    if (get_input_bytes(ctx, argv[2], &cbuf) != 0) {
        free_input_bytes(ctx, &key); free_input_bytes(ctx, &iv); return JS_EXCEPTION;
    }
    int as_text = (argc >= 4) ? JS_ToBool(ctx, argv[3]) : 0;

    if ((key.len != 16 && key.len != 24 && key.len != 32) || iv.len == 0 || cbuf.len < 16) {
        free_input_bytes(ctx, &key); free_input_bytes(ctx, &iv); free_input_bytes(ctx, &cbuf);
        return JS_ThrowRangeError(ctx, "invalid key/iv/ciphertext");
    }

    size_t plen = cbuf.len - 16;
    uint8_t *out = crypto_alloc(plen + 1);
    if (!out) {
        free_input_bytes(ctx, &key); free_input_bytes(ctx, &iv); free_input_bytes(ctx, &cbuf);
        return JS_ThrowOutOfMemory(ctx);
    }

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key.ptr, (unsigned)(key.len * 8));
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(&gcm, plen, iv.ptr, iv.len, NULL, 0,
                                      cbuf.ptr + plen, 16, cbuf.ptr, out);
    }
    mbedtls_gcm_free(&gcm);
    free_input_bytes(ctx, &key);
    free_input_bytes(ctx, &iv);
    free_input_bytes(ctx, &cbuf);

    if (rc != 0) {
        heap_caps_free(out);
        return JS_ThrowInternalError(ctx, "AES-GCM authentication failed");
    }
    JSValue res = as_text
        ? JS_NewStringLen(ctx, (const char *)out, plen)
        : new_u8_array(ctx, out, plen);
    heap_caps_free(out);
    return res;
}

static int decode_base32(const char *src, uint8_t *dst, size_t max_dst, size_t *out_len)
{
    uint32_t buf = 0;
    int bits = 0;
    size_t n = 0;
    for (const char *p = src; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '-' || c == '=') continue;
        c = (unsigned char)toupper(c);
        int val;
        if (c >= 'A' && c <= 'Z') val = c - 'A';
        else if (c >= '2' && c <= '7') val = 26 + (c - '2');
        else return -1;
        buf = (buf << 5) | (uint32_t)val;
        bits += 5;
        if (bits >= 8) {
            if (n >= max_dst) return -1;
            bits -= 8;
            dst[n++] = (uint8_t)((buf >> bits) & 0xFF);
        }
    }
    *out_len = n;
    return n > 0 ? 0 : -1;
}

static JSValue js_crypto_totp(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "totp(secretBase32, epochSec?, digits?, stepSec?)");
    const char *sec = JS_ToCString(ctx, argv[0]);
    if (!sec) return JS_EXCEPTION;

    int64_t epoch = (int64_t)time(NULL);
    int32_t digits = 6, step = 30;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) JS_ToInt64(ctx, &epoch, argv[1]);
    if (argc >= 3 && !JS_IsUndefined(argv[2])) JS_ToInt32(ctx, &digits, argv[2]);
    if (argc >= 4 && !JS_IsUndefined(argv[3])) JS_ToInt32(ctx, &step, argv[3]);
    if (digits < 6 || digits > 8 || step <= 0) {
        JS_FreeCString(ctx, sec);
        return JS_ThrowRangeError(ctx, "digits must be 6..8 and step > 0");
    }

    uint8_t key[64];
    size_t klen = 0;
    int rc = decode_base32(sec, key, sizeof(key), &klen);
    JS_FreeCString(ctx, sec);
    if (rc != 0) return JS_ThrowSyntaxError(ctx, "invalid Base32 TOTP secret");

    uint64_t ctr = (uint64_t)(epoch / step);
    uint8_t msg[8];
    for (int i = 7; i >= 0; i--) { msg[i] = (uint8_t)(ctr & 0xFF); ctr >>= 8; }

    uint8_t dig[20];
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (mbedtls_md_hmac(info, key, klen, msg, sizeof(msg), dig) != 0) {
        return JS_ThrowInternalError(ctx, "HMAC-SHA1 failed");
    }

    int off = dig[19] & 0x0F;
    uint32_t bin = ((uint32_t)(dig[off] & 0x7F) << 24) |
                   ((uint32_t)dig[off + 1] << 16) |
                   ((uint32_t)dig[off + 2] << 8) |
                   ((uint32_t)dig[off + 3]);
    uint32_t mod = 1;
    for (int i = 0; i < digits; i++) mod *= 10;
    char out[12];
    snprintf(out, sizeof(out), "%0*lu", (int)digits, (unsigned long)(bin % mod));
    return JS_NewString(ctx, out);
}

void js_crypto_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "randomBytes", JS_NewCFunction(ctx, js_crypto_random_bytes, "randomBytes", 1));
    JS_SetPropertyStr(ctx, obj, "randomUUID", JS_NewCFunction(ctx, js_crypto_random_uuid, "randomUUID", 0));
    JS_SetPropertyStr(ctx, obj, "randomFloat", JS_NewCFunction(ctx, js_crypto_random_float, "randomFloat", 2));
    JS_SetPropertyStr(ctx, obj, "randomInt", JS_NewCFunction(ctx, js_crypto_random_int, "randomInt", 2));
    JS_SetPropertyStr(ctx, obj, "sha256", JS_NewCFunction(ctx, js_crypto_sha256, "sha256", 2));
    JS_SetPropertyStr(ctx, obj, "sha1", JS_NewCFunction(ctx, js_crypto_sha1, "sha1", 2));
    JS_SetPropertyStr(ctx, obj, "hmacSha256", JS_NewCFunction(ctx, js_crypto_hmac_sha256, "hmacSha256", 3));
    JS_SetPropertyStr(ctx, obj, "base64Encode", JS_NewCFunction(ctx, js_crypto_base64_encode, "base64Encode", 2));
    JS_SetPropertyStr(ctx, obj, "base64Decode", JS_NewCFunction(ctx, js_crypto_base64_decode, "base64Decode", 2));
    JS_SetPropertyStr(ctx, obj, "aesEncrypt", JS_NewCFunction(ctx, js_crypto_aes_encrypt, "aesEncrypt", 3));
    JS_SetPropertyStr(ctx, obj, "aesDecrypt", JS_NewCFunction(ctx, js_crypto_aes_decrypt, "aesDecrypt", 4));
    JS_SetPropertyStr(ctx, obj, "totp", JS_NewCFunction(ctx, js_crypto_totp, "totp", 4));

    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "crypto", obj);
    JS_FreeValue(ctx, global);
    ESP_LOGI(TAG, "crypto module registered (mbedtls SHA/HMAC/AES-GCM/Base64/TOTP)");
}
