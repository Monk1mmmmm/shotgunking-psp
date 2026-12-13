/* Mixer + sample registry. Spec: docs/api/input_audio.md 2.1. OGG is streamed (stb_vorbis) per voice so the same code
 * fits the PSP's RAM; WAV is kept as source PCM (mono stays mono). Crossfade time uses the mixer's own sample clock. */
#include "audio.h"
#include "host.h"
#include "vfs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include "../../third_party/stb/stb_vorbis.c"
#include "music_at3.h"

#ifndef __PSP__
#include <pthread.h>
static pthread_mutex_t g_mx;
static void lock_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_mx, &a);
}
void audio_lock(void) { pthread_mutex_lock(&g_mx); }
void audio_unlock(void) { pthread_mutex_unlock(&g_mx); }
#else
#include <pspthreadman.h>
#include <psprtc.h>
#include <pspkernel.h>
static SceLwMutexWorkarea g_mx;
static void lock_init(void) { sceKernelCreateLwMutex(&g_mx, "audio", PSP_LW_MUTEX_ATTR_RECURSIVE, 0, NULL); }
/* --perf: time the game thread waits for the mixer's lock (the mixer holds it while it decodes music) */
unsigned g_alock_waits, g_alock_us, g_amix_us;
void audio_lock(void)
{
    if (sceKernelTryLockLwMutex(&g_mx, 1) == 0) return;
    uint64_t t0 = sceKernelGetSystemTimeWide();
    { extern volatile int g_prof_wait; g_prof_wait++; sceKernelLockLwMutex(&g_mx, 1, NULL); g_prof_wait--; }
    g_alock_waits++; g_alock_us += (unsigned)(sceKernelGetSystemTimeWide() - t0);
}
void audio_unlock(void) { sceKernelUnlockLwMutex(&g_mx, 1); }
#endif

unsigned g_amix_streams;   /* --perf (PSP log) */
unsigned g_adec_us, g_aopen_us, g_aopens, g_amax_ch;   /* --perf: Vorbis decode / open time, opens, most channels */
#ifdef __PSP__
#include <psprtc.h>
static uint64_t a_us(void) { return sceKernelGetSystemTimeWide(); }
#else
static uint64_t a_us(void) { return 0; }
#endif

/* ---------- streaming voice ---------- */
#define SBUF 1024
typedef struct Voice {
    Sample *s;
    uint64_t pos;                 /* 32.32 frame position */
    stb_vorbis *v;                /* ogg decoder (owned) */
    At3 *a;                       /* ATRAC3 stream (PSP), instead of v */
    uint32_t bstart, bn;          /* decoded window [bstart, bstart+bn) */
    int16_t buf[SBUF * 2];
} Voice;

typedef struct Chan {
    Voice cur, inc;
    int is_music, loop;
    uint32_t speed;               /* 16.16, 0 = paused */
    int pan;                      /* -127..127 */
    int vol;                      /* 0..128 */
    uint32_t xlen, xstart;        /* crossfade ms, start ms (mixer clock) */
    Sample *queued;
} Chan;

static Chan g_ch[AUD_CHANNELS];
static int g_rate = 48000;
static uint64_t g_clock;          /* frames mixed */
static int g_gvol[2] = {128, 128};
#define MAX_SAMPLES 512
static Sample *g_smp[MAX_SAMPLES];

static uint32_t now_ms(void) { return (uint32_t)(g_clock * 1000 / (uint64_t)g_rate); }

/* Opening a track rebuilds its Vorbis codebooks: ~0.4 ms on a PC, ~65 ms in PPSSPP and more on a PSP, on the game
   thread with the audio lock held (a hitch at every music change). Closed decoders are kept (a few, ~200 KB each)
   and rewound when their track plays again. Callers hold the audio lock. */
#define DEC_CACHE 4
static struct { Sample *s; stb_vorbis *v; uint32_t used; } g_dec[DEC_CACHE];
static uint32_t g_dec_clock;
static void dec_put(Sample *s, stb_vorbis *v)
{
    int k = 0;
    for (int i = 0; i < DEC_CACHE; i++) {
        if (!g_dec[i].v) { k = i; break; }
        if (g_dec[i].used < g_dec[k].used) k = i;
    }
    if (g_dec[k].v) stb_vorbis_close(g_dec[k].v);   /* least recently used: closes its FILE* too */
    g_dec[k].s = s; g_dec[k].v = v; g_dec[k].used = ++g_dec_clock;
}
static stb_vorbis *dec_take(Sample *s)
{
    for (int i = 0; i < DEC_CACHE; i++)
        if (g_dec[i].v && g_dec[i].s == s) {
            stb_vorbis *v = g_dec[i].v;
            g_dec[i].v = NULL; g_dec[i].s = NULL;
            if (stb_vorbis_seek_start(v)) return v;
            stb_vorbis_close(v);
            return NULL;
        }
    return NULL;
}

static void voice_close(Voice *v)
{
    if (v->a) { at3_close(v->a); v->a = NULL; }
    if (v->v) {
        if (v->s && (v->s->ogg || v->s->oggpath)) dec_put(v->s, v->v);
        else stb_vorbis_close(v->v);   /* closes the FILE* of a streamed track too */
    }
    v->v = NULL; v->s = NULL; v->pos = 0; v->bstart = v->bn = 0;
}

static void voice_open_(Voice *v, Sample *s, uint32_t frame);
static void voice_open(Voice *v, Sample *s, uint32_t frame)
{
    uint64_t t0 = a_us();
    voice_open_(v, s, frame);
    if (s && (s->ogg || s->oggpath)) { g_aopen_us += (unsigned)(a_us() - t0); g_aopens++; }
}
static void voice_open_(Voice *v, Sample *s, uint32_t frame)
{
    voice_close(v);
    v->s = s;
    v->pos = (uint64_t)frame << 32;
    if (s && s->adpcm) { v->bstart = 0; v->bn = 0; return; }
    if (s && s->at3) {
        v->a = at3_open(s->oggpath, frame);
        if (!v->a) { fprintf(stderr, "[audio] ATRAC3 open failed for '%s'\n", s->name); v->s = NULL; return; }
        v->bstart = frame; v->bn = 0;
        return;
    }
    if (s && (s->ogg || s->oggpath)) {
        int err = 0;
        if ((v->v = dec_take(s))) {
            if (frame) stb_vorbis_seek(v->v, frame);
            v->bstart = frame; v->bn = 0;
            return;
        }
        if (s->oggpath) {
            uint32_t len = 0;
            FILE *f = s->oggpak ? vfs_open_section(s->oggpath, &len, NULL, NULL) : fopen(s->oggpath, "rb");
            if (f) {
                setvbuf(f, NULL, _IOFBF, 32768);   /* few, large memory-stick reads */
                v->v = s->oggpak ? stb_vorbis_open_file_section(f, 1, &err, NULL, len) : stb_vorbis_open_file(f, 1, &err, NULL);
                if (!v->v) fclose(f);
            }
        } else v->v = stb_vorbis_open_memory(s->ogg, (int)s->ogglen, &err, NULL);
        if (!v->v) { fprintf(stderr, "[audio] ogg open failed for '%s' (%d)\n", s->name, err); v->s = NULL; return; }
        if (frame) stb_vorbis_seek(v->v, frame);
        v->bstart = frame; v->bn = 0;
    }
}

/* IMA ADPCM, mono: 4-byte block header (s16 first sample, u8 step index, pad) then nibbles, low first */
static const int16_t ima_step[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
    66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767};
static const int8_t ima_idx[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
static uint32_t adpcm_block(const Sample *s, uint32_t blk, int16_t *out)
{
    size_t o = (size_t)blk * s->balign;
    if (o + 4 > s->adpcmlen) return 0;
    const uint8_t *p = s->adpcm + o, *end = s->adpcm + (o + s->balign > s->adpcmlen ? s->adpcmlen : o + s->balign);
    int pred = (int16_t)(p[0] | p[1] << 8), idx = p[2] > 88 ? 88 : p[2];
    uint32_t n = 0;
    out[n++] = (int16_t)pred;
    for (p += 4; p < end; p++) {
        for (int h = 0; h < 2; h++) {
            int nib = h ? *p >> 4 : *p & 15, st = ima_step[idx], d = st >> 3;
            if (nib & 4) d += st;
            if (nib & 2) d += st >> 1;
            if (nib & 1) d += st >> 2;
            pred += (nib & 8) ? -d : d;
            if (pred > 32767) pred = 32767;
            if (pred < -32768) pred = -32768;
            idx += ima_idx[nib];
            if (idx < 0) idx = 0;
            if (idx > 88) idx = 88;
            out[n++] = (int16_t)pred;
        }
    }
    return n;
}

/* frame idx -> l,r; returns 0 past end */
static int voice_frame(Voice *v, uint32_t idx, int *l, int *r)
{
    Sample *s = v->s;
    if (idx >= s->frames) return 0;
    if (s->adpcm) {
        if (idx < v->bstart || idx >= v->bstart + v->bn) {
            v->bstart = idx / s->spb * s->spb;
            v->bn = adpcm_block(s, idx / s->spb, v->buf);
            if (idx >= v->bstart + v->bn) return 0;
        }
        *l = *r = v->buf[idx - v->bstart];
        return 1;
    }
    if (s->pcm) {
        if (s->chans == 1) *l = *r = s->pcm[idx];
        else { *l = s->pcm[idx * 2]; *r = s->pcm[idx * 2 + 1]; }
        return 1;
    }
    if (s->at3) {
        /* frames come from the stream's ring in order; a pass boundary is the end of the track */
        if (!v->a) return 0;
        while (idx >= v->bstart + v->bn) {
            v->bstart += v->bn; v->bn = 0;
            int why;
            uint32_t got = at3_read(v->a, v->buf, SBUF, &why);
            if (!got) {
                if (why == AT3_BOUNDARY) return 0;
                *l = *r = 0;   /* not decoded yet: silence, the position moves on and the stream catches up */
                return 1;
            }
            v->bn = got;
        }
        uint32_t o = idx - v->bstart;
        *l = v->buf[o * 2]; *r = v->buf[o * 2 + 1];
        return 1;
    }
    if (!v->v) return 0;
    if (idx < v->bstart) { stb_vorbis_seek(v->v, idx); v->bstart = idx; v->bn = 0; }
    while (idx >= v->bstart + v->bn) {
        v->bstart += v->bn;
        uint64_t t0 = a_us();
        int got = stb_vorbis_get_samples_short_interleaved(v->v, 2, v->buf, SBUF * 2);
        g_adec_us += (unsigned)(a_us() - t0);
        v->bn = (uint32_t)(got > 0 ? got : 0);
        if (!v->bn) return 0;
    }
    uint32_t o = idx - v->bstart;
    *l = v->buf[o * 2]; *r = v->buf[o * 2 + 1];
    return 1;
}

/* end-of-track rule (FUN_00449a00); use_queue: queued track may take over this voice */
static void voice_end(Chan *c, Voice *v, int use_queue)
{
    if (!c->is_music) { voice_close(v); return; }
    if (use_queue && c->queued) { Sample *q = c->queued; c->queued = NULL; voice_open(v, q, 0); return; }
    if (c->loop) {
        if (v->a) {   /* the stream already decodes the next pass: carry on from its start */
            at3_skip_pass(v->a);
            v->pos &= 0xffffffffu; v->bstart = v->bn = 0;
        } else if (v->s->ogg || v->s->oggpath) voice_open(v, v->s, 0); else v->pos = 0;
        return;
    }
    voice_close(v);
}

/* one output frame from a voice incl. sample volume; advances */
static int voice_step(Chan *c, Voice *v, int use_queue, int *l, int *r)
{
    *l = *r = 0;
    if (!v->s) return 0;
    uint32_t idx = (uint32_t)(v->pos >> 32);
    if (!voice_frame(v, idx, l, r)) {
        voice_end(c, v, use_queue);
        if (!v->s || !voice_frame(v, (uint32_t)(v->pos >> 32), l, r)) return 0;
    }
    int sv = v->s->vol;
    *l = *l * sv >> 7; *r = *r * sv >> 7;
    v->pos += (uint64_t)v->s->step * c->speed;
    return 1;
}

static int softclip(int x)
{
    if (x > 0x7000) x = 0x8000 - 0x1000000 / (x - 0x6000);
    else if (x < -0x7000) x = 0x1000000 / (0x6000 - x) - 0x8000;
    if (x > 32767) x = 32767;
    if (x < -32768) x = -32768;
    return x;
}

void audio_mix(int16_t *out, int n)
{
    static int32_t *acc; static int cap;
    if (n > cap) { cap = n; acc = realloc(acc, sizeof *acc * 2 * (size_t)cap); }
    memset(acc, 0, sizeof *acc * 2 * (size_t)n);
    audio_lock();
    for (int ci = 0; ci < AUD_CHANNELS; ci++) {
        Chan *c = &g_ch[ci];
        if (!c->speed || (!c->cur.s && !c->inc.s && !c->xlen)) continue;
        int g = g_gvol[c->is_music ? 1 : 0];
        /* crossfade clock: ms = (g_clock + i) * 1000 / g_rate, stepped per sample (no 64-bit division per sample:
           a library call on the PSP's 32-bit CPU) with the same values */
        uint64_t xn = g_clock * 1000;
        uint32_t xq = (uint32_t)(xn / (uint64_t)g_rate), xr = (uint32_t)(xn % (uint64_t)g_rate);
        /* fast path for frames that are ready (ADPCM block or Vorbis buffer decoded, PCM): the same values as
           voice_step, without the call, the 64-bit multiply per frame and the per-frame branches on vol / pan */
        Sample *fs = NULL; uint64_t finc = 0;
        int vfull = c->vol == 128, cv = c->vol, pan = c->pan;
        for (int i = 0; i < n; i++) {
            int l, r;
            if (c->xlen) {
                if (i) { xr += 1000; while (xr >= (uint32_t)g_rate) { xr -= (uint32_t)g_rate; xq++; } }
            } else if (c->cur.s) {
                /* a run of frames that are ready: one tight loop per channel and buffer */
                Voice *v = &c->cur;
                Sample *s = v->s;
                int sv = s->vol;
                if (s != fs) { fs = s; finc = (uint64_t)s->step * c->speed; }
                uint64_t pos = v->pos;
#define MIXF(L_, R_) do { int l_ = (L_), r_ = (R_); \
                    if (vfull) { l_ = l_ * g >> 7; r_ = r_ * g >> 7; } \
                    else { l_ = l_ * cv * g >> 14; r_ = r_ * cv * g >> 14; } \
                    if (pan < 0) r_ = r_ * (pan + 127) / 128; \
                    else if (pan > 0) l_ = l_ * (127 - pan) / 128; \
                    acc[i * 2] += l_; acc[i * 2 + 1] += r_; } while (0)
                if (s->ogg || s->oggpath) {          /* music: frames already decoded */
                    if (v->v || v->a) {
                        uint32_t lo = v->bstart, hi = v->bstart + v->bn;
                        if (hi > s->frames) hi = s->frames;
                        const int16_t *bf = v->buf;
                        for (; i < n; i++) {
                            uint32_t idx = (uint32_t)(pos >> 32);
                            if (idx < lo || idx >= hi) break;
                            uint32_t o = (idx - lo) * 2;
                            MIXF(bf[o] * sv >> 7, bf[o + 1] * sv >> 7);
                            pos += finc;
                        }
                    }
                } else if (s->adpcm) {               /* the decoded ADPCM block */
                    uint32_t lo = v->bstart, hi = v->bstart + v->bn;
                    if (hi > s->frames) hi = s->frames;
                    const int16_t *bf = v->buf;
                    for (; i < n; i++) {
                        uint32_t idx = (uint32_t)(pos >> 32);
                        if (idx < lo || idx >= hi) break;
                        int x = bf[idx - lo] * sv >> 7;
                        MIXF(x, x);
                        pos += finc;
                    }
                } else if (s->pcm) {
                    const int16_t *pc = s->pcm;
                    uint32_t hi = s->frames;
                    if (s->chans == 1) {
                        for (; i < n; i++) {
                            uint32_t idx = (uint32_t)(pos >> 32);
                            if (idx >= hi) break;
                            int x = pc[idx] * sv >> 7;
                            MIXF(x, x);
                            pos += finc;
                        }
                    } else {
                        for (; i < n; i++) {
                            uint32_t idx = (uint32_t)(pos >> 32);
                            if (idx >= hi) break;
                            MIXF(pc[idx * 2] * sv >> 7, pc[idx * 2 + 1] * sv >> 7);
                            pos += finc;
                        }
                    }
                }
#undef MIXF
                v->pos = pos;
                if (i >= n) break;
                /* frame i needs a decode, a loop or the end: the general path below */
            }
            if (c->xlen) {
                int ol, or_, nl, nr;
                voice_step(c, &c->cur, 0, &ol, &or_);
                voice_step(c, &c->inc, 1, &nl, &nr);
                uint32_t t = xq - c->xstart;
                if (t >= c->xlen) {
                    voice_close(&c->cur);
                    c->cur = c->inc;               /* move incoming (decoder too) */
                    memset(&c->inc, 0, sizeof c->inc);
                    c->xlen = 0;
                    l = nl; r = nr;
                } else {
                    if (c->xlen <= 8192) {   /* |n - o| < 2^17, t < 2^13: the product fits 31 bits */
                        l = ol + (nl - ol) * (int)t / (int)c->xlen;
                        r = or_ + (nr - or_) * (int)t / (int)c->xlen;
                    } else {
                        l = ol + (int)((int64_t)(nl - ol) * t / c->xlen);
                        r = or_ + (int)((int64_t)(nr - or_) * t / c->xlen);
                    }
                }
            } else if (!voice_step(c, &c->cur, 1, &l, &r)) {
                if (!c->cur.s) break;   /* ended and nothing follows */
                continue;
            }
            if (vfull) { l = l * g >> 7; r = r * g >> 7; }
            else { l = l * cv * g >> 14; r = r * cv * g >> 14; }
            if (pan < 0) r = r * (pan + 127) / 128;
            else if (pan > 0) l = l * (127 - pan) / 128;
            acc[i * 2] += l; acc[i * 2 + 1] += r;
        }
        if (!c->cur.s && !c->inc.s && !c->xlen && c->is_music && !c->loop && !c->queued) c->is_music = 0;
    }
    {   /* --perf: most Vorbis streams decoded at once since the last report */
        unsigned ns = 0, nc = 0;
        for (int ci = 0; ci < AUD_CHANNELS; ci++) {
            ns += (g_ch[ci].cur.v != NULL) + (g_ch[ci].inc.v != NULL);
            nc += g_ch[ci].cur.s != NULL || g_ch[ci].inc.s != NULL;
        }
        if (ns > g_amix_streams) g_amix_streams = ns;
        if (nc > g_amax_ch) g_amax_ch = nc;
    }
    g_clock += (uint64_t)n;
    audio_unlock();
    for (int i = 0; i < n * 2; i++) out[i] = (int16_t)softclip(acc[i]);
}

void audio_init(int out_rate)
{
    lock_init();
    g_rate = out_rate;
    for (int i = 0; i < AUD_CHANNELS; i++) { g_ch[i].speed = 0x10000; g_ch[i].vol = 128; }
}
int audio_rate(void) { return g_rate; }

/* ---------- loading ---------- */
/* IMA ADPCM mono WAV (tools/package_psp.py): keep the blocks; returns 1 if taken */
static int load_adpcm(Sample *s, uint8_t *d, size_t n)
{
    if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return 0;
    int fmt = 0, ch = 0; uint32_t rate = 0, balign = 0; const uint8_t *data = NULL; uint32_t dlen = 0, fact = 0;
    for (size_t o = 12; o + 8 <= n;) {
        uint32_t len = d[o + 4] | d[o + 5] << 8 | d[o + 6] << 16 | (uint32_t)d[o + 7] << 24;
        const uint8_t *p = d + o + 8;
        if (!memcmp(d + o, "fmt ", 4) && len >= 16) {
            fmt = p[0] | p[1] << 8; ch = p[2] | p[3] << 8;
            rate = p[4] | p[5] << 8 | p[6] << 16 | (uint32_t)p[7] << 24;
            balign = p[12] | p[13] << 8;
        } else if (!memcmp(d + o, "fact", 4) && len >= 4) fact = p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
        else if (!memcmp(d + o, "data", 4)) { data = p; dlen = len; if (o + 8 + len > n) dlen = (uint32_t)(n - o - 8); }
        o += 8 + len + (len & 1);
    }
    if (fmt != 0x11 || ch != 1 || !data || balign < 8) return 0;
    s->spb = 1 + (balign - 4) * 2;
    if (s->spb > SBUF * 2) return 0;
    s->balign = balign;
    s->adpcm = malloc(dlen ? dlen : 1);
    memcpy(s->adpcm, data, dlen);
    s->adpcmlen = dlen;
    s->rate = rate; s->chans = 1;
    uint32_t nb = dlen / balign, tail = dlen % balign;
    s->frames = nb * s->spb + (tail > 4 ? 1 + (tail - 4) * 2 : 0);
    if (fact && fact < s->frames) s->frames = fact;
    return 1;
}

static int16_t *load_wav(const uint8_t *d, size_t n, uint32_t *rate, uint32_t *frames, int *chans)
{
    if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return NULL;
    int fmt = 0, ch = 0, bits = 0;
    const uint8_t *data = NULL; uint32_t dlen = 0;
    for (size_t o = 12; o + 8 <= n;) {
        uint32_t len = d[o + 4] | d[o + 5] << 8 | d[o + 6] << 16 | (uint32_t)d[o + 7] << 24;
        const uint8_t *p = d + o + 8;
        if (!memcmp(d + o, "fmt ", 4) && len >= 16) {
            fmt = p[0] | p[1] << 8; ch = p[2] | p[3] << 8;
            *rate = p[4] | p[5] << 8 | p[6] << 16 | (uint32_t)p[7] << 24;
            bits = p[14] | p[15] << 8;
        } else if (!memcmp(d + o, "data", 4)) { data = p; dlen = len; if (o + 8 + len > n) dlen = (uint32_t)(n - o - 8); }
        o += 8 + len + (len & 1);
    }
    if (!data || (fmt != 1 && fmt != 0xFFFE) || ch < 1 || ch > 2 || (bits != 8 && bits != 16 && bits != 24)) return NULL;
    int bps = bits / 8;
    *frames = dlen / (uint32_t)(bps * ch);
    *chans = ch;
    int16_t *pcm = malloc(sizeof *pcm * (size_t)*frames * (size_t)ch + 2);
    for (uint32_t i = 0; i < *frames * (uint32_t)ch; i++) {
        const uint8_t *q = data + (size_t)i * bps;
        pcm[i] = bits == 8 ? (int16_t)((q[0] - 128) << 8) : bits == 16 ? (int16_t)(q[0] | q[1] << 8) : (int16_t)(q[1] | q[2] << 8);
    }
    return pcm;
}

Sample *audio_find(int music, const char *name)
{
    for (int i = 0; i < MAX_SAMPLES; i++)
        if (g_smp[i] && g_smp[i]->music == music && !strcmp(g_smp[i]->name, name)) return g_smp[i];
    return NULL;
}

static void stop_users(Sample *s)
{
    for (int i = 0; i < AUD_CHANNELS; i++) {
        Chan *c = &g_ch[i];
        if (c->cur.s == s) voice_close(&c->cur);
        if (c->inc.s == s) voice_close(&c->inc);
        if (c->queued == s) c->queued = NULL;
    }
}

static void sample_free(Sample *s)
{
    for (int i = 0; i < DEC_CACHE; i++)   /* a kept decoder of this sample reads its data: drop it first */
        if (g_dec[i].v && g_dec[i].s == s) { stb_vorbis_close(g_dec[i].v); g_dec[i].v = NULL; g_dec[i].s = NULL; }
    free(s->pcm); free(s->ogg); free(s->oggpath); free(s->adpcm); free(s);
}

int audio_delete(int music, const char *name)
{
    audio_lock();
    for (int i = 0; i < MAX_SAMPLES; i++)
        if (g_smp[i] && g_smp[i]->music == music && !strcmp(g_smp[i]->name, name)) {
            stop_users(g_smp[i]);
            sample_free(g_smp[i]);
            g_smp[i] = NULL;
            audio_unlock();
            return 1;
        }
    audio_unlock();
    return 0;
}

static uint8_t vol_byte(double v) { return v <= 0 ? 0 : v >= 1 ? 128 : (uint8_t)lrint(128 * v); }

Sample *audio_load(int music, const char *name, const char *path, double vol)
{
    size_t n;
    Sample *s = calloc(1, sizeof *s);
    snprintf(s->name, sizeof s->name, "%s", name);
    s->music = music;
    s->vol = vol_byte(vol);
    size_t pl = strlen(path);
    if (pl > 4 && !strcmp(path + pl - 4, ".ogg")) {
        /* stream from disk: only the decoder state of playing voices is in RAM */
        uint32_t len = 0, x0 = 0, x1 = 0;
        FILE *f = vfs_open_section(path, &len, &x0, &x1);
        if (f && x0 && x1) {   /* pack index knows the length: nothing to open now */
            fclose(f);
            s->frames = x0; s->rate = x1 & 0xffffff; s->chans = 2;
            s->oggpak = 1;
            if (x1 & 0x40000000u) {   /* tools/package_psp.py --music at3: an ATRAC3 file under the .ogg name */
                s->at3 = 1;
                if (!at3_available()) fprintf(stderr, "[warn] '%s' is ATRAC3 but sceAtrac is not available\n", path);
            }
            s->oggpath = strdup(path);
            goto loaded;
        }
        if (!f) { const char *hp = vfs_exists(path) ? vfs_host_path(path) : vfs_root_rpath(path); f = fopen(hp, "rb"); len = 0; }
        int err = 0;
        stb_vorbis *v = NULL;
        if (f) v = len ? stb_vorbis_open_file_section(f, 1, &err, NULL, len) : stb_vorbis_open_file(f, 1, &err, NULL);
        if (v) {
            stb_vorbis_info inf = stb_vorbis_get_info(v);
            s->rate = inf.sample_rate; s->chans = 2;
            s->frames = stb_vorbis_stream_length_in_samples(v);
            stb_vorbis_close(v);
            s->oggpak = len != 0;
            s->oggpath = strdup(s->oggpak ? path : (vfs_exists(path) ? vfs_host_path(path) : vfs_root_rpath(path)));
            goto loaded;
        }
        if (f && !v) fclose(f);
    }
    uint8_t *d = vfs_read(path, &n);
    if (!d) d = vfs_read_root(path, &n);
    if (!d) { fprintf(stderr, "[warn] Couldn't load audio '%s'\n", path); free(s); return NULL; }
    if (load_adpcm(s, d, n)) { free(d); goto loaded; }
    if (n >= 4 && !memcmp(d, "OggS", 4)) {
        int err;
        stb_vorbis *v = stb_vorbis_open_memory(d, (int)n, &err, NULL);
        if (!v) { fprintf(stderr, "[warn] bad ogg '%s'\n", path); free(d); free(s); return NULL; }
        stb_vorbis_info inf = stb_vorbis_get_info(v);
        s->rate = inf.sample_rate; s->chans = 2;
        s->frames = stb_vorbis_stream_length_in_samples(v);
        stb_vorbis_close(v);
        s->ogg = d; s->ogglen = n;
    } else {
        s->pcm = load_wav(d, n, &s->rate, &s->frames, &s->chans);
        free(d);
        if (!s->pcm) { fprintf(stderr, "[warn] unsupported audio '%s'\n", path); free(s); return NULL; }
    }
loaded:
    s->step = (uint32_t)((uint64_t)65536 * s->rate / (uint64_t)g_rate);
    audio_lock();
    Sample *old = NULL; int slot = -1;
    for (int i = 0; i < MAX_SAMPLES; i++) {
        if (g_smp[i] && g_smp[i]->music == music && !strcmp(g_smp[i]->name, name)) { old = g_smp[i]; slot = i; break; }
        if (!g_smp[i] && slot < 0) slot = i;
    }
    if (old) { stop_users(old); sample_free(old); }
    if (slot >= 0) g_smp[slot] = s; else { sample_free(s); s = NULL; }
    audio_unlock();
    return s;
}

void audio_set_global(int music, int v) { g_gvol[music ? 1 : 0] = v; }
int audio_get_global(int music) { return g_gvol[music ? 1 : 0]; }

/* ---------- channel control ---------- */
static uint32_t remaining(Chan *c)
{
    Voice *v = &c->cur;
    if (!v->s) return 0;
    uint32_t i = (uint32_t)(v->pos >> 32);
    return i < v->s->frames ? v->s->frames - i : 0;
}
static int idle(Chan *c) { return !c->cur.s && !c->inc.s && !c->xlen; }

/* FUN_004490a0 */
static int pick_channel(void)
{
    for (int i = 0; i < AUD_CHANNELS; i++) if (idle(&g_ch[i]) && !g_ch[i].is_music) return i;
    for (int i = 0; i < AUD_CHANNELS; i++) if (idle(&g_ch[i])) return i;
    int best = -1; uint32_t br = 0;
    for (int i = 0; i < AUD_CHANNELS; i++)
        if (!g_ch[i].is_music && (best < 0 || remaining(&g_ch[i]) < br)) { best = i; br = remaining(&g_ch[i]); }
    return best;
}

static void chan_clear(Chan *c)
{
    voice_close(&c->cur); voice_close(&c->inc);
    c->xlen = 0; c->queued = NULL;
}

int audio_sfx(Sample *s, int ch, int vol, int pan, uint32_t speed)
{
    audio_lock();
    if (ch < 0 || ch >= AUD_CHANNELS) ch = pick_channel();
    if (ch >= 0) {
        Chan *c = &g_ch[ch];
        chan_clear(c);
        c->is_music = 0; c->loop = 0;
        c->vol = vol; c->pan = pan; c->speed = speed;
        voice_open(&c->cur, s, 0);
    }
    audio_unlock();
    return ch;
}

void audio_music_stop_all(void)
{
    audio_lock();
    for (int i = 0; i < AUD_CHANNELS; i++) if (g_ch[i].is_music) { chan_clear(&g_ch[i]); g_ch[i].is_music = 0; }
    audio_unlock();
}

static uint32_t voice_index(Voice *v) { return v->s ? (uint32_t)(v->pos >> 32) : 0; }

int audio_music(Sample *s, int ch, int loop, double fade, int sync, double start)
{
    host_trace_arm("music");
    host_trace("music %s ch%d fade %d", s ? s->name : "-", ch, (int)fade);
    audio_lock();
    if (ch < 0 || ch >= AUD_CHANNELS) ch = pick_channel();
    if (ch < 0) { audio_unlock(); return -1; }
    Chan *c = &g_ch[ch];
    if (!c->is_music) { c->speed = 0x10000; c->vol = 128; c->pan = 0; }
    c->is_music = 1; c->loop = loop; c->queued = NULL;
    uint32_t off = 0;
    if (s) {
        uint64_t o = (uint64_t)(start * s->rate);
        if (sync == -1) o += voice_index(&c->cur);
        else if (sync >= 0 && sync < AUD_CHANNELS) {
            Chan *k = &g_ch[sync];
            o += k->xlen ? voice_index(&k->inc) : voice_index(&k->cur);
        }
        off = s->frames ? (uint32_t)(o % s->frames) : 0;
    }
    if (fade <= 0) {
        chan_clear(c);
        if (s) voice_open(&c->cur, s, off);
    } else {
        if (c->xlen) {                      /* already fading: incoming becomes the outgoing */
            voice_close(&c->cur);
            c->cur = c->inc;
            memset(&c->inc, 0, sizeof c->inc);
        }
        voice_open(&c->inc, s, off);
        c->xlen = (uint32_t)lrint(fade * 1000);
        if (!c->xlen) c->xlen = 1;
        c->xstart = now_ms();
    }
    audio_unlock();
    return ch;
}

int audio_nxtmusic(Sample *s, int ch, int loop)
{
    audio_lock();
    if (ch < 0) {
        for (int i = 0; i < AUD_CHANNELS; i++) if (g_ch[i].is_music) { ch = i; break; }
    }
    int r;
    if (ch >= 0 && ch < AUD_CHANNELS && g_ch[ch].is_music) {
        g_ch[ch].queued = s; g_ch[ch].loop = loop; r = ch;
    } else {
        r = audio_music(s, ch, 0, 0, -2, 0);
    }
    audio_unlock();
    return r;
}

void audio_chnl_set(int ch, int what, int v)
{
    if (ch < 0 || ch >= AUD_CHANNELS) return;
    audio_lock();
    Chan *c = &g_ch[ch];
    if (what == 0) c->vol = v;
    else if (what == 1) c->pan = v;
    else c->speed = (uint32_t)v;
    audio_unlock();
}

double audio_chnlprog(int ch)
{
    if (ch < 0 || ch >= AUD_CHANNELS) return 0;
    audio_lock();
    Chan *c = &g_ch[ch];
    Voice *v = c->cur.s ? &c->cur : &c->inc;
    double r = v->s ? (double)v->pos / 4294967296.0 / v->s->rate : 0;
    audio_unlock();
    return r;
}
