#include "decoder.h"
#include "bio.h"
#include "text.h"
#include <opusfile.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"

#define MP3_BUF     (16 * 1024)
#define MP3_LOW     (6 * 1024)      /* refill below this: over two of the largest frames */

typedef struct {
    mp3dec_t dec;
    mp3dec_frame_info_t fi;
    uint8_t buf[MP3_BUF];
    int at, len;                    /* unread bytes: buf[at..len) */
    int64_t audio_start, audio_end; /* file offsets */
    int64_t total;                  /* frames of audio, 0 = unknown */
    int64_t pos;                    /* frames played */
    int skip;                       /* frames to drop: encoder delay, or a seek's warm-up */
    bool exact;                     /* pos is exact (no seek yet): trim the padding */
    bool have_toc;
    uint8_t toc[100];
    int64_t toc_bytes;
} mp3_t;

struct decoder {
    bio_t *io;
    OggOpusFile *of;                /* Opus */
    mp3_t *mp3;                     /* or MP3 */
    int rate, kbps;
    int64_t opus_pos;
};

/* ------------------------------------------------------------------- MP3 */
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t syncsafe(const uint8_t *p) { return (p[0] & 127) << 21 | (p[1] & 127) << 14 | (p[2] & 127) << 7 | (p[3] & 127); }

/* Reads the title and artist of an ID3v2 tag at the current offset. Returns the tag's
 * size, 0 if there is none. */
static int64_t read_id3v2(bio_t *io, track_info_t *info)
{
    int64_t base = bio_tell(io);
    uint8_t h[10];
    if (bio_read(io, h, 10) != 10 || memcmp(h, "ID3", 3) != 0) {
        bio_seek(io, base);
        return 0;
    }
    int ver = h[3];
    int64_t end = base + 10 + syncsafe(h + 6);
    int64_t at = base + 10;
    if ((h[5] & 0x40) && ver >= 3) {            /* extended header */
        uint8_t e[4];
        if (bio_read(io, e, 4) == 4) {
            at += ver == 4 ? syncsafe(e) : be32(e) + 4;
        }
    }
    int fh = ver == 2 ? 6 : 10;
    while (at + fh < end) {
        uint8_t f[10], data[512];
        bio_seek(io, at);
        if (bio_read(io, f, fh) != fh || f[0] == 0) {
            break;
        }
        int64_t size = ver == 2 ? (f[3] << 16 | f[4] << 8 | f[5]) : ver == 4 ? syncsafe(f + 4) : be32(f + 4);
        if (size <= 0 || at + fh + size > end) {
            break;
        }
        char *dst = NULL;
        if (memcmp(f, ver == 2 ? "TT2" : "TIT2", ver == 2 ? 3 : 4) == 0) {
            dst = info->title;
        } else if (memcmp(f, ver == 2 ? "TP1" : "TPE1", ver == 2 ? 3 : 4) == 0) {
            dst = info->artist;
        }
        if (dst) {
            int n = bio_read(io, data, size < (int)sizeof(data) ? (int)size : (int)sizeof(data));
            if (n > 1) {
                text_from_id3(dst, sizeof(info->title), data + 1, n - 1, data[0]);
            }
        }
        at += fh + size;
    }
    if (h[5] & 0x10) {
        end += 10;                              /* footer */
    }
    bio_seek(io, end);
    return end - base;
}

static void mp3_fill(decoder_t *d)
{
    mp3_t *m = d->mp3;
    if (m->len - m->at >= MP3_LOW) {
        return;
    }
    memmove(m->buf, m->buf + m->at, m->len - m->at);
    m->len -= m->at;
    m->at = 0;
    int64_t left = m->audio_end - bio_tell(d->io);
    int want = MP3_BUF - m->len;
    if (want > left) {
        want = left > 0 ? (int)left : 0;
    }
    int r = want ? bio_read(d->io, m->buf + m->len, want) : 0;
    if (r > 0) {
        m->len += r;
    }
}

/* Next frame's samples into pcm (up to 1152 x 2); 0 at the end of the file. */
static int mp3_frame(decoder_t *d, int16_t *pcm)
{
    mp3_t *m = d->mp3;
    for (;;) {
        mp3_fill(d);
        int avail = m->len - m->at;
        if (avail <= 0) {
            return 0;
        }
        int n = mp3dec_decode_frame(&m->dec, m->buf + m->at, avail, pcm, &m->fi);
        if (m->fi.frame_bytes <= 0) {
            return 0;                           /* no frame in all that is left */
        }
        m->at += m->fi.frame_bytes;
        if (n > 0) {
            if (m->fi.channels == 1) {
                for (int i = n - 1; i >= 0; i--) {
                    pcm[2 * i] = pcm[2 * i + 1] = pcm[i];
                }
            }
            return n;
        }
    }
}

/* Xing/Info (with LAME's gapless values) or VBRI header in the first frame. */
static bool mp3_vbr_header(mp3_t *m, const uint8_t *f, int n, int spf)
{
    bool v1 = f[1] & 0x08, mono = (f[3] & 0xC0) == 0xC0;
    int off = 4 + (v1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
    if (off + 8 <= n && (memcmp(f + off, "Xing", 4) == 0 || memcmp(f + off, "Info", 4) == 0)) {
        uint32_t flags = be32(f + off + 4);
        const uint8_t *p = f + off + 8, *end = f + n;
        uint32_t frames = 0;
        if ((flags & 1) && p + 4 <= end) { frames = be32(p); p += 4; }
        if ((flags & 2) && p + 4 <= end) { m->toc_bytes = be32(p); p += 4; }
        if ((flags & 4) && p + 100 <= end) { memcpy(m->toc, p, 100); m->have_toc = m->toc_bytes > 0; p += 100; }
        if (flags & 8) { p += 4; }
        m->total = (int64_t)frames * spf;
        if (p + 24 <= end && p[0]) {
            int delay = p[21] << 4 | p[22] >> 4, pad = (p[22] & 15) << 8 | p[23];
            if (m->total > delay + pad) {
                m->total -= delay + pad;
                m->skip = delay + 529;          /* + the decoder's own delay */
            }
        }
        return true;
    }
    if (36 + 18 <= n && memcmp(f + 36, "VBRI", 4) == 0) {
        m->total = (int64_t)be32(f + 36 + 14) * spf;
        return true;
    }
    return false;
}

static bool mp3_open(decoder_t *d, track_info_t *info)
{
    mp3_t *m = d->mp3 = calloc(1, sizeof(mp3_t));
    int16_t *pcm = malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
    if (!m || !pcm) {
        free(pcm);
        return false;
    }
    bio_seek(d->io, 0);
    while (read_id3v2(d->io, info) > 0) {
    }
    m->audio_start = bio_tell(d->io);
    m->audio_end = bio_size(d->io);
    if (m->audio_end - m->audio_start > 128) {
        uint8_t t[128];
        bio_seek(d->io, m->audio_end - 128);
        if (bio_read(d->io, t, 128) == 128 && memcmp(t, "TAG", 3) == 0) {
            m->audio_end -= 128;
            if (!info->title[0]) {
                text_from_id3(info->title, sizeof(info->title), t + 3, 30, 0);
            }
            if (!info->artist[0]) {
                text_from_id3(info->artist, sizeof(info->artist), t + 33, 30, 0);
            }
        }
    }
    bio_seek(d->io, m->audio_start);
    mp3dec_init(&m->dec);
    int n = mp3_frame(d, pcm);
    free(pcm);
    if (n <= 0 || m->fi.hz <= 0) {
        return false;
    }
    d->rate = m->fi.hz;
    d->kbps = m->fi.bitrate_kbps;
    /* frame_bytes includes what was skipped before the header (frame_offset) */
    int flen = m->fi.frame_bytes - m->fi.frame_offset;
    m->audio_start = bio_tell(d->io) - (m->len - m->at) - flen;
    m->exact = true;
    if (mp3_vbr_header(m, m->buf + m->at - flen, flen, n)) {
        m->audio_start += flen;                 /* that frame is silent: not played */
    } else {
        m->total = 0;
    }
    int64_t bytes = m->audio_end - m->audio_start;
    if (m->total > 0) {
        info->duration_ms = (int)(m->total * 1000 / d->rate);
        if (info->duration_ms > 0) {
            d->kbps = (int)(bytes * 8 / info->duration_ms);
        }
    } else if (d->kbps > 0) {
        info->duration_ms = (int)(bytes * 8 / d->kbps);
    }
    info->codec = "MP3";
    info->rate = d->rate;
    info->channels = m->fi.channels;
    info->kbps = d->kbps;
    /* start over at the first real frame */
    m->at = m->len = 0;
    bio_seek(d->io, m->audio_start);
    mp3dec_init(&m->dec);
    return true;
}

static int mp3_read(decoder_t *d, int16_t *out)
{
    mp3_t *m = d->mp3;
    for (;;) {
        int n = mp3_frame(d, out);
        if (n <= 0) {
            return 0;
        }
        if (m->skip >= n) {
            m->skip -= n;
            continue;
        }
        if (m->skip) {
            n -= m->skip;
            memmove(out, out + 2 * m->skip, n * 4);
            m->skip = 0;
        }
        if (m->exact && m->total > 0 && m->pos + n > m->total) {
            n = (int)(m->total - m->pos);
            if (n <= 0) {
                return 0;
            }
        }
        m->pos += n;
        return n;
    }
}

static bool mp3_seek(decoder_t *d, int ms)
{
    mp3_t *m = d->mp3;
    int64_t bytes = m->audio_end - m->audio_start, off;
    int64_t total = m->total > 0 ? m->total : d->kbps > 0 ? bytes * 8 / d->kbps * d->rate / 1000 : 0;
    int64_t want = (int64_t)ms * d->rate / 1000;
    if (total <= 0) {
        return false;
    }
    if (want >= total) {
        want = total - 1;
    }
    if (m->have_toc) {
        double pc = 100.0 * want / total;
        int i = (int)pc;
        double a = m->toc[i], b = i < 99 ? m->toc[i + 1] : 256;
        off = (int64_t)((a + (b - a) * (pc - i)) / 256.0 * m->toc_bytes);
    } else {
        off = (int64_t)((double)bytes * want / total);
    }
    m->at = m->len = 0;
    bio_seek(d->io, m->audio_start + (off < bytes ? off : bytes));
    mp3dec_init(&m->dec);
    m->pos = want;
    /* the first frames lack their bit reservoir and overlap: drop them */
    m->skip = want > 0 ? 2 * 1152 : 0;
    m->exact = false;
    return true;
}

/* ------------------------------------------------------------------ Opus */
static int cb_read(void *s, unsigned char *p, int n) { return bio_read(s, p, n); }
static opus_int64 cb_tell(void *s) { return bio_tell(s); }
static int cb_seek(void *s, opus_int64 off, int whence)
{
    bio_t *b = s;
    bio_seek(b, whence == SEEK_SET ? off : whence == SEEK_CUR ? bio_tell(b) + off : bio_size(b) + off);
    return 0;
}

static bool opus_open(decoder_t *d, track_info_t *info)
{
    static const OpusFileCallbacks cb = { cb_read, cb_seek, cb_tell, NULL };
    int err = 0;
    bio_seek(d->io, 0);
    d->of = op_open_callbacks(d->io, &cb, NULL, 0, &err);
    if (!d->of) {
        return false;
    }
    const OpusTags *t = op_tags(d->of, -1);
    const char *s;
    if (t && (s = opus_tags_query(t, "TITLE", 0))) {
        text_copy(info->title, sizeof(info->title), s);
    }
    if (t && (s = opus_tags_query(t, "ARTIST", 0))) {
        text_copy(info->artist, sizeof(info->artist), s);
    }
    int64_t total = op_pcm_total(d->of, -1);
    int32_t br = op_bitrate(d->of, -1);
    d->rate = 48000;
    d->kbps = br > 0 ? br / 1000 : 0;
    info->codec = "OPUS";
    info->rate = 48000;
    info->channels = op_channel_count(d->of, -1);
    info->kbps = d->kbps;
    info->duration_ms = total > 0 ? (int)(total / 48) : 0;
    return true;
}

/* ---------------------------------------------------------------- common */
decoder_t *decoder_open(const char *path, int buf_size, track_info_t *info)
{
    track_info_t tmp;
    if (!info) {
        info = &tmp;
    }
    memset(info, 0, sizeof(*info));
    decoder_t *d = calloc(1, sizeof(*d));
    if (!d) {
        return NULL;
    }
    d->io = bio_open(path, buf_size);
    uint8_t magic[4] = {0};
    if (d->io && bio_read(d->io, magic, 4) == 4) {
        /* by content, not by extension */
        if (memcmp(magic, "OggS", 4) == 0 ? opus_open(d, info) : mp3_open(d, info)) {
            return d;
        }
    }
    decoder_close(d);
    return NULL;
}

void decoder_close(decoder_t *d)
{
    if (d) {
        if (d->of) {
            op_free(d->of);
        }
        free(d->mp3);
        bio_close(d->io);
        free(d);
    }
}

int decoder_read(decoder_t *d, int16_t *out, int max_frames)
{
    if (d->mp3) {
        return mp3_read(d, out);
    }
    for (int tries = 0; tries < 50; tries++) {
        int n = op_read_stereo(d->of, out, max_frames * 2);
        if (n == OP_HOLE) {
            continue;                           /* damaged page: go on after it */
        }
        if (n < 0) {
            return -1;
        }
        d->opus_pos = op_pcm_tell(d->of);
        return n;
    }
    return -1;
}

bool decoder_seek(decoder_t *d, int ms)
{
    if (ms < 0) {
        ms = 0;
    }
    if (d->mp3) {
        return mp3_seek(d, ms);
    }
    int64_t total = op_pcm_total(d->of, -1), at = (int64_t)ms * 48;
    if (total > 0 && at >= total) {
        at = total - 1;
    }
    if (op_pcm_seek(d->of, at) != 0) {
        return false;
    }
    d->opus_pos = at;
    return true;
}

int decoder_pos_ms(const decoder_t *d)
{
    return (int)((d->mp3 ? d->mp3->pos : d->opus_pos) * 1000 / d->rate);
}

int decoder_kbps(decoder_t *d)
{
    if (d->mp3) {
        return d->mp3->fi.bitrate_kbps;
    }
    int32_t br = op_bitrate_instant(d->of);
    if (br > 0) {
        d->kbps = br / 1000;
    }
    return d->kbps;
}
