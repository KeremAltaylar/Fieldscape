/* The form (docs/superpowers/specs/2026-12-01-sequencer-form-design.md, A): a point's sections, their order, primes,
   the bar math, step conditions and the seeded draws. Shared by Melody, Rhythm and Grains; header-only.
   form_of runs on the main thread (it reads Json); at, cond_ok, draw and Stream are audio-safe (no allocation). */
#pragma once
#include "json.hpp"
#include "composer.hpp"     /* comp::rand01, comp::Op */
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>

namespace form {
enum Sec { A, B, C, F, X, NSEC };                            /* F fill, X break */
static const int ORDER_MAX = 16, FORM_BARS_MAX = 256;
static const int8_t PAT_PREV = -2;                           /* F's pat: the section before (pat -1 is a rest, so not 255) */
static const uint8_t SCENE_PREV = 255;                       /* F's scene: the section before */
enum Cond { C_ALWAYS, C_1_2, C_2_2, C_1_4, C_2_4, C_3_4, C_4_4, C_FILL, C_NOT_FILL, C_FIRST, C_NOT_FIRST, C_LAST, NCOND };
inline const char *const COND_NAMES[NCOND] = {
    "always",
    "1:2",
    "2:2",
    "1:4",
    "2:4",
    "3:4",
    "4:4",
    "fill",
    "!fill",
    "first",
    "!first",
    "last",
};
struct Section { uint8_t bars; float density; int8_t pat; uint8_t dev_op; int8_t dev_arg; bool dev_auto; uint8_t scene, glide; };
/* the spec's section table: bars, density, pat, dev op, dev arg, dev auto, scene, glide */
inline const Section DEFAULTS[NSEC] = {
    { 4, 1.0f, 0, comp::OP_REPEAT, 0, true, 0, 2 },                 /* A */
    { 4, 1.3f, 1, comp::OP_REPEAT, 0, true, 1, 2 },                 /* B */
    { 4, 0.8f, 2, comp::OP_REPEAT, 0, true, 2, 2 },                 /* C */
    { 1, 1.6f, PAT_PREV, comp::OP_REPEAT, 0, false, SCENE_PREV, 0 }, /* F */
    { 2, 0.15f, -1, comp::OP_REPEAT, 0, false, 3, 1 },              /* X */
};
struct Cfg { bool present = false, on = false; uint32_t seed = 1; uint8_t fill = 0; float vary = 0.5f;
             Section sec[NSEC] = { DEFAULTS[A], DEFAULTS[B], DEFAULTS[C], DEFAULTS[F], DEFAULTS[X] };
             uint8_t order[ORDER_MAX] = { A }; bool prime[ORDER_MAX] = {}; int n = 1; int bars = 4; };   /* POD: copied through the inbox */
static_assert(std::is_trivially_copyable<Cfg>::value, "copied through the inbox");

inline double clampd(const Json *j, const char *k, double def, double lo, double hi) {
    double v = j ? j->n(k, def) : def;
    return std::isfinite(v) ? (v < lo ? lo : v > hi ? hi : v) : def;
}
/* rhythm.form -> c. Absent: present false. Junk is clamped or dropped. */
inline void form_of(const Json *j, Cfg &c) {
    c = Cfg();
    if (!j || j->kind != Json::OBJ) return;
    c.present = true;
    const Json *on = j->get("on"); c.on = on && on->kind == Json::BOOL && on->b;
    double s = j->n("seed", 1);
    c.seed = std::isfinite(s) ? (uint32_t)(long long)std::fmod(std::trunc(s), 4294967296.0) : 1;
    double f = clampd(j, "fill", 0, 0, 8); c.fill = f >= 8 ? 8 : f >= 4 ? 4 : 0;
    c.vary = (float)clampd(j, "vary", 0.5, 0, 1);
    static const char LET[NSEC + 1] = "ABCFX";
    if (const Json *ss = j->get("sections")) for (int i = 0; i < NSEC; i++) {
        const char key[2] = { LET[i], 0 };
        const Json *o = ss->get(key); if (!o || o->kind != Json::OBJ) continue;
        Section &t = c.sec[i];
        t.bars = (uint8_t)clampd(o, "bars", t.bars, 1, 16);
        t.density = (float)clampd(o, "density", t.density, 0, 2);
        if (const Json *p = o->get("pat"); p && p->kind == Json::NUM) t.pat = (int8_t)clampd(o, "pat", t.pat, -1, 2);
        if (const Json *p = o->get("scene"); p && p->kind == Json::NUM) t.scene = (uint8_t)clampd(o, "scene", t.scene, 0, 3);
        t.glide = (uint8_t)clampd(o, "glide", t.glide, 0, 16);
        /* dev: "auto" or [op, arg]; ops as the route chain's (rotate joins with comp::develop); unknown -> auto */
        if (const Json *d = o->get("dev")) {
            /* by name, not position */
            static const struct { const char *name; int op; } OPS[] = { { "repeat", comp::OP_REPEAT }, { "seq", comp::OP_SEQ },
                { "invert", comp::OP_INVERT }, { "retro", comp::OP_RETRO }, { "augment", comp::OP_AUGMENT }, { "diminish", comp::OP_DIMINISH },
                { "fragment", comp::OP_FRAGMENT }, { "cadence", comp::OP_CADENCE }, { "rotate", comp::OP_ROTATE } };
            int op = -1;
            if (d->kind == Json::ARR && d->at(0) && d->at(0)->kind == Json::STR)
                for (auto &o : OPS) if (d->at(0)->str == o.name) op = o.op;
            t.dev_auto = op < 0;
            if (op >= 0) {
                double a = d->at(1) && d->at(1)->kind == Json::NUM && std::isfinite(d->at(1)->num) ? d->at(1)->num : 0;
                t.dev_op = (uint8_t)op;
                const double lo = op == comp::OP_FRAGMENT ? 1 : op == comp::OP_ROTATE ? -63 : -7, hi = op == comp::OP_FRAGMENT ? 64 : op == comp::OP_ROTATE ? 63 : 7;
                t.dev_arg = (int8_t)(a < lo ? lo : a > hi ? hi : a);   /* per op: seq +-7, rotate +-63, fragment 1-64 (others ignore it) */
            } else { t.dev_op = comp::OP_REPEAT; t.dev_arg = 0; }
        }
    }
    /* order: letters A B C F X, ' (or U+2032) after one = prime; anything else ignored; empty = "A" */
    c.n = 0;
    std::string o = j->s("order", "");
    for (size_t i = 0; i < o.size() && c.n < ORDER_MAX; i++) {
        const char *q = std::strchr(LET, o[i]); if (!q || !o[i]) continue;
        bool pr = false;
        if (i + 1 < o.size() && o[i + 1] == '\'') { pr = true; i++; }
        else if (o.compare(i + 1, 3, "\xE2\x80\xB2") == 0) { pr = true; i += 3; }
        c.order[c.n] = (uint8_t)(q - LET); c.prime[c.n++] = pr;
    }
    if (!c.n) { c.order[0] = A; c.prime[0] = false; c.n = 1; }
    /* total <= 256 bars: drop the last sections (16 x 16 is exactly 256 today; the guard keeps the limit if ranges grow) */
    c.bars = 0;
    for (int i = 0; i < c.n; i++) {
        if (i && c.bars + c.sec[c.order[i]].bars > FORM_BARS_MAX) { c.n = i; break; }
        c.bars += c.sec[c.order[i]].bars;
    }
}

struct Pos { int idx, sec; bool prime; int bar_in, bars; long long start_bar, pass; bool fill; int to_change; int prev_sec; };
/* where transport bar `bar` (>= 0) falls. on false: one endless A from bar 0 (bars 0, to_change huge).
   to_change: bars left, this one included, before a section of a different letter starts (primes share the letter);
   a form of one letter counts to the end of the form. */
inline Pos at(const Cfg &c, long long bar) {
    Pos p{};
    if (!c.on) {
        p.sec = p.prev_sec = A;
        p.bar_in = bar > 0x3FFFFFFF ? 0x3FFFFFFF : (int)bar;   /* ponytail: bar_in saturates after ~1e9 bars (decades) */
        p.to_change = 0x3FFFFFFF;
        p.fill = c.fill && (bar + 1) % c.fill == 0;
        return p;
    }
    int L = c.bars > 0 ? c.bars : 1;
    p.pass = bar / L;
    int pos = (int)(bar % L), start = 0;
    while (p.idx < c.n - 1 && pos >= start + c.sec[c.order[p.idx]].bars) start += c.sec[c.order[p.idx++]].bars;
    p.sec = c.order[p.idx]; p.prime = c.prime[p.idx];
    p.bars = c.sec[p.sec].bars; p.bar_in = pos - start; p.start_bar = p.pass * L + start;
    p.prev_sec = X;   /* an all-F order: the break's (a rest) */
    for (int k = 1; k <= c.n; k++) { int s = c.order[(p.idx + c.n - k) % c.n]; if (s != F) { p.prev_sec = s; break; } }
    p.fill = p.sec == F || (c.fill && (bar + 1) % c.fill == 0);   /* fills count on the form's running bar */
    p.to_change = p.bars - p.bar_in;
    for (int k = 1; k < c.n; k++) {
        int s = c.order[(p.idx + k) % c.n];
        if (s != p.sec) break;
        p.to_change += c.sec[s].bars;
    }
    return p;
}

/* a step's condition on loop `loop` (0-based) of an occurrence that holds `loops_in_section` loops; junk = always */
inline bool cond_ok(int cond, int loop, int loops_in_section, bool fill) {
    switch (cond) {
    case C_1_2: return loop % 2 == 0;
    case C_2_2: return loop % 2 == 1;
    case C_1_4: return loop % 4 == 0;
    case C_2_4: return loop % 4 == 1;
    case C_3_4: return loop % 4 == 2;
    case C_4_4: return loop % 4 == 3;
    case C_FILL: return fill;
    case C_NOT_FILL: return !fill;
    case C_FIRST: return loop == 0;
    case C_NOT_FIRST: return loop != 0;
    case C_LAST: return loop == loops_in_section - 1;
    default: return true;
    }
}

/* every grid-mode draw: seeded by (seed, bar, lane, n), never Piece::rnd. The lane (< 16) is folded into the bar so lanes
   never share numbers (rand01 mixes voice*977+n, which would overlap lanes once n reaches 977). */
inline double draw(uint32_t seed, long long bar, int lane, int n) { return comp::rand01(seed, bar * 16 + lane, 0, n); }
enum Lane { L_PROB = 1, L_VARY, L_HUMAN, L_GRAIN, L_MUT, L_RATCHET, L_PRIME, L_PSPREAD };
struct Stream { uint32_t seed; long long bar; int lane, n = 0; double operator()() { return draw(seed, bar, lane, n++); } };
}
