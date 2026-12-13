/* Music as ATRAC3 on the PSP, decoded by sceAtrac on the Media Engine. See music_at3.h. */
#include "music_at3.h"
unsigned g_aat3_us, g_aat3_under;

#ifndef __PSP__
int at3_available(void) { return 0; }
At3 *at3_open(const char *name, uint32_t frame) { (void)name; (void)frame; return 0; }
uint32_t at3_read(At3 *a, int16_t *dst, uint32_t max, int *why) { (void)a; (void)dst; (void)max; *why = AT3_BOUNDARY; return 0; }
void at3_skip_pass(At3 *a) { (void)a; }
void at3_close(At3 *a) { (void)a; }
void at3_service(void) {}
#else
#include <pspkernel.h>
#include <pspthreadman.h>
#include <psputility.h>
#include <pspatrac3.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "vfs.h"

#define FBUF (32 * 1024)   /* compressed data buffer per stream (~2 s of LP2) */
#define RING 8192          /* decoded stereo frames per stream (power of two, ~190 ms at 44.1 kHz) */
#define AHEAD 6144         /* the audio thread keeps this many frames decoded */
#define NBND 8
#define ATRAC_ERROR_ALL_DATA_DECODED 0x80630024

struct At3 {
    At3 *next;
    int id;
    FILE *f;
    uint32_t base, len;          /* the track's section of the pack file */
    uint8_t *buf;                /* FBUF bytes, 64-aligned */
    int16_t *ring;               /* RING stereo frames */
    uint32_t head, tail;         /* frames read by the mixer / decoded (free-running counters) */
    uint32_t bnd[NBND], bh, bt;  /* ring positions where a pass of the track ends (queue) */
    int skip;                    /* drop decoded frames up to the end of the current pass */
    int at_bnd;                  /* the mixer just read a pass boundary */
    volatile int dead;           /* closed by the voice: freed by the audio thread */
    int failed;                  /* decoder error: no more frames, ends like a finished pass */
};

static At3 *g_list;
static int g_ok = -1;
static SceLwMutexWorkarea g_amx;   /* one sceAtrac call at a time (game thread opens, audio thread decodes) */

int at3_available(void)
{
    if (g_ok < 0) {
        int r1 = sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC), r2 = sceUtilityLoadModule(PSP_MODULE_AV_ATRAC3PLUS);
        const int loaded = (int)0x80020139;   /* already loaded */
        g_ok = (r1 >= 0 || r1 == loaded) && (r2 >= 0 || r2 == loaded);
        if (g_ok) sceKernelCreateLwMutex(&g_amx, "atrac", PSP_LW_MUTEX_ATTR_RECURSIVE, 0, NULL);
        fprintf(stderr, "[audio] ATRAC3 music %s (avcodec %#x, atrac %#x)\n", g_ok ? "on" : "off", r1, r2);
    }
    return g_ok;
}

static void amx_lock(void) { sceKernelLockLwMutex(&g_amx, 1, NULL); }
static void amx_unlock(void) { sceKernelUnlockLwMutex(&g_amx, 1); }

static uint32_t file_read(At3 *a, uint32_t off, uint8_t *dst, uint32_t n)
{
    if (off >= a->len) return 0;
    if (n > a->len - off) n = a->len - off;
    if (fseek(a->f, (long)(a->base + off), SEEK_SET)) return 0;
    return (uint32_t)fread(dst, 1, n, a->f);
}

/* hand the decoder more of the file if it has room */
static void feed(At3 *a)
{
    u8 *wp; u32 avail = 0, roff = 0;
    if (sceAtracGetStreamDataInfo(a->id, &wp, &avail, &roff) < 0 || !avail) return;
    uint32_t n = file_read(a, roff, wp, avail);
    if (n) sceAtracAddStreamData(a->id, n);
}

/* restart decoding at sample s (seek, or the next pass of the loop) */
static int reset_to(At3 *a, uint32_t s)
{
    PspBufferInfo bi;
    memset(&bi, 0, sizeof bi);
    if (sceAtracGetBufferInfoForReseting(a->id, s, &bi) < 0) return -1;
    uint32_t n = bi.uiWritableByteFirstBuf ? file_read(a, bi.uiReadPositionFirstBuf, bi.pucWritePositionFirstBuf,
                                                       bi.uiWritableByteFirstBuf) : 0;
    return sceAtracResetPlayPosition(a->id, s, n, 0) < 0 ? -1 : 0;
}

/* decode one ATRAC3 frame (1024 samples) into the ring; caller holds g_amx. 0 = ok, 1 = pass ended, -1 = error */
static int decode_one(At3 *a)
{
    static int16_t out[1024 * 2] __attribute__((aligned(64)));
    int n = 0, end = 0, remain = 0;
    feed(a);
    int r = sceAtracDecodeData(a->id, (u16 *)out, &n, &end, &remain);
    if (r < 0 && (unsigned)r != ATRAC_ERROR_ALL_DATA_DECODED) return -1;
    if (r < 0) { n = 0; end = 1; }
    if (!a->skip) {
        for (int i = 0; i < n; i++) {
            uint32_t k = (a->tail + (uint32_t)i) & (RING - 1);
            a->ring[k * 2] = out[i * 2]; a->ring[k * 2 + 1] = out[i * 2 + 1];
        }
        a->tail += (uint32_t)n;
    }
    if (!end) return 0;
    if (a->skip) a->skip = 0;                                       /* the mixer already moved to the next pass */
    else if (a->bt - a->bh < NBND) a->bnd[a->bt++ % NBND] = a->tail;
    return reset_to(a, 0) < 0 ? -1 : 1;
}

static void at3_free(At3 *a)
{
    if (a->id >= 0) { amx_lock(); sceAtracReleaseAtracID(a->id); amx_unlock(); }
    if (a->f) fclose(a->f);
    free(a->buf); free(a->ring); free(a);
}

At3 *at3_open(const char *name, uint32_t frame)
{
    if (!at3_available()) return NULL;
    uint32_t len = 0;
    FILE *f = vfs_open_section(name, &len, NULL, NULL);
    if (!f) return NULL;
    At3 *a = calloc(1, sizeof *a);
    if (!a) { fclose(f); return NULL; }
    a->id = -1; a->f = f; a->len = len; a->base = (uint32_t)ftell(f);
    a->buf = memalign(64, FBUF);
    a->ring = malloc(RING * 4);
    if (!a->buf || !a->ring) { at3_free(a); return NULL; }
    uint32_t n = file_read(a, 0, a->buf, FBUF);
    amx_lock();
    a->id = sceAtracSetHalfwayBufferAndGetID(a->buf, n, FBUF);
    if (a->id < 0) {
        amx_unlock();
        fprintf(stderr, "[audio] ATRAC3 '%s': sceAtracSetHalfwayBufferAndGetID %#x\n", name, a->id);
        at3_free(a);
        return NULL;
    }
    if (frame && reset_to(a, frame) < 0) fprintf(stderr, "[audio] ATRAC3 '%s': seek to %u failed\n", name, (unsigned)frame);
    /* the first frames now, so the track starts without a gap (a smaller first read and one frame: underruns in
       PPSSPP, and the open was hardly quicker) */
    for (int i = 0; i < 2; i++) if (decode_one(a) < 0) { a->failed = 1; break; }
    amx_unlock();
    a->next = g_list; g_list = a;   /* caller holds the audio lock */
    return a;
}

uint32_t at3_read(At3 *a, int16_t *dst, uint32_t max, int *why)
{
    uint32_t avail = a->tail - a->head;
    if (a->bh != a->bt) {
        uint32_t b = a->bnd[a->bh % NBND] - a->head;
        if (!b) { a->bh++; a->at_bnd = 1; *why = AT3_BOUNDARY; return 0; }
        if (avail > b) avail = b;
    }
    if (!avail) {
        if (a->failed) { *why = AT3_BOUNDARY; return 0; }
        *why = AT3_UNDERRUN; g_aat3_under++; return 0;
    }
    if (avail > max) avail = max;
    a->at_bnd = 0;
    for (uint32_t i = 0; i < avail; i++) {
        uint32_t k = (a->head + i) & (RING - 1);
        dst[i * 2] = a->ring[k * 2]; dst[i * 2 + 1] = a->ring[k * 2 + 1];
    }
    a->head += avail;
    return avail;
}

void at3_skip_pass(At3 *a)
{
    if (a->failed) return;
    if (a->at_bnd) { a->at_bnd = 0; return; }   /* already at the start of the next pass */
    if (a->bh != a->bt) { a->head = a->bnd[a->bh % NBND]; a->bh++; return; }
    a->head = a->tail;   /* this pass is still being decoded: drop it as it comes */
    a->skip = 1;
}

void at3_close(At3 *a) { if (a) a->dead = 1; }

void at3_service(void)
{
    if (g_ok <= 0) return;
    uint64_t t0 = sceKernelGetSystemTimeWide();
    audio_lock();
    At3 **pp = &g_list, *live[8], *gone = NULL;
    int nl = 0;
    while (*pp) {   /* unlink closed streams (freed below, outside the lock); collect live ones */
        At3 *a = *pp;
        if (a->dead) { *pp = a->next; a->next = gone; gone = a; continue; }
        if (nl < 8) live[nl++] = a;
        pp = &a->next;
    }
    audio_unlock();
    while (gone) { At3 *n = gone->next; at3_free(gone); gone = n; }
    /* outside the audio lock: the game thread can call the audio API while the ME decodes. Only this thread
       writes ring tails and only the mixer (also this thread) moves heads, so no lock is needed for the rings. */
    for (int i = 0; i < nl; i++) {
        At3 *a = live[i];
        for (int k = 0; k < 6 && a->tail - a->head < AHEAD && !a->dead && !a->failed; k++) {
            amx_lock();
            int r = decode_one(a);
            amx_unlock();
            if (r < 0) { a->failed = 1; fprintf(stderr, "[audio] ATRAC3 decode error: track stopped\n"); break; }
        }
    }
    g_aat3_us += (unsigned)(sceKernelGetSystemTimeWide() - t0);
}
#endif
