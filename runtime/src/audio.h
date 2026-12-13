/* Sugar audio: 16 shared channels, nearest-neighbour variable-rate mixer. Spec: docs/api/input_audio.md part 2 */
#ifndef AUDIO_H
#define AUDIO_H
#include <stdint.h>
#include <stddef.h>

#define AUD_CHANNELS 16

typedef struct Sample {
    char name[64];
    int music;               /* registry: 0 = sfx, 1 = music */
    uint32_t rate, frames;
    int chans;               /* 1 or 2 */
    uint8_t vol;             /* per-sample 0..128 */
    int16_t *pcm;            /* in-memory PCM (wav), or NULL */
    uint8_t *ogg; size_t ogglen;  /* compressed in memory, decoded per voice (unused when streamed from a file) */
    char *oggpath;           /* OGG streamed from disk per voice: archive name if oggpak, else host path */
    int oggpak;
    int at3;                 /* PSP: the pack entry is ATRAC3 (decoded on the Media Engine, music_at3.c) */
    uint8_t *adpcm; size_t adpcmlen; /* IMA ADPCM WAV blocks, decoded per voice */
    uint32_t balign, spb;    /* ADPCM block bytes / samples per block (mono) */
    uint32_t step;           /* 16.16 = 65536*rate/out_rate */
} Sample;

void audio_init(int out_rate);
int  audio_rate(void);
/* out: interleaved stereo s16, n frames. Call from the platform's audio thread (takes the lock). */
void audio_mix(int16_t *out, int n);
void audio_lock(void);
void audio_unlock(void);

Sample *audio_load(int music, const char *name, const char *path, double vol);
Sample *audio_find(int music, const char *name);
int  audio_delete(int music, const char *name);
void audio_set_global(int music, int vol128);
int  audio_get_global(int music);

int  audio_sfx(Sample *s, int ch, int vol, int pan, uint32_t speed);
void audio_music_stop_all(void);
int  audio_music(Sample *s, int ch, int loop, double fade, int sync, double start);
int  audio_nxtmusic(Sample *s, int ch, int loop);
void audio_chnl_set(int ch, int what, int v);   /* what: 0 volume, 1 pan, 2 speed */
double audio_chnlprog(int ch);
#endif
