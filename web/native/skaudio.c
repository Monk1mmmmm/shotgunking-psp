/* skaudio: the audio steps of the PSP packaging, for the browser converter (built to WebAssembly with
 * Emscripten, see web/build_site.py) and natively for tests. Replaces the ffmpeg calls of
 * tools/package_psp.py with the same targets:
 *
 *   skaudio sfx   IN.wav OUT.wav                 any PCM WAV -> mono 22050 Hz IMA ADPCM WAV, 1024-byte blocks
 *                                                (2041 samples), the format runtime/src/audio.c load_adpcm reads
 *   skaudio music IN.ogg OUT.ogg RATE QUALITY    Ogg Vorbis -> Ogg Vorbis at RATE Hz, VBR quality QUALITY
 *                                                (ffmpeg -q:a scale, 0..10; package_psp.py uses 32000 and 2)
 *   skaudio clip  IN.ogg OUT.wav START SECONDS FADE
 *                                                a stretch of an Ogg Vorbis file as 44100 Hz stereo 16-bit WAV
 *                                                with a 0.3 s fade-in and a FADE s fade-out: the input of the
 *                                                ATRAC3 encoder for the XMB music (SND0.AT3)
 *   skaudio track IN.ogg OUT.wav                 the whole track as 44100 Hz stereo 16-bit WAV, no fades: the input
 *                                                of the ATRAC3 encoder for the in-game music
 *
 * Decoding: stb_vorbis (third_party/stb). Encoding: libvorbis + libogg (fetched by web/build_site.py).
 * Exit code 0 on success, 1 with a message on stderr otherwise. main() can be called again (Emscripten
 * callMain): no state is kept between calls.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vorbis/vorbisenc.h>

#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_STDIO
#include "stb_vorbis.c"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    float *s;      /* interleaved */
    size_t frames;
    int ch, rate;
} Pcm;

static int fail(const char *what, const char *path)
{
    fprintf(stderr, "skaudio: %s%s%s\n", what, path ? ": " : "", path ? path : "");
    return 1;
}

static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(len > 0 ? (size_t)len : 1);
    if (d && fread(d, 1, (size_t)len, f) != (size_t)len) { free(d); d = NULL; }
    fclose(f);
    *n = (size_t)len;
    return d;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

/* ---------------------------------------------------------------- input */
static int load_wav(const uint8_t *d, size_t n, Pcm *out)
{
    if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return 0;
    int fmt = 0, ch = 0, bits = 0, rate = 0;
    const uint8_t *data = NULL;
    size_t dlen = 0;
    for (size_t o = 12; o + 8 <= n;) {
        uint32_t len = rd32(d + o + 4);
        const uint8_t *p = d + o + 8;
        if (!memcmp(d + o, "fmt ", 4) && len >= 16) {
            fmt = rd16(p); ch = rd16(p + 2); rate = (int)rd32(p + 4); bits = rd16(p + 14);
            if (fmt == 0xFFFE && len >= 26) fmt = rd16(p + 24);   /* extensible: sub-format GUID's first word */
        } else if (!memcmp(d + o, "data", 4)) {
            data = p;
            dlen = o + 8 + len > n ? n - o - 8 : len;
        }
        o += 8 + (size_t)len + (len & 1);
    }
    int bps = bits / 8;
    if (!data || ch < 1 || rate < 1000 || bps < 1 || bps > 4) return 0;
    if (!(fmt == 1 || (fmt == 3 && bits == 32))) return 0;
    size_t frames = dlen / ((size_t)bps * ch);
    float *s = malloc((frames * ch + 1) * sizeof(float));
    if (!s) return 0;
    for (size_t i = 0; i < frames * ch; i++) {
        const uint8_t *p = data + i * bps;
        float v;
        if (fmt == 3) { uint32_t u = rd32(p); memcpy(&v, &u, 4); }
        else if (bps == 1) v = (p[0] - 128) / 128.0f;
        else if (bps == 2) v = (int16_t)rd16(p) / 32768.0f;
        else if (bps == 3) v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.0f;
        else v = (int32_t)rd32(p) / 2147483648.0f;
        s[i] = v;
    }
    out->s = s; out->frames = frames; out->ch = ch; out->rate = rate;
    return 1;
}

static int load_ogg(const uint8_t *d, size_t n, Pcm *out)
{
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_memory(d, (int)n, &err, NULL);
    if (!v) return 0;
    stb_vorbis_info info = stb_vorbis_get_info(v);
    int ch = info.channels;
    size_t cap = 1 << 16, frames = 0;
    float *s = malloc(cap * ch * sizeof(float));
    for (;;) {
        if (frames + 4096 > cap) {
            cap *= 2;
            float *t = realloc(s, cap * ch * sizeof(float));
            if (!t) { free(s); stb_vorbis_close(v); return 0; }
            s = t;
        }
        int got = stb_vorbis_get_samples_float_interleaved(v, ch, s + frames * ch, 4096 * ch);
        if (got <= 0) break;
        frames += (size_t)got;
    }
    stb_vorbis_close(v);
    out->s = s; out->frames = frames; out->ch = ch; out->rate = (int)info.sample_rate;
    return 1;
}

/* ---------------------------------------------------------------- resampling */
static long gcd(long a, long b) { while (b) { long t = a % b; a = b; b = t; } return a; }

static double bessel_i0(double x)
{
    double s = 1, t = 1;
    for (int k = 1; k < 30; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
    return s;
}

/* Windowed-sinc (Kaiser, beta 8) polyphase resampler, 32 taps at the narrower rate; output frames =
 * round(frames * rout / rin). Same channel count. */
static Pcm resample(const Pcm *in, int rout)
{
    Pcm o = {0};
    o.ch = in->ch; o.rate = rout;
    if (in->rate == rout) {
        o.frames = in->frames;
        o.s = malloc((in->frames * in->ch + 1) * sizeof(float));
        memcpy(o.s, in->s, in->frames * in->ch * sizeof(float));
        return o;
    }
    long g = gcd(in->rate, rout), up = rout / g, down = in->rate / g;
    double scale = rout < in->rate ? (double)rout / in->rate : 1.0;   /* cutoff relative to input Nyquist */
    double cutoff = 0.95 * scale;
    int half = (int)ceil(16 / scale);   /* taps each side, in input samples */
    int taps = 2 * half;
    double beta = 8.0, i0b = bessel_i0(beta);
    /* phases: output i sits at input position i*down/up = base + (i*down % up)/up */
    float *tab = malloc((size_t)up * taps * sizeof(float));
    for (long ph = 0; ph < up; ph++) {
        double frac = (double)ph / up;
        double sum = 0;
        for (int k = 0; k < taps; k++) {
            double x = (k - half + 1) - frac;   /* input tap offset from the output position */
            double sinc = x == 0 ? 1 : sin(M_PI * cutoff * x) / (M_PI * cutoff * x);
            double w = x / half;
            double win = fabs(w) >= 1 ? 0 : bessel_i0(beta * sqrt(1 - w * w)) / i0b;
            tab[ph * taps + k] = (float)(cutoff * sinc * win);
            sum += tab[ph * taps + k];
        }
        for (int k = 0; k < taps; k++) tab[ph * taps + k] = (float)(tab[ph * taps + k] / sum * 1.0);
    }
    o.frames = (size_t)((in->frames * (double)rout) / in->rate + 0.5);
    o.s = malloc((o.frames * o.ch + 1) * sizeof(float));
    for (size_t i = 0; i < o.frames; i++) {
        long long pos = (long long)i * down;
        long base = (long)(pos / up), ph = (long)(pos % up);
        const float *h = tab + ph * taps;
        for (int c = 0; c < o.ch; c++) {
            float acc = 0;
            for (int k = 0; k < taps; k++) {
                long j = base + k - half + 1;
                if (j >= 0 && (size_t)j < in->frames) acc += in->s[(size_t)j * in->ch + c] * h[k];
            }
            o.s[i * o.ch + c] = acc;
        }
    }
    free(tab);
    return o;
}

static int16_t to16(float v)
{
    float x = v * 32768.0f;
    x = x < 0 ? x - 0.5f : x + 0.5f;
    if (x > 32767) return 32767;
    if (x < -32768) return -32768;
    return (int16_t)x;
}

/* ---------------------------------------------------------------- sfx: IMA ADPCM */
static const int16_t ima_step[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
    66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767};
static const int8_t ima_idx[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

/* the decoder's step (runtime/src/audio.c adpcm_block), so the encoder tracks exactly what is heard */
static int ima_apply(int *pred, int *idx, int nib)
{
    int st = ima_step[*idx], d = st >> 3;
    if (nib & 4) d += st;
    if (nib & 2) d += st >> 1;
    if (nib & 1) d += st >> 2;
    int p = *pred + ((nib & 8) ? -d : d);
    if (p > 32767) p = 32767;
    if (p < -32768) p = -32768;
    *pred = p;
    *idx += ima_idx[nib];
    if (*idx < 0) *idx = 0;
    if (*idx > 88) *idx = 88;
    return p;
}

static int ima_nibble(int pred, int idx, int sample)
{
    int best = 0, berr = 1 << 30;
    for (int nib = 0; nib < 16; nib++) {
        int p = pred, i = idx;
        int e = abs(ima_apply(&p, &i, nib) - sample);
        if (e < berr) { berr = e; best = nib; }
    }
    return best;
}

#define SFX_RATE 22050
#define SFX_BLOCK 1024
#define SFX_SPB (1 + (SFX_BLOCK - 4) * 2)

static int cmd_sfx(const char *src, const char *dst)
{
    size_t n;
    uint8_t *d = read_file(src, &n);
    if (!d) return fail("cannot read", src);
    Pcm in;
    if (!load_wav(d, n, &in)) { free(d); return fail("not a PCM WAV file", src); }
    free(d);
    if (in.ch > 1) {   /* downmix: average of the channels */
        for (size_t i = 0; i < in.frames; i++) {
            float a = 0;
            for (int c = 0; c < in.ch; c++) a += in.s[i * in.ch + c];
            in.s[i] = a / in.ch;
        }
        in.ch = 1;
    }
    Pcm m = resample(&in, SFX_RATE);
    free(in.s);
    size_t blocks = (m.frames + SFX_SPB - 1) / SFX_SPB;
    if (!blocks) blocks = 1;
    size_t dlen = blocks * SFX_BLOCK, hdr = 12 + 8 + 20 + 8 + 4 + 8;
    uint8_t *o = calloc(hdr + dlen, 1);
    memcpy(o, "RIFF", 4); wr32(o + 4, (uint32_t)(hdr + dlen - 8)); memcpy(o + 8, "WAVE", 4);
    uint8_t *f = o + 12;
    memcpy(f, "fmt ", 4); wr32(f + 4, 20);
    wr16(f + 8, 0x11); wr16(f + 10, 1); wr32(f + 12, SFX_RATE);
    wr32(f + 16, (uint32_t)((uint64_t)SFX_RATE * SFX_BLOCK / SFX_SPB)); wr16(f + 20, SFX_BLOCK); wr16(f + 22, 4);
    wr16(f + 24, 2); wr16(f + 26, SFX_SPB);
    f += 28;
    memcpy(f, "fact", 4); wr32(f + 4, 4); wr32(f + 8, (uint32_t)m.frames);
    f += 12;
    memcpy(f, "data", 4); wr32(f + 4, (uint32_t)dlen);
    uint8_t *p = f + 8;
    int idx = 0;
    size_t i = 0;
    for (size_t b = 0; b < blocks; b++) {
        uint8_t *blk = p + b * SFX_BLOCK;
        int pred = i < m.frames ? to16(m.s[i]) : 0;
        i++;
        wr16(blk, (uint16_t)(int16_t)pred); blk[2] = (uint8_t)idx; blk[3] = 0;
        for (int k = 0; k < (SFX_BLOCK - 4) * 2; k++, i++) {
            int s = i < m.frames ? to16(m.s[i]) : 0;
            int nib = ima_nibble(pred, idx, s);
            ima_apply(&pred, &idx, nib);
            blk[4 + k / 2] |= (uint8_t)(k & 1 ? nib << 4 : nib);
        }
    }
    free(m.s);
    FILE *out = fopen(dst, "wb");
    if (!out) { free(o); return fail("cannot write", dst); }
    fwrite(o, 1, hdr + dlen, out);
    fclose(out);
    free(o);
    return 0;
}

/* ---------------------------------------------------------------- music: Vorbis */
static uint32_t fnv(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static int cmd_music(const char *src, const char *dst, int rate, float q)
{
    size_t n;
    uint8_t *d = read_file(src, &n);
    if (!d) return fail("cannot read", src);
    Pcm in;
    if (!load_ogg(d, n, &in)) { free(d); return fail("not an Ogg Vorbis file", src); }
    free(d);
    Pcm m = resample(&in, rate);
    free(in.s);
    FILE *out = fopen(dst, "wb");
    if (!out) { free(m.s); return fail("cannot write", dst); }

    vorbis_info vi;
    vorbis_comment vc;
    vorbis_dsp_state vd;
    vorbis_block vb;
    ogg_stream_state os;
    ogg_page og;
    ogg_packet op, oc, ocb;
    vorbis_info_init(&vi);
    if (vorbis_encode_init_vbr(&vi, m.ch, rate, q / 10.0f)) {
        free(m.s); fclose(out);
        return fail("vorbis encoder setup failed", dst);
    }
    vorbis_comment_init(&vc);
    vorbis_comment_add_tag(&vc, "ENCODER", "shotgunking-psp skaudio");
    vorbis_analysis_init(&vd, &vi);
    vorbis_block_init(&vd, &vb);
    ogg_stream_init(&os, (int)(fnv(src) & 0x7fffffff));   /* stable serial: same input, same output */
    vorbis_analysis_headerout(&vd, &vc, &op, &oc, &ocb);
    ogg_stream_packetin(&os, &op);
    ogg_stream_packetin(&os, &oc);
    ogg_stream_packetin(&os, &ocb);
    while (ogg_stream_flush(&os, &og)) { fwrite(og.header, 1, og.header_len, out); fwrite(og.body, 1, og.body_len, out); }
    size_t pos = 0;
    int eos = 0;
    while (!eos) {
        size_t chunk = m.frames - pos < 1024 ? m.frames - pos : 1024;
        if (chunk) {
            float **buf = vorbis_analysis_buffer(&vd, (int)chunk);
            for (size_t i = 0; i < chunk; i++)
                for (int c = 0; c < m.ch; c++) buf[c][i] = m.s[(pos + i) * m.ch + c];
            vorbis_analysis_wrote(&vd, (int)chunk);
            pos += chunk;
        } else {
            vorbis_analysis_wrote(&vd, 0);
        }
        while (vorbis_analysis_blockout(&vd, &vb) == 1) {
            vorbis_analysis(&vb, NULL);
            vorbis_bitrate_addblock(&vb);
            while (vorbis_bitrate_flushpacket(&vd, &op)) {
                ogg_stream_packetin(&os, &op);
                while (!eos && ogg_stream_pageout(&os, &og)) {
                    fwrite(og.header, 1, og.header_len, out);
                    fwrite(og.body, 1, og.body_len, out);
                    if (ogg_page_eos(&og)) eos = 1;
                }
            }
        }
        if (!chunk && !eos) {   /* everything flushed but no EOS page yet */
            while (ogg_stream_flush(&os, &og)) {
                fwrite(og.header, 1, og.header_len, out); fwrite(og.body, 1, og.body_len, out);
                if (ogg_page_eos(&og)) eos = 1;
            }
            eos = 1;
        }
    }
    ogg_stream_clear(&os);
    vorbis_block_clear(&vb);
    vorbis_dsp_clear(&vd);
    vorbis_comment_clear(&vc);
    vorbis_info_clear(&vi);
    fclose(out);
    free(m.s);
    return 0;
}

/* ---------------------------------------------------------------- clip for SND0 */
static int cmd_clip_(const char *src, const char *dst, double start, double secs, double fade, double fade_in)
{
    size_t n;
    uint8_t *d = read_file(src, &n);
    if (!d) return fail("cannot read", src);
    Pcm in;
    if (!load_ogg(d, n, &in)) { free(d); return fail("not an Ogg Vorbis file", src); }
    free(d);
    size_t s0 = (size_t)(start * in.rate), len = (size_t)(secs * in.rate);
    if (s0 > in.frames) s0 = in.frames;
    if (s0 + len > in.frames) len = in.frames - s0;
    Pcm cut = {malloc((len * 2 + 1) * sizeof(float)), len, 2, in.rate};
    for (size_t i = 0; i < len; i++)
        for (int c = 0; c < 2; c++)   /* mono -> both sides; more than 2 channels: first two */
            cut.s[i * 2 + c] = in.s[(s0 + i) * in.ch + (in.ch > 1 ? c : 0)];
    free(in.s);
    Pcm m = resample(&cut, 44100);
    free(cut.s);
    size_t fin = (size_t)(fade_in * 44100), fout = (size_t)(fade * 44100);
    for (size_t i = 0; i < m.frames; i++) {
        float g = 1;
        if (i < fin) g = (float)i / fin;
        if (fout && i + fout > m.frames) {
            float t = (float)(m.frames - i) / fout;
            if (t < g) g = t;
        }
        m.s[i * 2] *= g;
        m.s[i * 2 + 1] *= g;
    }
    size_t dlen = m.frames * 4;
    uint8_t *o = malloc(44 + dlen);
    memcpy(o, "RIFF", 4); wr32(o + 4, (uint32_t)(36 + dlen)); memcpy(o + 8, "WAVEfmt ", 8);
    wr32(o + 16, 16); wr16(o + 20, 1); wr16(o + 22, 2); wr32(o + 24, 44100); wr32(o + 28, 44100 * 4);
    wr16(o + 32, 4); wr16(o + 34, 16); memcpy(o + 36, "data", 4); wr32(o + 40, (uint32_t)dlen);
    for (size_t i = 0; i < m.frames * 2; i++) wr16(o + 44 + i * 2, (uint16_t)to16(m.s[i]));
    free(m.s);
    FILE *out = fopen(dst, "wb");
    if (!out) { free(o); return fail("cannot write", dst); }
    fwrite(o, 1, 44 + dlen, out);
    fclose(out);
    free(o);
    return 0;
}

static int cmd_clip(const char *src, const char *dst, double start, double secs, double fade)
{
    return cmd_clip_(src, dst, start, secs, fade, 0.3);
}

/* ---------------------------------------------------------------- whole track for in-game ATRAC3 music */
static int cmd_track(const char *src, const char *dst)
{
    return cmd_clip_(src, dst, 0, 1e9, 0, 0);   /* all of it, 44.1 kHz stereo, no fades (it loops) */
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "sfx")) return cmd_sfx(argv[2], argv[3]);
    if (argc == 6 && !strcmp(argv[1], "music")) return cmd_music(argv[2], argv[3], atoi(argv[4]), (float)atof(argv[5]));
    if (argc == 4 && !strcmp(argv[1], "track")) return cmd_track(argv[2], argv[3]);
    if (argc == 7 && !strcmp(argv[1], "clip"))
        return cmd_clip(argv[2], argv[3], atof(argv[4]), atof(argv[5]), atof(argv[6]));
    fprintf(stderr, "usage: skaudio sfx IN.wav OUT.wav | music IN.ogg OUT.ogg RATE QUALITY |"
                    " clip IN.ogg OUT.wav START SECONDS FADE | track IN.ogg OUT.wav\n");
    return 2;
}
