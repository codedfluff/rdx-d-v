/* ed25519.h - signatures (RFC 8032): whoever has the 32 secret bytes can
   sign, and everybody can check it with the 32 public ones. */
#pragma once
#include "rdx.h"

void ed25519_public(unsigned char out[32], const unsigned char seed[32]);
void ed25519_sign(unsigned char out[64], const void *data, size_t len, const unsigned char seed[32]);
/* 0 if this is the signature of the data by the owner of `pub`, else -1. */
int ed25519_verify(const unsigned char sig[64], const void *data, size_t len, const unsigned char pub[32]);
