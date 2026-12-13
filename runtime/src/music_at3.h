/* Music as ATRAC3 on the PSP: sceAtrac decodes on the Media Engine, so the main CPU no longer decodes Vorbis
   while the mixer holds the audio lock. A track is streamed from the pack file; the audio thread decodes ahead
   into a PCM ring outside the lock (at3_service) and the mixer only copies from it (at3_read).
   PSP only: elsewhere at3_available() is 0 and music stays Vorbis. */
#pragma once
#include <stdint.h>

typedef struct At3 At3;

enum { AT3_UNDERRUN = 0, AT3_BOUNDARY = 1 };   /* at3_read with 0 frames: not decoded yet / end of one pass */

int at3_available(void);
/* pack entry 'name' (a RIFF ATRAC3 file) from sample 'frame'; the stream loops by itself (a boundary marks each
   end of the track). Call with the audio lock held. NULL on failure. */
At3 *at3_open(const char *name, uint32_t frame);
/* up to max stereo frames into dst; 0 with *why = AT3_BOUNDARY at the end of a pass (consumed), AT3_UNDERRUN if
   the audio thread has not decoded that far yet. Audio lock held. */
uint32_t at3_read(At3 *a, int16_t *dst, uint32_t max, int *why);
/* drop what is left of the current pass (track shorter than the frame count said, or ended early) */
void at3_skip_pass(At3 *a);
/* stop: freed by the audio thread. Audio lock held. */
void at3_close(At3 *a);
/* audio thread, before each mix, without the audio lock: decode ahead, free closed streams */
void at3_service(void);
/* --perf */
extern unsigned g_aat3_us, g_aat3_under;
