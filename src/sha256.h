// sha256.h - self-contained SHA-256 (FIPS 180-4). No OpenSSL needed.
#ifndef MG_SHA256_H
#define MG_SHA256_H

#include "minigit.h"

typedef struct {
    uint8_t  buf[64];   // partial block
    uint32_t buflen;    // bytes currently in buf
    uint64_t total;     // total message length in bytes
    uint32_t state[8];
} Sha256;

void sha256_init(Sha256 *c);
void sha256_update(Sha256 *c, const void *data, size_t len);
void sha256_final(Sha256 *c, uint8_t out[HASH_SIZE]);

// One-shot helper.
void sha256_hash(const void *data, size_t len, uint8_t out[HASH_SIZE]);

#endif
