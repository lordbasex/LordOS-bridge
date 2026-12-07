/* sha256.h — SHA-256 (FIPS 180-4), small and dependency-free, for checking pinned downloads. */
#ifndef LB_SHA256_H
#define LB_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; size_t n; } LbSha256;

void lb_sha256_init(LbSha256 *s);
void lb_sha256_update(LbSha256 *s, const void *data, size_t n);
void lb_sha256_final(LbSha256 *s, unsigned char out[32]);
void lb_sha256_hex(const unsigned char d[32], char out[65]);
/* the SHA-256 of a whole file read through fd from offset 0 (pread); 0 ok */
int lb_sha256_fd(int fd, char out_hex[65]);
/* 64 lowercase hex characters */
int lb_sha256_hex_ok(const char *s);

#endif
