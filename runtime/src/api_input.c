/* Input API: btn/btnp/btnr/btnv/defbtn/controls/ctrlr/mouse... (docs/api/input_audio.md part 1) */
#include "host.h"
#include "input.h"
#include "timing.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

InputDevices g_in;

enum { CT_NONE, CT_KEY, CT_MBTN, CT_MAXIS, CT_PADBTN, CT_PADAXIS };
enum { MA_X, MA_Y, MA_DX, MA_DY, MA_SCROLL };
typedef struct { int type, value; char canon[48]; } Code;

#define MAX_BIND 12
typedef struct {
    char name[40];
    Code bind[MAX_BIND];
    int nbind;
    unsigned char down, prev, latch;
    double value, threshold, press_time;
} Button;

#define MAX_BTN 96
typedef struct {
    int id, used, ctrl;
    Button btn[MAX_BTN];
    int nbtn;
} Player;

#define MAX_PLAYER 8
static Player g_players[MAX_PLAYER];
static double g_default_threshold = 0.5;

static Player *player(int id)
{
    for (int i = 0; i < MAX_PLAYER; i++) if (g_players[i].used && g_players[i].id == id) return &g_players[i];
    for (int i = 0; i < MAX_PLAYER; i++)
        if (!g_players[i].used) {
            memset(&g_players[i], 0, sizeof g_players[i]);
            g_players[i].used = 1; g_players[i].id = id;
            g_players[i].ctrl = (id == 0 && g_in.pad.connected) ? 1 : 0;
            return &g_players[i];
        }
    return &g_players[0];
}

static const char *PAD_BTN_NAMES[PB_COUNT] = {"south", "east", "west", "north", "back", "guide", "start", "lstickb",
                                               "rstickb", "lshoulder", "rshoulder", "dpadup", "dpaddown", "dpadleft",
                                               "dpadright", "touchpad"};

static int parse_code(const char *s, Code *c)
{
    memset(c, 0, sizeof *c);
    snprintf(c->canon, sizeof c->canon, "%s", s);
    if (!s[0] || s[1] != ':') {
        if (!*s) fprintf(stderr, "[warn] Empty input id: must be '[k/m/c]:[key/button/[axis:direction]]'.\n");
        return 0;
    }
    const char *v = s + 2;
    if (s[0] == 'k') {
        int sc = plat_key_from_name(v);
        if (sc < 0) return 0;
        c->type = CT_KEY; c->value = sc;
        return 1;
    }
    if (s[0] == 'm') {
        if (!strcmp(v, "lb")) { c->type = CT_MBTN; c->value = 0; return 1; }
        if (!strcmp(v, "rb")) { c->type = CT_MBTN; c->value = 1; return 1; }
        if (!strcmp(v, "mb")) { c->type = CT_MBTN; c->value = 2; return 1; }
        c->type = CT_MAXIS;
        if (!strcmp(v, "x")) c->value = MA_X;
        else if (!strcmp(v, "y")) c->value = MA_Y;
        else if (!strcmp(v, "dx")) c->value = MA_DX;
        else if (!strcmp(v, "dy")) c->value = MA_DY;
        else c->value = MA_SCROLL;
        return 1;
    }
    if (s[0] == 'c') {
        static const struct { const char *n; int t, v; } map[] = {
            {"a", CT_PADBTN, PB_A}, {"b", CT_PADBTN, PB_B}, {"x", CT_PADBTN, PB_X}, {"y", CT_PADBTN, PB_Y},
            {"south", CT_PADBTN, PB_A}, {"east", CT_PADBTN, PB_B}, {"west", CT_PADBTN, PB_X}, {"north", CT_PADBTN, PB_Y},
            {"back", CT_PADBTN, PB_BACK}, {"guide", CT_PADBTN, PB_GUIDE}, {"start", CT_PADBTN, PB_START},
            {"lstickb", CT_PADBTN, PB_LSTICKB}, {"rstickb", CT_PADBTN, PB_RSTICKB},
            {"lshoulder", CT_PADBTN, PB_LSHOULDER}, {"rshoulder", CT_PADBTN, PB_RSHOULDER},
            {"dpadup", CT_PADBTN, PB_DUP}, {"dpaddown", CT_PADBTN, PB_DDOWN}, {"dpadleft", CT_PADBTN, PB_DLEFT},
            {"dpadright", CT_PADBTN, PB_DRIGHT}, {"dpad:up", CT_PADBTN, PB_DUP}, {"dpad:down", CT_PADBTN, PB_DDOWN},
            {"dpad:left", CT_PADBTN, PB_DLEFT}, {"dpad:right", CT_PADBTN, PB_DRIGHT}, {"touchpad", CT_PADBTN, PB_TOUCHPAD},
            {"lstick:left", CT_PADAXIS, PA_LLEFT}, {"lstick:right", CT_PADAXIS, PA_LRIGHT},
            {"lstick:up", CT_PADAXIS, PA_LUP}, {"lstick:down", CT_PADAXIS, PA_LDOWN},
            {"rstick:left", CT_PADAXIS, PA_RLEFT}, {"rstick:right", CT_PADAXIS, PA_RRIGHT},
            {"rstick:up", CT_PADAXIS, PA_RUP}, {"rstick:down", CT_PADAXIS, PA_RDOWN},
            {"lstickleft", CT_PADAXIS, PA_LLEFT}, {"lstickright", CT_PADAXIS, PA_LRIGHT},
            {"lstickup", CT_PADAXIS, PA_LUP}, {"lstickdown", CT_PADAXIS, PA_LDOWN},
            {"rstickleft", CT_PADAXIS, PA_RLEFT}, {"rstickright", CT_PADAXIS, PA_RRIGHT},
            {"rstickup", CT_PADAXIS, PA_RUP}, {"rstickdown", CT_PADAXIS, PA_RDOWN},
            {"ltrigger", CT_PADAXIS, PA_LTRIG}, {"rtrigger", CT_PADAXIS, PA_RTRIG}, {NULL, 0, 0}};
        for (int i = 0; map[i].n; i++)
            if (!strcmp(map[i].n, v)) { c->type = map[i].t; c->value = map[i].v; return 1; }
        fprintf(stderr, "[warn] '%s' is not a known controller button.\n", v);
        return 0;
    }
    fprintf(stderr, "[warn] Malformed input id '%s'\n", s);
    return 0;
}

static Button *find_btn(Player *p, const char *name)
{
    for (int i = 0; i < p->nbtn; i++) if (!strcmp(p->btn[i].name, name)) return &p->btn[i];
    return NULL;
}

static Button *def_btn(Player *p, const char *name, const char *codes)
{
    Button *b = find_btn(p, name);
    if (!b) {
        if (p->nbtn >= MAX_BTN) return NULL;
        b = &p->btn[p->nbtn++];
        memset(b, 0, sizeof *b);
        snprintf(b->name, sizeof b->name, "%s", name);
        b->threshold = g_default_threshold;
    }
    b->nbind = 0;
    char buf[1024], *o = buf;
    for (const char *s = codes; *s && o < buf + sizeof buf - 1; s++) if (!isspace((unsigned char)*s)) *o++ = *s;
    *o = 0;
    Code kb[MAX_BIND], pad[MAX_BIND];
    int nk = 0, np = 0;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        Code c;
        if (!parse_code(tok, &c)) continue;
        if (c.type == CT_PADBTN || c.type == CT_PADAXIS) { if (np < MAX_BIND) pad[np++] = c; }
        else if (nk < MAX_BIND) kb[nk++] = c;
    }
    for (int i = 0; i < nk && b->nbind < MAX_BIND; i++) b->bind[b->nbind++] = kb[i];
    for (int i = 0; i < np && b->nbind < MAX_BIND; i++) b->bind[b->nbind++] = pad[i];
    return b;
}

/* lazy lookup (spec 1.1): unknown name parsed as input code */
static Button *get_btn(lua_State *L, int iname, int iplayer)
{
    const char *name = luaL_checkstring(L, iname);
    Player *p = player((int)lua_tonumber(L, iplayer));
    Button *b = find_btn(p, name);
    if (b) return b;
    Code c;
    if (strchr(name, ':') && parse_code(name, &c)) return def_btn(p, name, name);
    return NULL;
}

static double code_value(const Code *c, int ctrl)
{
    switch (c->type) {
    case CT_KEY: return (g_in.keys && c->value < g_in.nkeys && g_in.keys[c->value]) ? 1 : 0;
    case CT_MBTN: return (g_in.mouse_btn >> c->value) & 1;
    case CT_MAXIS: return c->value == MA_X ? g_in.mouse_x : c->value == MA_Y ? g_in.mouse_y : 0;
    case CT_PADBTN: return (ctrl && g_in.pad.connected) ? g_in.pad.btn[c->value] : 0;
    case CT_PADAXIS: return (ctrl && g_in.pad.connected) ? g_in.pad.axis[c->value] : 0;
    }
    return 0;
}

void input_frame_update(void)
{
    double now = time_game_ms() / 1000.0;
    for (int pi = 0; pi < MAX_PLAYER; pi++) {
        Player *p = &g_players[pi];
        if (!p->used) continue;
        for (int i = 0; i < p->nbtn; i++) {
            Button *b = &p->btn[i];
            b->prev = b->down;
            double v = 0;
            int d = 0;
            for (int k = 0; k < b->nbind; k++) {
                const Code *c = &b->bind[k];
                double cv = code_value(c, p->ctrl);
                if (c->type == CT_MAXIS) { if (g_in.mouse_moved) d = 1; if (v == 0) v = cv; continue; }
                if (cv > v) v = cv;
                if (c->type == CT_PADAXIS ? cv > b->threshold : cv > 0) d = 1;
            }
            b->value = v;
            if (b->latch) { if (!d) b->latch = 0; d = 0; }
            if (d && !b->down) b->press_time = now;
            b->down = (unsigned char)d;
        }
    }
}

static int l_btn(lua_State *L) { Button *b = get_btn(L, 1, 2); lua_pushboolean(L, b && b->down); return 1; }
static int l_btnr(lua_State *L) { Button *b = get_btn(L, 1, 2); lua_pushboolean(L, b && !b->down && b->prev); return 1; }
static int l_btnv(lua_State *L) { Button *b = get_btn(L, 1, 2); lua_pushnumber(L, b ? b->value : 0); return 1; }
static int l_btnp(lua_State *L)
{
    Button *b = get_btn(L, 1, 2);
    if (!b || !b->down) { lua_pushboolean(L, 0); return 1; }
    if (!b->prev) { lua_pushboolean(L, 1); return 1; }
    if (lua_gettop(L) >= 3) {
        double delay = lua_tonumber(L, 3), interval = lua_tonumber(L, 4);
        double e = time_game_ms() / 1000.0 - b->press_time - delay;
        lua_getglobal(L, "dt");
        lua_call(L, 0, 1);
        double dt = lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_pushboolean(L, e >= 0 && interval > 0 && fmod(e, interval) < dt);
        return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}
static int l_btnclr(lua_State *L)
{
    if (lua_gettop(L) == 0) {
        for (int pi = 0; pi < MAX_PLAYER; pi++)
            for (int i = 0; i < g_players[pi].nbtn; i++) {
                Button *b = &g_players[pi].btn[i];
                if (b->down) b->latch = 1;
                b->down = b->prev = 0; b->value = 0;
            }
        return 0;
    }
    Button *b = get_btn(L, 1, 2);
    if (b) { if (b->down) b->latch = 1; b->down = b->prev = 0; b->value = 0; }
    return 0;
}

static void push_defbtn(lua_State *L, Button *b)
{
    luaL_Buffer B;
    luaL_buffinit(L, &B);
    luaL_addstring(&B, b->name);
    luaL_addchar(&B, '>');
    for (int i = 0; i < b->nbind; i++) { if (i) luaL_addchar(&B, ','); luaL_addstring(&B, b->bind[i].canon); }
    luaL_pushresult(&B);
}

static int l_defbtn(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    Player *p = player((int)lua_tonumber(L, 2));
    if (lua_gettop(L) >= 3) { def_btn(p, name, luaL_checkstring(L, 3)); return 0; }
    Button *b = find_btn(p, name);
    if (b) push_defbtn(L, b); else lua_pushstring(L, "");
    return 1;
}

static int l_controls(lua_State *L)
{
    if (lua_type(L, 1) == LUA_TSTRING) {
        Player *p = player((int)lua_tonumber(L, 2));
        char *s = strdup(lua_tostring(L, 1));
        int n = 0;
        char *save;
        for (char *line = strtok_r(s, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            char *gt = strchr(line, '>');
            if (!gt) continue;
            *gt = 0;
            char nm[64]; size_t k = 0;
            for (char *c = line; *c && k < sizeof nm - 1; c++) if (!isspace((unsigned char)*c)) nm[k++] = *c;
            nm[k] = 0;
            if (!k) continue;
            def_btn(p, nm, gt + 1);
            n++;
        }
        free(s);
        return 0;
    }
    Player *p = player((int)lua_tonumber(L, 1));
    luaL_Buffer B;
    luaL_buffinit(L, &B);
    for (int i = 0; i < p->nbtn; i++) {
        if (i) luaL_addchar(&B, '\n');
        push_defbtn(L, &p->btn[i]);
        luaL_addvalue(&B);
    }
    luaL_pushresult(&B);
    return 1;
}

static int l_inpnum(lua_State *L)
{
    Code c;
    if (!parse_code(luaL_checkstring(L, 1), &c)) { lua_pushinteger(L, 0); return 1; }
    lua_pushinteger(L, (c.type << 28) | (c.value & 0x0fffffff));
    return 1;
}

static int l_allinputs(lua_State *L) { if (lua_gettop(L) < 2) { lua_pushboolean(L, 0); return 1; } return 0; }
static int l_usingctrlr(lua_State *L)
{
    Player *p = player((int)lua_tonumber(L, 1));
    if (p->ctrl && g_in.pad.connected) lua_pushinteger(L, p->ctrl); else lua_pushnil(L);
    return 1;
}

/* ctrlr(spec, ...): one virtual controller with id 1 when connected */
static int l_ctrlr(lua_State *L)
{
    const char *k = luaL_checkstring(L, 1);
    int con = g_in.pad.connected;
    if (!strcmp(k, "count")) { lua_pushinteger(L, con ? 1 : 0); return 1; }
    if (!strcmp(k, "list")) { lua_newtable(L); if (con) { lua_pushinteger(L, 1); lua_rawseti(L, -2, 1); } return 1; }
    if (!strcmp(k, "which")) { lua_pushinteger(L, player((int)lua_tonumber(L, 2))->ctrl); return 1; }
    if (!strcmp(k, "name")) { lua_pushstring(L, (con && lua_tonumber(L, 2) == 1) ? "PSP" : "not connected"); return 1; }
    if (!strcmp(k, "type")) {
        lua_pushstring(L, (con && lua_tonumber(L, 2) == 1) ? (g_in.pad.type ? g_in.pad.type : "PS4") : "not connected");
        return 1;
    }
    if (!strcmp(k, "assign")) {
        int id = (int)lua_tonumber(L, 2);
        player((int)lua_tonumber(L, 3))->ctrl = (con && id == 1) ? 1 : 0;
        return 0;
    }
    if (!strcmp(k, "hasrumble")) { lua_pushboolean(L, 0); return 1; }
    if (!strcmp(k, "sensibility")) {
        if (lua_gettop(L) == 2) {
            g_default_threshold = lua_tonumber(L, 2);
            for (int pi = 0; pi < MAX_PLAYER; pi++)
                for (int i = 0; i < g_players[pi].nbtn; i++) g_players[pi].btn[i].threshold = g_default_threshold;
        }
        return 0;
    }
    return luaL_error(L, "'%s' is not a valid specification to get/set.", k);
}

static int l_mouse(lua_State *L)
{
    const char *k = luaL_checkstring(L, 1);
    if (lua_gettop(L) == 1) {
        if (!strcmp(k, "lock")) { lua_pushinteger(L, 0); return 1; }
        if (!strcmp(k, "show") || !strcmp(k, "global")) { lua_pushboolean(L, 0); return 1; }
    }
    return 0;
}

static int l_catchtxt(lua_State *L) { return 0; }
static int l_nop(lua_State *L) { return 0; }

void api_input_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"btn", l_btn}, {"btnp", l_btnp}, {"btnr", l_btnr}, {"btnv", l_btnv}, {"btnclr", l_btnclr},
        {"defbtn", l_defbtn}, {"controls", l_controls}, {"inpnum", l_inpnum}, {"allinputs", l_allinputs},
        {"usingctrlr", l_usingctrlr}, {"ctrlr", l_ctrlr}, {"mouse", l_mouse}, {"catchtxt", l_catchtxt},
        {"catchinput", l_nop}, {"txtinp", l_nop}, {"rumble", l_nop},
        {NULL, NULL}};
    host_register(fns);
}
