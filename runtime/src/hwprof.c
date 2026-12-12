/* hwprof.c -- sampling profiler for real PSP hardware (--hwprof): a thread above the game and the mixer wakes
   about every millisecond and notes what the game thread is doing: waiting (GPU / vblank / frame limiter /
   mixer lock), the mixer running, the Lua GC, or which function is on top of the running Lua stack (a Lua
   function by source:line, a C function by address) and its caller. hwprof_report() writes the tallies to
   stderr (the --log file) and starts over.

   The sampler reads the game thread's Lua stack while it runs: every pointer is checked to lie in user RAM
   before it is followed, so a stack that is being reallocated gives a junk sample, never a fault.
   C addresses: the EBOOT is a PRX, so the log gives &hwprof_report's address too; with its link address
   (psp-nm build/psp/sugar_psp) the difference is the load offset for psp-addr2line. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "hwprof.h"

volatile int g_prof_wait, g_prof_mix, g_prof_phase;

#ifdef __PSP__
#include <pspkernel.h>
#include <pspthreadman.h>
#include "lua.h"
#include "lobject.h"
#include "lstate.h"

extern lua_State *G_L;
extern int rec_wrap_fn(lua_State *L);   /* host.c */
extern volatile int g_lua_gc_on;   /* lgc.c */
extern void *volatile g_prof_L;    /* ldo.c: the running coroutine, else NULL (the main state) */

#define RAM_LO 0x08800000u
#define RAM_HI 0x0A000000u
static int ok(const void *p) { unsigned a = (unsigned)p; return a >= RAM_LO && a < RAM_HI && !(a & 3); }

enum { Z_OTHER, Z_WAIT, Z_MIX, Z_GC, Z_LUA, Z_C, Z_JUNK, Z_N };
static const char *const ZN[Z_N] = {"other", "wait", "mixer", "gc", "lua", "c", "junk"};
#define NPH 4
static const char *const PH[NPH] = {"other", "update", "draw", "present"};

#define HN 2048
typedef struct { const void *f0, *f1; unsigned n; unsigned char c0, c1; } Ent;   /* c: 1 = C function */
typedef struct { Ent e[HN]; unsigned zone[NPH][Z_N]; unsigned total, lost; } Tab;
static Tab g_tab[2];
static volatile int g_cur;
static volatile int g_run;

/* a frame's identity: Proto * for Lua functions, the C function pointer for C ones */
static int frame_id(CallInfo *ci, const void **id, unsigned char *isc)
{
    if (!ok(ci)) return 0;
    TValue *fn = ci->func;
    if (!ok(fn)) return 0;
    if (ttisLclosure(fn)) {
        LClosure *cl = clLvalue(fn);
        if (!ok(cl) || !ok(cl->p)) return 0;
        *id = cl->p; *isc = 0; return 1;
    }
    if (ttislcf(fn)) { *id = (const void *)fvalue(fn); *isc = 1; return ok(*id); }
    if (ttisCclosure(fn)) {
        CClosure *cl = clCvalue(fn);
        if (!ok(cl)) return 0;
        *id = (const void *)cl->f; *isc = 1;
        /* host.c rec_wrap (the draw natives, behind the HUD recorder): name the native it calls */
        if (*id == (const void *)rec_wrap_fn && cl->nupvalues >= 1 && ttislightuserdata(&cl->upvalue[0]))
            *id = pvalue(&cl->upvalue[0]);
        return ok(*id);
    }
    return 0;
}

static void sample(void)
{
    Tab *t = &g_tab[g_cur];
    int ph = g_prof_phase;
    if (ph < 0 || ph >= NPH) ph = 0;
    t->total++;
    int z;
    if (g_prof_mix) z = Z_MIX;
    else if (g_prof_wait) z = Z_WAIT;
    else if (g_lua_gc_on) z = Z_GC;
    else if (!ph) z = Z_OTHER;
    else if (ph == 3) z = Z_C;     /* present: C (batches to the GPU), no Lua running */
    else {
        lua_State *L = (lua_State *)(g_prof_L ? g_prof_L : (void *)G_L);
        const void *f0 = NULL, *f1 = NULL; unsigned char c0 = 0, c1 = 0;
        if (!ok(L) || !frame_id(L->ci, &f0, &c0)) z = Z_JUNK;
        else {
            CallInfo *ci = L->ci;
            /* the caller: the nearest Lua frame below (skips C helpers like foreach / pcall) */
            for (CallInfo *p = ok(ci) ? ci->previous : NULL; ok(p); p = p->previous) {
                const void *id; unsigned char isc;
                if (!frame_id(p, &id, &isc)) break;
                if (!isc || !f1) { f1 = id; c1 = isc; }
                if (!isc) break;
            }
            z = c0 ? Z_C : Z_LUA;
            unsigned h = (((unsigned)f0 >> 2) * 2654435761u ^ ((unsigned)f1 >> 2) * 40503u) & (HN - 1);
            int i;
            for (i = 0; i < 16; i++, h = (h + 1) & (HN - 1)) {
                Ent *e = &t->e[h];
                if (e->n && e->f0 == f0 && e->f1 == f1) { e->n++; break; }
                if (!e->n) { e->f0 = f0; e->f1 = f1; e->c0 = c0; e->c1 = c1; e->n = 1; break; }
            }
            if (i == 16) t->lost++;
        }
    }
    t->zone[ph][z]++;
}

static int prof_thread(SceSize args, void *argp)
{
    while (g_run) {
        sceKernelDelayThread(1000);
        sample();
    }
    return 0;
}

void hwprof_start(void)
{
    if (g_run) return;
    g_run = 1;
    /* above the mixer (0x12) and the HOME callback thread (0x11) */
    int th = sceKernelCreateThread("hwprof", prof_thread, 0x10, 0x2000, PSP_THREAD_ATTR_USER, NULL);
    if (th < 0) { g_run = 0; fprintf(stderr, "[hwprof] no thread (%x)\n", th); return; }
    sceKernelStartThread(th, 0, NULL);
    fprintf(stderr, "[hwprof] on; &hwprof_report = %p (for psp-addr2line: address - this + link address)\n", (void *)hwprof_report);
}

static void name(char *out, size_t n, const void *id, int isc)
{
    if (!id) { snprintf(out, n, "-"); return; }
    if (isc) { snprintf(out, n, "C:%p", id); return; }
    const Proto *p = id;
    const TString *s = ok(p) ? p->source : NULL;
    if (ok(s) && s->tsv.len < 200) {
        const char *src = getstr(s);
        if (*src == '@' || *src == '=') src++;
        const char *sl = strrchr(src, '/');
        snprintf(out, n, "%s:%d", sl ? sl + 1 : src, p->linedefined);
    } else snprintf(out, n, "?%p", id);
}

static int by_n(const void *a, const void *b) { return (int)((const Ent *)b)->n - (int)((const Ent *)a)->n; }

void hwprof_report(void)
{
    if (!g_run) return;
    int old = g_cur;
    g_cur = old ^ 1;
    sceKernelDelayThread(1500);   /* a sample in flight finishes on the old table */
    Tab *t = &g_tab[old];
    if (!t->total) return;
    fprintf(stderr, "[hwprof] %u samples (~1/ms)", t->total);
    for (int ph = 0; ph < NPH; ph++) {
        unsigned s = 0;
        for (int z = 0; z < Z_N; z++) s += t->zone[ph][z];
        if (!s) continue;
        fprintf(stderr, " | %s %.0f%%:", PH[ph], 100.0 * s / t->total);
        for (int z = 0; z < Z_N; z++) if (t->zone[ph][z]) fprintf(stderr, " %s %.0f", ZN[z], 100.0 * t->zone[ph][z] / t->total);
    }
    fprintf(stderr, " (%% of all samples)\n");
    /* self time by function, then the top function/caller pairs */
    static Ent fn[HN];
    int nf = 0;
    for (int i = 0; i < HN; i++) {
        Ent *e = &t->e[i];
        if (!e->n) continue;
        int j;
        for (j = 0; j < nf; j++) if (fn[j].f0 == e->f0) { fn[j].n += e->n; break; }
        if (j == nf) { fn[nf] = *e; fn[nf].f1 = NULL; nf++; }
    }
    qsort(fn, (size_t)nf, sizeof *fn, by_n);
    char a[96], b[96];
    fprintf(stderr, "[hwprof] self:");
    for (int i = 0; i < nf && i < 28; i++) { name(a, sizeof a, fn[i].f0, fn[i].c0); fprintf(stderr, " %s %.1f%%;", a, 100.0 * fn[i].n / t->total); }
    fprintf(stderr, "\n");
    static Ent pr[HN];
    int np = 0;
    for (int i = 0; i < HN; i++) if (t->e[i].n) pr[np++] = t->e[i];
    qsort(pr, (size_t)np, sizeof *pr, by_n);
    fprintf(stderr, "[hwprof] pairs (function < caller):");
    for (int i = 0; i < np && i < 24; i++) {
        name(a, sizeof a, pr[i].f0, pr[i].c0); name(b, sizeof b, pr[i].f1, pr[i].c1);
        fprintf(stderr, " %s < %s %.1f%%;", a, b, 100.0 * pr[i].n / t->total);
    }
    fprintf(stderr, "\n");
    if (t->lost) fprintf(stderr, "[hwprof] %u samples dropped (table full)\n", t->lost);
    memset(t, 0, sizeof *t);
}
#else
void hwprof_start(void) {}
void hwprof_report(void) {}
#endif
