// SPDX-License-Identifier: GPL-3.0-only
// The supplicant port uses SHA-256 HMAC-DRBG and constant-time comparison.
#pragma once
#define MBEDTLS_SHA256_C
#define MBEDTLS_MD_C
#define MBEDTLS_HMAC_DRBG_C
#include <mbedtls/check_config.h>
