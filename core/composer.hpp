#pragma once
/* Composition (docs/superpowers/specs/2026-10-17-composition-design.md): how a route's three voices play - a style per
   voice for the route, overridden per section, chord step and zone (zone > chord > section > route). Step 1: five styles,
   role on/off, voice 1's bass row. Plain data only, no heap: the route's Patch, which holds it, is copied on the audio thread. */
#include "json.hpp"
#include <cmath>
#include <cstdint>

namespace comp {
enum Style { FREE, ARPEGGIO, PEDAL, STRUM, EUCLID, SWELLS, OSTINATO, CHORALE, TINTINNABULI, POINTILLIST, NSTYLE };   /* appended: 0-5 keep their indexes (core/levels.hpp's LEVEL_FIX has only those) */
enum Role { MELODY, COUNTER, ACCOMP, BASS, OFF };        /* step 1: OFF silences the voice; the others play their style */
enum BassMode { HOLD, BASS_PEDAL, BASS_OFF, BASS_WALK };
enum Refit { RF_DEGREE, RF_TRANSPOSE };                 /* ostinato: refit by chord degree / fixed transposition from the first chord */
enum Voicing { VO_CLOSE, VO_OPEN, VO_DROP2 };
enum TMode { TT_ABOVE, TT_BELOW, TT_ALT };              /* tintinnabuli: nearest triad tone above / below / alternating */
enum Approach { AP_CHROMATIC, AP_SCALE, AP_FIFTH };
enum Orn { ORN_NONE, ORN_GRACE, ORN_TRILL, ORN_MORDENT, ORN_SLIDE };
enum When { INSIDE, ENTER };
enum Field : uint64_t { F_STYLE = 1u, F_ROLE = 2u, F_RATE = 4u, F_LO = 8u, F_HI = 16u, F_LEN = 32u, F_VAR = 64u, F_ACC = 128u,
    F_GRID = 256u, F_SPAN = 512u, F_TONES = 1024u, F_PEDAL = 2048u, F_DIR = 4096u, F_SPREAD = 8192u,
    F_PNOTE = 1u << 14, F_FOLLOW = 1u << 15, F_PULSES = 1u << 16, F_STEPS = 1u << 17, F_ROT = 1u << 18,
    F_ATTACK = 1u << 19, F_RELEASE = 1u << 20, F_PEAK = 1u << 21,
    F_REFIT = 1ull << 22, F_VOICING = 1ull << 23, F_NVOICES = 1ull << 24, F_RESTRIKE = 1ull << 25, F_STRICT = 1ull << 26, F_ANSWERS = 1ull << 27,
    F_TMODE = 1ull << 28, F_SILENCE = 1ull << 29, F_PLEN = 1ull << 30, F_ORN = 1ull << 31, F_ORN_EVERY = 1ull << 32, F_ORN_PROB = 1ull << 33,
    F_ORN_SPEED = 1ull << 34, F_GLIDE = 1ull << 35, F_GLIDE_IV = 1ull << 36, F_MICRO = 1ull << 37, F_ALL = (1ull << 38) - 1 };   /* one bit per key: a layer holds only what it sets */
enum BassField : uint32_t { B_MODE = 1u, B_PEDAL = 2u, B_NOTE = 4u, B_APPROACH = 8u, B_BEFORE = 16u, B_WRATE = 32u, B_ALL = 63u };
static const int MAX_COLS = 16, NCHORD = 64, NSECTION = 16, NZONE = 12, PHRASE_BARS = 2, NVOICE = 3;

struct Voice {
    uint64_t mask = 0;                                /* which fields this layer sets (the route sets all) */
    uint8_t style = FREE, role = ACCOMP, rate = 2;    /* rate: a step, in sixteenths (1 2 3 4 6 8 12 16) */
    uint8_t lo = 48, hi = 84;                         /* register, MIDI */
    float len = 0.9f, variation = 0;                  /* share of the step a note fills; 0 = exactly as set */
    uint8_t acc[MAX_COLS];                            /* accent per column, 0-100 */
    int8_t grid[MAX_COLS];                            /* chord degree per column (0 root, 1 3rd, 2 5th, 3 7th, 4 9th), -1 rest */
    uint8_t span = 1, tones = 0x07;                   /* arpeggio: octaves; strum, swells: chord degrees, a bit each */
    uint8_t pedal = 0, pedal_note = 50, follow = 1;   /* pedal: 0 root, 1 fifth, 2 a fixed note; follow the chord */
    uint8_t dir = 0; float spread_ms = 40;            /* strum: 0 up, 1 down, 2 alternating; the roll */
    uint8_t pulses = 5, steps = 8, rot = 0;           /* euclidean */
    float attack = 0.3f, release = 0.4f, peak = 0.8f; /* swells: attack and release as shares of the note; level */
    uint8_t refit = RF_DEGREE;                        /* ostinato (also grid/acc as arpeggio) */
    uint8_t voicing = VO_CLOSE, nvoices = 4, restrike = 16; float strict = 1;   /* chorale: restrike in sixteenths; voice-leading strictness 0..1 */
    uint8_t tvoice = 0, tmode = TT_BELOW;             /* tintinnabuli: the voice it answers (0..2) */
    float sil_min = 0.25f, sil_max = 1.5f, plen = 0.15f;   /* pointillist: seconds of silence between notes, a note's length */
    uint8_t orn = ORN_NONE, orn_every = 0; float orn_prob = 0.3f, orn_speed = 1;   /* ornaments: every n-th note (0: by chance), speed x (1 = a 1/32 at 96 bpm) */
    float glide_ms = 0; uint8_t glide_iv = 0; int8_t micro[5] = { 0, 0, 0, 0, 0 };   /* glides (iv: 0 every move, 1 steps <= 2 semitones, 2 leaps >= 5); cents per chord degree */
    Voice() { for (int i = 0; i < MAX_COLS; i++) { acc[i] = 70; grid[i] = (int8_t)(i % 3); } }
};
struct Bass { uint32_t mask = 0; uint8_t mode = HOLD, pedal = 0, note = 38; uint8_t approach = AP_CHROMATIC, before = 1, wrate = 4; };   /* walk: before = beats before the bar's end that approach the next chord; wrate in sixteenths */   /* pedal: 0 key root, 1 key fifth, 2 note */
struct Over { bool used = false; Voice v[NVOICE]; Bass bass; uint8_t blend = 0, when = INSIDE; uint64_t zone = 0; };
static const int MOTIF_MAX = 8, CHAIN_MAX = 16;
enum Basis { CHORD_DEG, SCALE_DEG };
enum Op { OP_REPEAT, OP_SEQ, OP_INVERT, OP_RETRO, OP_AUGMENT, OP_DIMINISH, OP_FRAGMENT, OP_CADENCE, OP_ROTATE, NOP };   /* appended: rotate (seq 1) */
extern const char *const OP_NAMES[NOP];                  /* the ops by name - the one table (composer.cpp; the page's drift test reads it) */
/* an op's arg for the form's dev and Melody's chain: seq +-7, rotate +-63, fragment 1-64, the others 0 (junk: the low end, or 0) */
inline int8_t clamp_arg(int op, double a) {
    const double lo = op == OP_SEQ ? -7 : op == OP_ROTATE ? -63 : op == OP_FRAGMENT ? 1 : 0, hi = op == OP_SEQ ? 7 : op == OP_ROTATE ? 63 : op == OP_FRAGMENT ? 64 : 0;
    if (!std::isfinite(a)) a = lo > 0 ? lo : 0;
    return (int8_t)(a < lo ? lo : a > hi ? hi : a);
}
inline int wrap(int d, int n) { return ((d % n) + n) % n; }   /* a degree into a table of n: never negative (a developed degree may go below 0) */
enum Cadence { CAD_FULL, CAD_HALF, CAD_DECEPTIVE };
enum Others { OTH_HOLD, OTH_THIN, OTH_STOP };            /* what the other voices do on a cadence's last chord */
struct MNote { int8_t deg = 0, oct = 0; uint8_t start = 0, len = 4; uint8_t acc = 70; uint8_t tag = 0; };   /* start/len in sixteenths; tag: the caller's index, carried by develop */
struct Motif { uint8_t basis = CHORD_DEG, bars = 1, n = 0; MNote note[MOTIF_MAX]; };
struct ChainStep { uint8_t op = OP_REPEAT; int8_t arg = 0; uint8_t from = 0, to = 0;      /* chord steps, inclusive */
                   uint8_t cad = CAD_FULL, others = OTH_THIN; float strength = 1; };
static const int REL_MAX = 12;
enum RelType { R_CANON, R_CALL, R_HOCKET, R_HETERO, R_MOTION, R_UNISON, R_DENSITY, NREL };
enum Transform { T_NONE, T_INVERT, T_RETRO };
enum AnswerSrc { A_OWN, A_HALF, A_MIRROR };
enum Split { S_ALT, S_EVERY, S_MASK };
enum Motion { M_CONTRARY, M_PAR3, M_PAR6, M_FREE };
enum Meet { U_CADENCE, U_CHANGE, U_NEVER };
struct Relation {
    uint8_t type = R_CANON, a = 0, b = 1, c = 255;   /* voices: a leader/caller/first, b follower/answerer/second, c third (hocket, density: 255 = none) */
    uint8_t from = 0, to = NCHORD - 1; uint64_t zone = 0;   /* chord span; zone (id hash) or 0 = everywhere */
    uint8_t delay16 = 8; int8_t trans = 0; uint8_t transform = T_NONE;   /* canon: delay in sixteenths, transposition in chord degrees */
    uint8_t source = A_OWN, gap16 = 2, on_enter = 0;                     /* call & response */
    uint8_t split = S_ALT, every = 2; uint16_t mask = 0x5555;            /* hocket */
    float offset_ms = 30, ornament = 0;                                  /* heterophony */
    uint8_t motion = M_CONTRARY; float strength = 1;                      /* motion rule (strength: chance, 1 = strict) */
    uint8_t meet = U_CADENCE, octave = 0;                                /* unison: 0 unison, 1 octaves */
    uint8_t cap = 8; uint8_t weight[3] = { 1, 1, 1 };                     /* shared density: notes per bar, voice weights */
};
struct Cfg { bool on = false; uint32_t seed = 1; Voice v[NVOICE]; Bass bass;
             Over chord[NCHORD], section[NSECTION], zone[NZONE]; int nzone = 0;
             Motif motif; ChainStep chain[CHAIN_MAX]; int nchain = 0;
             Relation rel[REL_MAX]; int nrel = 0;
             uint8_t develop = 1; };   /* "bars": 1 develop - a chord's later bars vary its first (Piece::comp_bar); 0 repeat */
struct Resolved { Voice v[NVOICE]; Bass bass; int blend = 0; };
/* the motif as developed for one chord step: its notes (times in sixteenths from the phrase's start), the phrase's length */
struct Phrase { int n = 0; MNote note[MOTIF_MAX * 2]; uint8_t len16 = 16; bool cadence = false; uint8_t cad = CAD_FULL, others = OTH_THIN; float strength = 1; bool last = false;
                int step = -1; };   /* the chain step covering the chord (-1: none, repeat) */

uint64_t id_hash(const char *s);                      /* FNV-1a 64: a zone's point id */
void comp_of(const Json *j, Cfg &c);                  /* the route patch's "comp"; absent: c.on = false */
double rand01(uint32_t seed, long long bar, int voice, int n);   /* the composition's own seeded draw, [0, 1) */
/* the settings in force this bar: route <- section <- chord <- zones (inside, or entered within PHRASE_BARS: `entered`);
   a chord past the progression's length or a section past the place's count is ignored */
void resolve(const Cfg &c, int chord, int nchord, int section, int nsection, const uint64_t *inside, int ninside,
             const uint64_t *entered, int nentered, Resolved &out);
/* once a bar: the discrete settings taken at once, the continuous ones (len, variation, spread, swell) a 1/blend step closer */
void glide(Voice &cur, const Voice &target, int blend);
/* the motif as developed for chord step `chord` (the chain step covering it, a later step winning; else repeat);
   `last`: chord is that step's last (a cadence's: its note is the phrase's last). Plain data, no heap: the audio thread calls it once a bar */
void motif_step(const Cfg &c, int chord, Phrase &out);
/* the motif op on n notes of a phrase of L sixteenths (or steps): out holds the developed notes (clipped to the phrase, one per
   start - the later kept); returns the count; *outL the phrase's length after (augment: min(2L, maxL)). cap: out's size.
   rotate: starts move by arg mod L, out sorted by start; other ops keep the input's order. n: at most DEVELOP_MAX (a 64-step
   pattern), more ignored. No heap: the audio thread calls it */
static const int DEVELOP_MAX = 64;
int develop(const MNote *in, int n, int L, uint8_t op, int8_t arg, int maxL, MNote *out, int cap, int *outL);
/* the relations acting at chord `chord` with the walker inside `inside` zones: indices into c.rel, at most REL_MAX */
int relations_in_force(const Cfg &c, int chord, const uint64_t *inside, int ninside, int *out, const uint64_t *recent = nullptr, int nrecent = 0);   /* recent: zones entered within PHRASE_BARS - a call with trigger "enter" is in force on those, the walker inside or not */
}
