/* argon2.h - passwords as slow, salted hashes (Argon2id, RFC 9106). */
#pragma once
#include "rdx.h"

/* The hash itself: `memory` KiB (at least 8 for each lane), gone over
   `times` times. 0, or -1 if there is no memory for it. */
int argon2id(const void *password, size_t password_len, const void *salt, size_t salt_len, unsigned memory, unsigned times, unsigned lanes,
             const void *secret, size_t secret_len, const void *extra, size_t extra_len, unsigned char *out, size_t out_len);

/* A password as text to be kept: "$argon2id$v=19$m=19456,t=3,p=1$salt$hash",
   as other systems write it. */
#define PASSWORD_ROOM 128
int password_hash(const char *password, char out[PASSWORD_ROOM]);
/* 1 if it is the password that was kept so. */
int password_fits(const char *password, const char *kept);

void blake2b(const void *data, size_t len, unsigned char *out, size_t out_len);
