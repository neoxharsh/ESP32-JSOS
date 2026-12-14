#pragma once

#include "quickjs.h"

/* Register native `crypto` module (mbedtls SHA/HMAC/AES-GCM/Base64/TOTP/RNG) */
void js_crypto_init(JSContext *ctx);
