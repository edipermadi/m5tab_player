/* test_core DIR: checks the decoders, playlist and equalizer against files
 * made by make_test_files.sh (440 Hz left / 880 Hz right test tones). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "decoder.h"
#include "dsp.h"
#include "hid_keys.h"
#include "playlist.h"
#include "resample.h"
#include "text.h"
#include "uac2_desc.h"

static int s_fail;
#define CHECK(c, ...) do { bool ok_ = (c); s_fail += !ok_; printf("%s  ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

/* strength of a tone in one channel, 1 = full scale */
static double tone(const int16_t *p, int n, int ch, double hz, double rate)
{
    double a = 0, b = 0;
    for (int i = 0; i < n; i++) {
        a += p[2 * i + ch] * cos(2 * M_PI * hz * i / rate);
        b += p[2 * i + ch] * sin(2 * M_PI * hz * i / rate);
    }
    return 2 * sqrt(a * a + b * b) / n / 32768;
}

static void check_file(const char *dir, const char *name, int rate, int ch, double secs, bool gapless, const char *title)
{
    char path[600];
    static int16_t pcm[2 * 5760], big[2 * 48000];
    track_info_t in;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    decoder_t *d = decoder_open(path, 32768, &in);
    CHECK(d, "%s opens", name);
    if (!d) {
        return;
    }
    CHECK(in.rate == rate && in.channels == ch, "  %d Hz, %d ch", in.rate, in.channels);
    CHECK(fabs(in.duration_ms - secs * 1000) < (gapless ? 5 : 150), "  duration %d ms", in.duration_ms);
    CHECK(strcmp(in.title, title) == 0, "  title \"%s\"", in.title);
    long total = 0;
    int n, have = 0;
    while ((n = decoder_read(d, pcm, 2880)) > 0) {
        for (int i = 0; i < n; i++) {
            if (total + i >= rate / 2 && have < rate / 2) {
                memcpy(&big[2 * have++], &pcm[2 * i], 4);
            }
        }
        total += n;
    }
    CHECK(n == 0 && fabs((double)total / rate - secs) < (gapless ? 0.002 : 0.1), "  decoded %.3f s", (double)total / rate);
    double l = tone(big, have, 0, 440, rate), r = tone(big, have, 1, ch == 1 ? 440 : 880, rate);
    double x = tone(big, have, 0, 880, rate);
    CHECK(l > 0.4 && l < 0.6 && r > 0.4 && r < 0.6 && x < 0.02, "  tones L %.2f R %.2f, crosstalk %.3f", l, r, x);
    int at = (int)(secs * 600);
    CHECK(decoder_seek(d, at) && decoder_read(d, pcm, 2880) > 0 && abs(decoder_pos_ms(d) - at) < 120, "  seek to %d -> %d ms", at, decoder_pos_ms(d));
    total = 0;
    while ((n = decoder_read(d, pcm, 2880)) > 0) {
        total += n;
    }
    CHECK(fabs((double)total / rate - secs * 0.4) < 0.4, "  %.2f s left after it (%.2f expected)", (double)total / rate, secs * 0.4);
    CHECK(decoder_seek(d, 0) && decoder_read(d, pcm, 2880) > 0, "  rewinds after the end");
    CHECK(decoder_seek(d, 99999999) && decoder_read(d, pcm, 2880) >= 0, "  seek past the end is safe");
    decoder_close(d);
}

static void check_bad(const char *dir)
{
    /* cut and scrambled copies must neither crash nor hang */
    static const char *const src[] = { "cbr.mp3", "vbr.mp3", "stereo.opus" };
    static uint8_t buf[400000];
    static int16_t pcm[2 * 5760];
    char path[600], tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/scrambled.tmp", dir);
    int opened = 0;
    for (int k = 0; k < 60; k++) {
        snprintf(path, sizeof(path), "%s/%s", dir, src[k % 3]);
        FILE *f = fopen(path, "rb");
        int n = f ? (int)fread(buf, 1, sizeof(buf), f) : 0;
        if (f) {
            fclose(f);
        }
        srand(k);
        if (n > 0) {
            for (int i = 0; i < 40; i++) {
                buf[rand() % (i < 10 ? (n < 600 ? n : 600) : n)] = rand();
            }
            n = k % 2 ? n : 1 + rand() % n;
        }
        f = fopen(tmp, "wb");
        fwrite(buf, 1, n, f);
        fclose(f);
        track_info_t in;
        decoder_t *d = decoder_open(tmp, 4096, &in);
        if (d) {
            opened++;
            for (int i = 0; i < 2000 && decoder_read(d, pcm, 2880) > 0; i++) {
            }
            decoder_seek(d, in.duration_ms / 2);
            decoder_read(d, pcm, 2880);
            decoder_close(d);
        }
    }
    unlink(tmp);
    CHECK(true, "60 damaged files survived (%d still opened)", opened);
    snprintf(path, sizeof(path), "%s/not-audio.mp3", dir);
    CHECK(!decoder_open(path, 4096, NULL), "a text file named .mp3 is refused");
}

static void check_eq(void)
{
    static int16_t p[2 * 48000];
    static const struct { int band, db; double hz; } t[] = { { 4, 12, 1000 }, { 4, -12, 1000 }, { 0, 12, 60 }, { 6, 6, 6000 } };
    for (int k = 0; k < 4; k++) {
        dsp_params_t e = { .on = true };
        e.band[t[k].band] = t[k].db;
        dsp_set(&e);
        for (int i = 0; i < 48000; i++) {
            p[2 * i] = p[2 * i + 1] = (int16_t)(3000 * sin(2 * M_PI * t[k].hz * i / 48000));
        }
        dsp_process(p, 48000, 48000);
        double got = 20 * log10(tone(p + 48000, 24000, 0, t[k].hz, 48000) * 32768 / 3000);
        CHECK(fabs(got - t[k].db) < 0.3 && fabs(dsp_curve_db(&e, t[k].hz) - t[k].db) < 0.3, "EQ %.0f Hz %+d dB: measured %+.2f", t[k].hz, t[k].db, got);
    }
    dsp_params_t e = { .on = true, .preamp = 12 };
    dsp_set(&e);
    int max = 0;
    for (int i = 0; i < 48000; i++) {
        p[2 * i] = p[2 * i + 1] = (int16_t)(32000 * sin(2 * M_PI * 440 * i / 48000));
    }
    dsp_process(p, 48000, 48000);
    for (int i = 0; i < 96000; i++) {
        max = abs(p[i]) > max ? abs(p[i]) : max;
    }
    CHECK(max > 30000 && max <= 32767, "+12 dB on a loud tone is limited (peak %d)", max);
    e = (dsp_params_t){ .balance = -100 };
    dsp_set(&e);
    dsp_process(p, 1000, 48000);
    CHECK(p[2 * 500 + 1] == 0 && p[2 * 520] != 0, "balance full left silences the right");
    float in[SPEC_N], bars[24];
    for (int i = 0; i < SPEC_N; i++) {
        in[i] = 0.5f * sinf(2 * M_PI * 1000 * i / 48000);
    }
    dsp_spectrum(in, 48000, bars, 24);
    int best = 0;
    for (int i = 1; i < 24; i++) {
        best = bars[i] > bars[best] ? i : best;
    }
    CHECK(best == 12, "1 kHz lights bar %d of 24", best);
}

static int16_t s_p[2 * 96000];

/* a tone (440 Hz unless given) of this amplitude through one effect; r_amp: right channel */
static void through(int fx, int amount, double hz, double amp, double r_amp)
{
    dfx_params_t d = { .on = true };
    if (fx >= 0) {
        d.amount[fx] = amount;
    }
    dsp_set(&(dsp_params_t){ 0 });
    dsp_set_dfx(&d);
    for (int i = 0; i < 96000; i++) {
        double v = 32767 * sin(2 * M_PI * hz * i / 48000);
        s_p[2 * i] = (int16_t)(v * amp);
        s_p[2 * i + 1] = (int16_t)(v * r_amp);
    }
    dsp_process(s_p, 96000, 48000);
}
#define DB(v) (20 * log10(v))
#define LATE (s_p + 96000)      /* the second second, once settled */

static void check_dfx(void)
{
    static int16_t ref[2 * 4800];
    for (int i = 0; i < 9600; i++) {
        ref[i] = s_p[i] = (int16_t)(rand() - RAND_MAX / 2);
    }
    dsp_set(&(dsp_params_t){ 0 });
    dsp_set_dfx(&(dfx_params_t){ .on = false, .amount = { 10, 10, 10, 10, 10 } });
    dsp_process(s_p, 4800, 48000);
    CHECK(memcmp(ref, s_p, sizeof(ref)) == 0, "DFX off: untouched, bit for bit");
    through(-1, 0, 440, 0.2, 0.2);
    CHECK(fabs(DB(tone(LATE, 48000, 0, 440, 48000) / 0.2)) < 0.1, "DFX on, all at 0: level unchanged");
    through(DFX_BOOST, 10, 440, 0.05, 0.05);
    double q = DB(tone(LATE, 48000, 0, 440, 48000) / 0.05);
    through(DFX_BOOST, 10, 440, 0.95, 0.95);
    double l = DB(tone(LATE, 48000, 0, 440, 48000) / 0.95);
    CHECK(fabs(q - 9) < 0.3 && l < 0 && l > -3, "dynamic boost: quiet %+.1f dB, loud %+.1f dB", q, l);
    through(DFX_BASS, 10, 50, 0.1, 0.1);
    double b = DB(tone(LATE, 48000, 0, 50, 48000) / 0.1), h = tone(LATE, 48000, 0, 100, 48000) / 0.1;
    through(DFX_BASS, 10, 2000, 0.1, 0.1);
    double m = DB(tone(LATE, 48000, 0, 2000, 48000) / 0.1);
    CHECK(b > 5 && h > 0.2 && fabs(m) < 0.3, "hyperbass: 50 Hz %+.1f dB, 100 Hz harmonic %.2f, 2 kHz %+.1f dB", b, h, m);
    through(DFX_FIDELITY, 10, 5000, 0.1, 0.1);
    h = tone(LATE, 48000, 0, 10000, 48000) / 0.1;
    through(DFX_FIDELITY, 10, 300, 0.1, 0.1);
    m = DB(tone(LATE, 48000, 0, 300, 48000) / 0.1);
    CHECK(h > 0.1 && fabs(m) < 0.3, "fidelity: 5 kHz gains a 10 kHz harmonic (%.2f), 300 Hz %+.1f dB", h, m);
    through(DFX_SURROUND, 10, 1000, 0.2, 0.2);
    int diff = 0;
    for (int i = 0; i < 48000; i++) {
        diff |= LATE[2 * i] - LATE[2 * i + 1];
    }
    through(DFX_SURROUND, 10, 1000, 0.2, 0.1);
    double w = tone(LATE, 48000, 0, 1000, 48000) - tone(LATE, 48000, 1, 1000, 48000);
    CHECK(diff == 0 && w > 0.14, "3D surround: mono stays mono, stereo is wider (0.10 -> %.2f)", w);
    /* a click, then silence: a tail that dies away */
    dsp_set_dfx(&(dfx_params_t){ .on = true, .amount = { 0, 10, 0, 0, 0 } });
    memset(s_p, 0, sizeof(s_p));
    for (int i = 0; i < 200; i++) {
        s_p[i] = 20000;
    }
    dsp_process(s_p, 96000, 48000);
    int early = 0, end = 0;
    for (int i = 0; i < 9600; i++) {
        early = abs(s_p[2 * 4800 + i]) > early ? abs(s_p[2 * 4800 + i]) : early;
        end = abs(s_p[2 * 91200 + i]) > end ? abs(s_p[2 * 91200 + i]) : end;
    }
    CHECK(early > 200 && end < 10, "ambience: tail %d after 0.1 s, %d after 1.9 s", early, end);
    /* everything up, loud noise and bass, every sample rate: no wrap-around */
    static const int rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000 };
    int jumps = 0, silent = 0;
    for (int k = 0; k < 9; k++) {
        dsp_params_t e = { .on = true, .preamp = 12 };
        memset(e.band, 12, sizeof(e.band));
        dsp_set(&e);
        dsp_set_dfx(&(dfx_params_t){ .on = true, .amount = { 10, 10, 10, 10, 10 } });
        for (int i = 0; i < 96000; i++) {
            s_p[2 * i] = s_p[2 * i + 1] = (int16_t)(32767 * sin(2 * M_PI * 60 * i / rates[k]));
        }
        dsp_process(s_p, 96000, rates[k]);
        long sum = 0;
        for (int i = 48000; i < 95999; i++) {
            jumps += abs(s_p[2 * i + 2] - s_p[2 * i]) > 50000;
            sum += abs(s_p[2 * i]);
        }
        silent += sum / 48000 < 3000;
    }
    CHECK(jumps == 0 && silent == 0, "everything at full on loud bass, 9 sample rates: no wrap-around, no drop-out (%d, %d)", jumps, silent);
    dsp_set(&(dsp_params_t){ 0 });
    dsp_set_dfx(&(dfx_params_t){ 0 });
}

/* one tone through the converter in uneven pieces; returns the frames made */
static int convert(int from, int to, double hz, double amp, int16_t *out)
{
    static resample_t r;
    static int16_t in[2 * 48000];
    int n = 0;
    resample_free(&r);
    if (!resample_set(&r, from, to)) {
        return -1;
    }
    for (int i = 0; i < from; i++) {
        in[2 * i] = (int16_t)lrint(32767 * amp * sin(2 * M_PI * hz * i / from));
        in[2 * i + 1] = -in[2 * i];
    }
    for (int i = 0, k = 1; i < from; k = k % RS_BLOCK + 37 > RS_BLOCK ? 1 : k + 37) {
        int m = from - i < k ? from - i : k, made = resample_run(&r, in + 2 * i, m, out + 2 * n);
        if (made > resample_max(&r, m)) {
            return -1;
        }
        i += m;
        n += made;
    }
    return n;
}

static void check_resample(void)
{
    static const int rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100 };
    static int16_t out[2 * 48100];
    for (int k = 0; k < 9; k++) {
        int from = k < 8 ? rates[k] : 48000, to = k < 8 ? 48000 : 44100, bad = 0;
        double worst = 0, off = 0;
        for (int j = 0; j < 3; j++) {
            double hz = (int)(from * (double[]){ 0.02, 0.2, 0.38 }[j]);
            int n = convert(from, to, hz, 0.5, out);
            bad |= n < to - 200 || n > to + 2;
            /* what is left of the middle once the tone is taken out */
            int at = to / 4, len = to / 2;
            double a = 0, b = 0, e = 0;
            for (int i = at; i < at + len; i++) {
                a += out[2 * i] * sin(2 * M_PI * hz * i / to) * 2 / len;
                b += out[2 * i] * cos(2 * M_PI * hz * i / to) * 2 / len;
            }
            for (int i = at; i < at + len; i++) {
                double d = out[2 * i] - a * sin(2 * M_PI * hz * i / to) - b * cos(2 * M_PI * hz * i / to);
                e += d * d / len;
                bad |= abs(out[2 * i] + out[2 * i + 1]) > 1;
            }
            double g = DB(sqrt(a * a + b * b) / 32767 / 0.5), s = 10 * log10(e / ((a * a + b * b) / 2));
            off = fabs(g) > off ? fabs(g) : off;
            worst = j == 0 || s > worst ? s : worst;
        }
        CHECK(!bad && off < 0.1 && worst < -65, "%d -> %d Hz: level within %.2f dB, distortion %.0f dB", from, to, off, worst);
    }
    int n = convert(44100, 48000, 997, 1, out), jumps = 0;
    for (int i = 1; i < n; i++) {
        jumps += abs(out[2 * i] - out[2 * i - 2]) > 10000;
    }
    CHECK(jumps == 0, "full scale: no wrap-around");
}

static void check_hid(void)
{
    /* a Logitech G435 dongle's descriptor and reports, as captured */
    static const uint8_t g435[] = {
        0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x03, 0x15, 0x00, 0x26, 0x8c, 0x02, 0x19, 0x00, 0x2a,
        0x8c, 0x02, 0x75, 0x10, 0x95, 0x02, 0x81, 0x00, 0xc0, 0x05, 0x0b, 0x09, 0x01, 0xa1, 0x01, 0x85,
        0x05, 0x15, 0x00, 0x26, 0xbf, 0x00, 0x19, 0x00, 0x2a, 0xbf, 0x00, 0x95, 0x02, 0x81, 0x00, 0xc0,
        0x06, 0xc0, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x06, 0xc1, 0xff, 0x85, 0x06, 0x15, 0x00, 0x26, 0xff,
        0x00, 0x09, 0xf0, 0x75, 0x08, 0x95, 0x07, 0x81, 0x02, 0x09, 0xf1, 0x75, 0x08, 0x96, 0x02, 0x02,
        0x91, 0x02, 0x09, 0xf2, 0x75, 0x08, 0x95, 0x3f, 0xb1, 0x02, 0xc0, 0x06, 0xc3, 0xff, 0x09, 0x01,
        0xa1, 0x01, 0x06, 0xc4, 0xff, 0x85, 0x34, 0x15, 0x00, 0x26, 0xff, 0x00, 0x09, 0xf3, 0x75, 0x08,
        0x95, 0x14, 0x81, 0x02, 0x09, 0xf4, 0x75, 0x08, 0x95, 0x02, 0x91, 0x00, 0xc0,
    };
    static const uint8_t up[] = { 3, 0xe9, 0, 0, 0 }, down[] = { 3, 0xea, 0, 0, 0 }, none[] = { 3, 0, 0, 0, 0 };
    static const uint8_t play[] = { 3, 0xcd, 0, 0, 0 }, phone[] = { 5, 0xe9, 0, 0, 0 }, stop[] = { 3, 0xb7, 0, 0, 0 };
    hid_keys_t k;
    CHECK(sizeof(g435) == 125 && hid_keys_parse(&k, g435, sizeof(g435)) == 31 && k.n == 1, "G435: finds the volume, play and track keys");
    int a = hid_keys_read(&k, up, 5), b = hid_keys_read(&k, up, 5), c = hid_keys_read(&k, none, 5);
    int d = hid_keys_read(&k, down, 5), e = hid_keys_read(&k, none, 5), f = hid_keys_read(&k, up, 5);
    CHECK(a == HID_KEY_UP && b == 0 && c == 0 && d == HID_KEY_DOWN && e == 0 && f == HID_KEY_UP, "  each press counts once");
    hid_keys_read(&k, none, 5);
    CHECK(hid_keys_read(&k, play, 5) == HID_KEY_PLAY && !hid_keys_read(&k, play, 5) && !hid_keys_read(&k, none, 5), "  play/pause");
    static const uint8_t next[] = { 3, 0xb5, 0, 0, 0 }, prev[] = { 3, 0xb6, 0, 0, 0 };
    CHECK(hid_keys_read(&k, next, 5) == HID_KEY_NEXT && hid_keys_read(&k, prev, 5) == HID_KEY_PREV && !hid_keys_read(&k, none, 5), "  next and previous");
    CHECK(!hid_keys_read(&k, stop, 5) && !hid_keys_read(&k, none, 5) && !hid_keys_read(&k, phone, 5) && !hid_keys_read(&k, up, 1) && !hid_keys_read(&k, up, 0),
          "  other keys, other reports and short ones do nothing");
    /* a bit for each key, no report numbers: play, volume up, volume down, 5 spare */
    static const uint8_t bitmap[] = {
        0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x15, 0x00, 0x25, 0x01, 0x09, 0xcd, 0x09, 0xe9, 0x09, 0xea,
        0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0x95, 0x05, 0x81, 0x01, 0xc0,
    };
    static const uint8_t bits[] = { 1, 2, 4, 0 };
    int all = hid_keys_parse(&k, bitmap, sizeof(bitmap));
    CHECK(all == 7 && hid_keys_read(&k, &bits[0], 1) == HID_KEY_PLAY && hid_keys_read(&k, &bits[1], 1) == HID_KEY_UP &&
          hid_keys_read(&k, &bits[2], 1) == HID_KEY_DOWN && hid_keys_read(&k, &bits[3], 1) == 0, "keys as single bits");
    static const uint8_t mouse[] = { 0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0xc0 };
    CHECK(!hid_keys_parse(&k, mouse, sizeof(mouse)), "a mouse has none");
    /* damaged descriptors: the sanitizers watch */
    uint8_t bad[125];
    srand(1);
    for (int i = 0; i < 20000; i++) {
        memcpy(bad, g435, sizeof(bad));
        for (int j = 0; j < 6; j++) {
            bad[rand() % 125] = rand();
        }
        hid_keys_parse(&k, bad, rand() % 126);
        hid_keys_read(&k, bad, rand() % 64);
    }
    CHECK(true, "20000 damaged descriptors survived");
}

static void check_uac2(void)
{
    /* Apple's USB-C EarPods, rebuilt from lsusb: the sound part of configuration 1 */
    static const uint8_t earpods[] = {
        9, 2, 0xae, 1, 5, 1, 0, 0xa0, 150,
        8, 11, 0, 3, 1, 0, 0x20, 0,
        9, 4, 0, 0, 1, 1, 1, 0x20, 0,
        9, 0x24, 1, 0, 2, 4, 0x91, 0, 0,
        17, 0x24, 2, 1, 1, 1, 0, 9, 2, 3, 0, 0, 0, 0, 0, 0, 0,
        18, 0x24, 6, 2, 8, 3, 0, 0, 0, 12, 0, 0, 0, 12, 0, 0, 0, 0,
        12, 0x24, 3, 3, 2, 4, 4, 2, 9, 0, 0, 0,
        17, 0x24, 2, 4, 2, 4, 3, 10, 1, 4, 0, 0, 0, 0, 0, 0, 0,
        14, 0x24, 6, 5, 4, 3, 0, 0, 0, 12, 0, 0, 0, 0,
        12, 0x24, 3, 6, 1, 1, 0, 5, 10, 0, 0, 0,
        14, 0x24, 6, 7, 4, 3, 0, 0, 0, 12, 0, 0, 0, 0,
        15, 0x24, 4, 8, 2, 1, 7, 2, 3, 0, 0, 0, 0, 0, 0,
        8, 0x24, 10, 9, 7, 7, 0, 0,
        8, 0x24, 10, 10, 7, 7, 0, 0,
        7, 5, 0x81, 3, 6, 0, 1,
        9, 4, 1, 0, 0, 1, 2, 0x20, 0,
        9, 4, 1, 1, 1, 1, 2, 0x20, 0,
        16, 0x24, 1, 1, 5, 1, 1, 0, 0, 0, 2, 3, 0, 0, 0, 0,
        6, 0x24, 2, 1, 3, 24,
        7, 5, 2, 13, 0x20, 1, 1,
        8, 0x25, 1, 0, 0, 1, 100, 0,
        9, 4, 1, 2, 1, 1, 2, 0x20, 0,
        16, 0x24, 1, 1, 5, 1, 1, 0, 0, 0, 2, 3, 0, 0, 0, 0,
        6, 0x24, 2, 1, 2, 16,
        7, 5, 2, 13, 0xc0, 0, 1,
        8, 0x25, 1, 0, 0, 1, 100, 0,
        9, 4, 2, 0, 0, 1, 2, 0x20, 0,
        9, 4, 2, 1, 1, 1, 2, 0x20, 0,
        16, 0x24, 1, 6, 5, 1, 1, 0, 0, 0, 1, 4, 0, 0, 0, 0,
        6, 0x24, 2, 1, 2, 16,
        7, 5, 0x83, 13, 0x60, 0, 1,
    };
    const size_t len = sizeof(earpods);
    uint8_t c[sizeof(earpods)];
    uac2_out_t o;
    CHECK(uac2_parse(&o, earpods, len, 1) == UAC2_OK && o.control_iface == 0 && o.iface == 1 && o.alt == 2 && o.ep == 2 &&
          o.packet == 192 && o.clock == 9, "EarPods: 16-bit stereo output and its clock");
    CHECK(o.unit == 2 && o.volume == 6 && o.mute == 1, "  the earphones' volume, not the microphone's");
    CHECK(uac2_parse(&o, earpods, len, 2) == UAC2_NO_FORMAT, "  the microphone is no output");
    memcpy(c, earpods, len);
    for (size_t i = 0; i < len; i += c[i]) {
        if (c[i + 1] == 5 && c[i + 2] == 2) {
            c[i + 3] = 5;
        }
    }
    CHECK(uac2_parse(&o, c, len, 1) == UAC2_OWN_CLOCK, "own clock: recognised");
    memcpy(c, earpods, len);
    for (size_t i = 0; i < len; i += c[i]) {
        if (c[i + 1] == 4) {
            c[i + 7] = 0;
        }
    }
    CHECK(uac2_parse(&o, c, len, 1) == UAC2_NOT, "version 1.0: left to the other driver");
    srand(2);
    for (int i = 0; i < 50000; i++) {
        size_t n = rand() % (len + 1);
        uint8_t *exact = malloc(n + 1);     /* the sanitizer sees any step past the end */
        memcpy(exact + 1, earpods, n);
        for (int j = 0; n && j < 5; j++) {
            exact[1 + rand() % n] = rand();
        }
        uac2_parse(&o, exact + 1, n, 1);
        free(exact);
    }
    CHECK(true, "50000 damaged descriptors survived");
}

static void check_playlist(void)
{
    char a[64];
    for (int i = 0; i < 10; i++) {
        snprintf(a, sizeof(a), "/sd/Music/%d.mp3", i);
        pl_add(a, NULL, 1000);
    }
    pl_set_current(8);
    CHECK(pl_step(1, false, false) == 9 && pl_step(1, false, false) == -1, "stops at the end");
    CHECK(pl_step(1, false, true) == 0, "or goes round");
    pl_set_current(5);
    pl_remove(5);
    CHECK(pl_step(1, false, false) == 5 && pl_count() == 9, "removing the current track: next is the one after");
    int seen[10] = {0}, dup = 0;
    pl_clear();
    for (int i = 0; i < 10; i++) {
        snprintf(a, sizeof(a), "/sd/Music/%d.mp3", i);
        pl_add(a, NULL, 1000);
    }
    int order[10];
    for (int i = 0; i < 10; i++) {
        order[i] = pl_step(1, true, false);
        dup += order[i] < 0 || seen[order[i]]++;
    }
    CHECK(dup == 0 && pl_step(1, true, false) == -1, "shuffle plays each once, then ends");
    CHECK(pl_step(-1, true, false) == order[8] && pl_step(-1, true, false) == order[7], "shuffle goes back the way it came");
    CHECK(pl_save_m3u("/tmp/tabamp-test.m3u8") && (pl_clear(), pl_load_m3u("/tmp/tabamp-test.m3u8")) && pl_count() == 10 && pl_total_ms() == 10000, "saved and loaded");
    unlink("/tmp/tabamp-test.m3u8");
    pl_add("/sd/Other/x.mp3", NULL, 1);
    pl_scan_begin();
    pl_scan_found("/sd/music/3.MP3");
    pl_scan_found("/sd/Music/new.mp3");
    pl_scan_end("/sd/Music");
    CHECK(pl_count() == 3, "rescan: kept 1, added 1, dropped 9, left other folders alone (%d)", pl_count());
    char t[8];
    text_copy(t, sizeof(t), "abcde\xC3\xA9\xC3\xA9");
    CHECK(strcmp(t, "abcde\xC3\xA9") == 0, "text is cut between characters");
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    check_file(dir, "cbr.mp3", 44100, 2, 10, true, "Constant");
    check_file(dir, "vbr.mp3", 44100, 2, 10, true, "Vari\xC3\xA1vel \xD0\x9C\xD0\xB8\xD1\x80");
    check_file(dir, "noxing.mp3", 48000, 2, 10, false, "");
    check_file(dir, "mono22.mp3", 22050, 1, 10, true, "Mono");
    check_file(dir, "stereo.opus", 48000, 2, 10, true, "Opus Test");
    check_file(dir, "mono.opus", 48000, 1, 10, true, "Opus Mono");
    check_bad(dir);
    check_eq();
    check_dfx();
    check_resample();
    check_hid();
    check_uac2();
    check_playlist();
    printf(s_fail ? "%d FAILED\n" : "all passed\n", s_fail);
    return s_fail != 0;
}
