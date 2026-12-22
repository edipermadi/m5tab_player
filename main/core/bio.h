/* Buffered random-access file reads. The buffer is cache-line aligned and is
 * filled in whole blocks, so the SD driver can DMA straight into it. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct bio bio_t;
bio_t *bio_open(const char *path, int buf_size);    /* buf_size: multiple of 512 */
void bio_close(bio_t *b);
int bio_read(bio_t *b, void *dst, int n);           /* bytes read, 0 at the end, -1 on error */
void bio_seek(bio_t *b, int64_t pos);
int64_t bio_tell(const bio_t *b);
int64_t bio_size(const bio_t *b);
