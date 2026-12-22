#include "bio.h"
#include <fcntl.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct bio {
    int fd, cap, len;       /* len: valid bytes in buf */
    int64_t start;          /* file offset of buf[0] */
    int64_t pos, size;
    uint8_t *buf;
};

bio_t *bio_open(const char *path, int buf_size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return NULL;
    }
    struct stat st;
    bio_t *b = calloc(1, sizeof(*b));
    if (b) {
        b->buf = memalign(64, buf_size);
    }
    if (!b || !b->buf || fstat(fd, &st) != 0) {
        if (b) {
            free(b->buf);
        }
        free(b);
        close(fd);
        return NULL;
    }
    b->fd = fd;
    b->cap = buf_size;
    b->size = st.st_size;
    return b;
}

void bio_close(bio_t *b)
{
    if (b) {
        close(b->fd);
        free(b->buf);
        free(b);
    }
}

int bio_read(bio_t *b, void *dst, int n)
{
    uint8_t *out = dst;
    int done = 0;
    while (done < n && b->pos < b->size) {
        if (b->pos < b->start || b->pos >= b->start + b->len) {
            int64_t at = b->pos & ~(int64_t)511;
            b->start = at;
            b->len = 0;
            if (lseek(b->fd, at, SEEK_SET) < 0) {
                return done ? done : -1;
            }
            int r = read(b->fd, b->buf, b->cap);
            if (r <= 0 || at + r <= b->pos) {
                return done ? done : -1;
            }
            b->len = r;
        }
        int off = (int)(b->pos - b->start);
        int k = b->len - off;
        if (k > n - done) {
            k = n - done;
        }
        memcpy(out + done, b->buf + off, k);
        done += k;
        b->pos += k;
    }
    return done;
}

void bio_seek(bio_t *b, int64_t pos)
{
    b->pos = pos < 0 ? 0 : pos > b->size ? b->size : pos;
}

int64_t bio_tell(const bio_t *b) { return b->pos; }
int64_t bio_size(const bio_t *b) { return b->size; }
