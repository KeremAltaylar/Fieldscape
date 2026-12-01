# Sequencer Form Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Longer, formal, varying sequences on the three sequencing point devices: (1) a shared Form layer in the core — sections A B C F X in an arrangement with primes, on the route's bar clock, deterministic; (2) Melody with 1–64-step patterns A/B/C, chain development on repeats, phrase rules, per-step probability and conditions, and a seeded phrase generator; (3) Rhythm with per-hit cycles, fills and builds, ratchets, groove, an accent cycle, density over the form and mutation; (4) Grains with scenes morphing over the form, a step lane, scan and pitch spread.

**Architecture:** `core/form.hpp` (namespace `form`, header-only — no build list changes anywhere): the form's parse, `at(bar)`, the condition table and a seeded `Stream` over `comp::rand01`. A point whose `rhythm` holds `form` is in **grid mode**: `rhythm_step` derives its step from the piece's transport (`ticks`) and draws only from its own seed; a point without it runs today's code path, byte for byte. Melody's development reuses the route chain through `comp::develop()`, extracted from `motif_step`. Everything is stored inside `properties.rhythm`, which the web engine, Android and iOS already hand to `fs_piece_rhythm_add` verbatim, so the apps need a rebuild, not code. The page mirrors the tables in `web/seq-model.js` (`FsSeqModel`, with `clean`) and draws one form strip (`web/seq.js`) in all three panels.

**Tech Stack:** C++17 core → wasm (em++ `-O1`, built on the Mac: `sh tools/mac-wasm.sh`), Android NDK, iOS on the Mac mini, plain JS page, node tests, headless-Chrome browser tests against `node tools/serve.mjs 8765`.

**Spec:** `docs/superpowers/specs/2026-12-01-sequencer-form-design.md` — read it first; key names, ranges and defaults are its tables and are not repeated here.

## Global Constraints

- **Kerem's open questions come first.** The spec has three, each with a default. The controller asks Kerem (or records "do as you recommend") in `scratch/seq-ledger.md` before Part 1 Task 1; a changed answer changes the tasks that name it. The spec's **Decisions** are binding unless he overturns one.
- **Kept (A-1):** a point with no `rhythm.form` and none of the new keys renders **byte-identical** to main `39bcc43` — the three hashes recorded in Part 1 Task 1 (`SEQ_KEPT_*`), the FX block's dry hash `3188419885914509479`, `ROUTE_NOTES_HASH`, `fs_piece_test_kept`. The old path draws from `Piece::rnd` exactly as many times, in the same order, as today: new draws use `form::draw`/`form::Stream` only.
- **No silent upgrade (A-2):** the page writes `form` or any new key only when a new control leaves its default (`FsSeqModel.clean`). Opening a panel, playing, or editing an old control never does.
- **Deterministic (A-3):** grid points: same seed + same bar → same notes; the tests render twice and compare, and render with a different global draw seed and compare.
- **Clock:** the form advances on the transport's bars (`ticks / 16`), never on the walk (Decision 1). Tempo-locked: every step time comes from the tick grid; groove only delays.
- **Audio thread:** nothing new allocates, locks, sorts or simulates in `rhythm_step`/`render`; `RhythmCfg` stays a POD with fixed arrays (it is copied through `Inbox::ROp`); the patch read (`fs_piece_rhythm_config` / `rhythm_of`) stays ≤ 1 ms warm with a maximal JSON (on the web it runs on the audio thread).
- **Cost (A-9)**, wasm `-O1`, Node, 128 frames, 48 kHz, the PC idle: four grid points with every feature on beside an fm/fm/am arpeggio route — p99.9 < 1.0 ms, ≤ 2 blocks over 1.5 ms after warm-up; the new features' added mean ≤ 0.02 ms a block over the same points without them. Printed as `RESULT seqcost …` lines; `core/tests/run.py` turns them into rows **Q**. A budget that cannot be met is reported to the controller, not relaxed.
- **Nothing clicks, nothing jumps (A-8). The click metric**, used by every "no click" check: over the 50 ms after a change, `max |y[n] − 2y[n−1] + y[n−2]|` ≤ 4 × its maximum over the 500 ms before (the `click` lambda in `core/test.cpp`'s `test_fx`, lifted to a file-level helper in Part 1 Task 1). Level: a section change at equal density ± 1 dB; a scene morph's 100 ms RMS inside the two scenes' levels ± 1.5 dB.
- **Storage:** backward compatible — a missing key is today's behaviour; junk clamps or drops, never crashes (A-10). The core's tables (conditions, ops, section defaults) are mirrored in `web/seq-model.js`; `tests/seq-model.test.mjs` reads the C++ lines and fails on drift. Patch version untouched (points carry no version).
- **Rulebook:** invoke `studio-rulebook` (core + audio + web) before any UI or sound task. C-1 tokens only (`Design System/Tokens.md`), C-5 states, C-8 toggle not scrollbar, C-9 fixed grid, C-13 mock approved by Kerem before a panel is built, nothing under `--t-xs`, V-2: the point panel's overflow and child spill **not worse than main `39bcc43`** at 1440×900 and 1024×700 (measured in Part 1 Task 9, recorded in the ledger) **and** a screenshot. The 1024×700 patch-screen overflow is pre-existing and out of scope.
- **Supabase egress:** browser tests use recordings generated in the page (as `web_melody.mjs`'s `WAV`); never tour live points; never loop `core/tests/web_sound.mjs`. Core tests use synthetic PCM.
- **Builds:** wasm and the test programs link on the Mac (Smart App Control blocks `wasm-ld.exe` here): `sh tools/mac-tests.sh`, `sh tools/mac-wasm.sh`. Every new C export goes into **both** `web/build.sh` and `web/build-lab.sh`; `cmp web/core.wasm web/core-lab.wasm` must pass. `core/form.hpp` is header-only: no CMake, Xcode or build-list change.
- **Tests per task:** the fast runs (`node build/stretch-tests/core_test.js seq`, `node build/stretch-tests/composer_test.js`, `npm test`, one browser suite). `python core/tests/run.py` (20 min, alone, PC idle) runs **once per part**, in its verify task.
- **Branches** `seq-1`, `seq-2`, `seq-3`, each from main after the previous part is live. Merge and push only on Kerem's OK; ask Kerem before starting the cloudflared tunnel. Check `git status` after each subagent (no force-added ignored files, no leftover background runs). Never commit `lab2.html` or `scratch/*-ledger.md` files of other work.
- **Versions:** tags `v8.1-seq-melody-live`, `v8.2-seq-rhythm-live`, `v8.3-seq-grains-live` and `TEST_BUILD` 24, 25, 26 — or the next free numbers if other work (fx-2…4) lands first. Backup: `node --env-file=.env.local tools/backup.mjs <tag>`, APK copied into it.

## Review Focus

1. A point with no `form`: every `rnd()` call in `rhythm_step`, `fire_grains`, `fire_melody` still happens, in order, and nothing new runs — Part 1 Tasks 1, 4, 5; Part 2 Task 2; Part 3 Task 2.
2. A point that comes into hearing mid-form (added at bar 5, or removed and re-added) plays what it would have played all along; mutation's replay is bounded (≤ 64 loops) and allocation-free — Part 1 Task 5, Part 2 Task 2.
3. A section change, fill or mutation while a long melody note, a ratchet, a hit's stretch tail or a burst of 400 ms grains rings: nothing is cut (click metric), nothing doubles — Part 1 Task 5, Part 2 Task 2, Part 3 Task 2.
4. Junk JSON (`"order":"ZZZ"`, 300 tokens, `len` 999, 500 steps, 40 chain entries, `"bars":"x"`, scenes of strings): clamped or dropped, never a crash, the read still ≤ 1 ms — Part 1 Tasks 2, 4.
5. The page: opening an old point's panel and editing old controls never writes `form` (else the point silently changes phase) — Part 1 Task 10.

---

## File structure

| File | Responsibility | Part·Task |
|---|---|---|
| `core/form.hpp` | the form: parse, `at()`, conditions, `draw`/`Stream` | 1·2 |
| `core/composer.hpp`, `core/composer.cpp` | `comp::develop()` extracted from `motif_step`; `OP_ROTATE`; `MNote::tag` | 1·3 |
| `core/piece.cpp`, `core/fieldscape.h` | configs (`MelCfg`, `HitCfg`, `GrainCfg`, `RhythmCfg.grid/form`), grid stepping, the devices' new behaviour, `fs_piece_form` | 1·4–6, 2·1–2, 3·1–2 |
| `core/engine.cpp`, `web/core-worklet.js`, `web/build.sh`, `web/build-lab.sh` | `fs_engine_form`; the worklet posts `form` | 1·6 |
| `core/test.cpp` (block `test_seq`, argv `seq`), `core/tests/composer_test.cpp` (`test_form`, `test_develop`), `core/tests/run.py` (rows Q) | the tests and cost lines | every part |
| `web/seq-model.js`, `tests/seq-model.test.mjs` | the page's tables, defaults, `clean`, presets, `generatePhrase` | 1·8, 2·3, 3·3 |
| `design/seq/melody-mock.html`, `rhythm-mock.html`, `grains-mock.html` | the mocks (human gates) | 1·9, 2·5, 3·5 |
| `web/seq.js`, `web/seq.css`, `index.html`, `core/tests/web_melody.mjs`, `core/tests/web_rhythm.mjs`, `core/tests/web_grains.mjs` | the form strip, the three panels, browser tests | 1·10, 2·6, 3·6 |
| `Chrome.kt`, `App.swift` | `TEST_BUILD` only | 1·11, 2·7, 3·7 |

---

# Part 1 — the Form and Melody (branch `seq-1`)

### Task 1: The kept hashes (the guard before anything changes)

**Files:** `core/test.cpp`.

**Interfaces (Produces):** `static void test_seq()` (called from `main`, and alone by `core_test.js seq`, as `fx`); file-level helpers lifted from `test_fx`: `static uint64_t hash_f(const std::vector<float>&)`, `static double click_at(const std::vector<float>& stereo, double at_s, double sr)`; `static std::vector<float> point_render(const char *rhythm_json, int kind, double secs, unsigned draw_seed, double add_at_s = 0, NoteLog *log = nullptr)` — a piece, the clean route of the existing Melody test (`tempo 90`, `m7`, voices/bed/zones off), the point added at `add_at_s`, synthetic sources (hits: four 0.3 s decaying 220/330/440/660 Hz tones; grains/melody: 4 s of the 8c test's low-passed noise + a 220 Hz sine half), walked at 0.3, stereo interleaved, `fs_piece_test_hooks(pc, fixed_draw, &seed, log_note, log)`.
- [ ] **Step 1: Failing test:** `seq kept`: six renders of 20 s — hits `{}` and the full old config `{"steps":48,"div":"8n","idiom":0.6,"sentenceBars":4,"follow":0.5,"resonate":0.3,"voices":{"low":{"pulses":5,"rotate":3,"crush":0.4,"delayWet":0.3,"stretch":0.5}}}`; grains `{}` and `{"grains":{"pulses":7,"count":12,"vary":0.6,"roam":0.8,"mix":0.7},"resonate":0.5,"body":2}`; melody `{}` and `{"melody":{"vary":0.5,"lo":"36","gate":0.5}}` — each `hash_f` asserted equal to `SEQ_KEPT_H0, H1, G0, G1, M0, M1` (constants, first 0).
- [ ] **Step 2:** `sh tools/mac-tests.sh && node build/stretch-tests/core_test.js seq` — FAIL (prints the six hashes). Check `git log -1` is still `39bcc43`'s `core/piece.cpp` (`git diff 39bcc43 -- core/piece.cpp` empty), then write the printed values in as the constants, with the comment `/* recorded on 39bcc43 (v8.0), before the sequencer work */`. Also assert two renders of each are identical (the harness is itself deterministic).
- [ ] **Step 3:** GREEN. **Commit** `seq 1: the kept hashes of hits, grains and melody points before any change`.

### Task 2: `core/form.hpp` — the form

**Files:** Create `core/form.hpp`; modify `core/tests/composer_test.cpp` (a `test_form()` called before "composer ok").

**Interfaces (Produces):**
```cpp
#include "json.hpp"
#include "composer.hpp"     /* comp::rand01 */
namespace form {
enum Sec { A, B, C, F, X, NSEC };                            /* F fill, X break */
static const int ORDER_MAX = 16, FORM_BARS_MAX = 256;
enum Cond { C_ALWAYS, C_1_2, C_2_2, C_1_4, C_2_4, C_3_4, C_4_4, C_FILL, C_NOT_FILL, C_FIRST, C_NOT_FIRST, C_LAST, NCOND };
extern const char *const COND_NAMES[NCOND];                  /* "always","1:2","2:2","1:4","2:4","3:4","4:4","fill","!fill","first","!first","last" - ONE PER LINE: the page's test reads them */
struct Section { uint8_t bars; float density; int8_t pat; uint8_t dev_op; int8_t dev_arg; bool dev_auto; uint8_t scene, glide; };
extern const Section DEFAULTS[NSEC];                         /* the spec's section table; F's pat/scene = 255 "the section before" */
struct Cfg { bool present = false, on = false; uint32_t seed = 1; uint8_t fill = 0; float vary = 0.5f;
             Section sec[NSEC]; uint8_t order[ORDER_MAX]; bool prime[ORDER_MAX]; int n = 1; int bars = 4; };   /* POD */
void form_of(const Json *j, Cfg &c);                         /* absent -> present false; junk clamped; order parsed from the string */
struct Pos { int idx, sec; bool prime; int bar_in, bars; long long start_bar, pass; bool fill; int to_change; int prev_sec; };
Pos at(const Cfg &c, long long bar);                         /* on false: one endless A from bar 0 */
bool cond_ok(int cond, int loop, int loops_in_section, bool fill);   /* loops_in_section: how many loops this occurrence holds */
inline double draw(uint32_t seed, long long bar, int lane, int n) { return comp::rand01(seed, bar, lane, n); }
enum Lane { L_PROB = 1, L_VARY, L_HUMAN, L_GRAIN, L_MUT, L_RATCHET, L_PRIME, L_PSPREAD };
struct Stream { uint32_t seed; long long bar; int lane, n = 0; double operator()() { return draw(seed, bar, lane, n++); } };
}
```
All functions `inline` (header-only: no build list changes).
- [ ] **Step 1: Failing tests** (`test_form`): parse the spec's JSON example field for field; `{}` → `present` true, `on` false, defaults; absent → `present` false. `at`: order `"A A B A' C"`, bars A 4 B 4 C 4 → bar 0 `{idx 0, A, bar_in 0}`, bar 4 `{idx 1, A}`, bar 8 `B`, bar 12 `A, prime`, bar 16 `C`, bar 19 `to_change 1`, bar 20 `{idx 0, pass 1}`, bar −1 never asked (bar ≥ 0); `fill 8` with A bars 16 → bar 7 and 15 fill, bar 8 not; an F section is fill on all its bars; `on false` → bar 1000 `{A, start_bar 0, bar_in 1000}`. Junk: `"order":"ZZZ"` → `"A"`; 300 tokens → 16; `"bars":"x"` → 4, `0` → 1, `99` → 16; total bars clamp at 256 (the last sections dropped, n ≥ 1); `"seed":-5` → a valid uint32. `cond_ok`: the table on loops 0–7 of an 8-loop occurrence, fill/no fill. `draw`: 1e5 draws mean 0.5 ± 0.01; the same args twice equal; `Stream` sequences repeat.
- [ ] **Step 2:** RED (`sh tools/mac-tests.sh && node build/stretch-tests/composer_test.js`), implement, GREEN.
- [ ] **Step 3: Commit** `seq 1: the form - sections, order, primes, the bar math, seeded draws`.

### Task 3: `comp::develop` — the route chain, shared

**Files:** `core/composer.hpp`, `core/composer.cpp`, `core/tests/composer_test.cpp` (`test_develop`).

**Interfaces (Produces):**
```cpp
enum Op { OP_REPEAT, OP_SEQ, OP_INVERT, OP_RETRO, OP_AUGMENT, OP_DIMINISH, OP_FRAGMENT, OP_CADENCE, OP_ROTATE, NOP };   /* ROTATE appended */
struct MNote { int8_t deg = 0, oct = 0; uint8_t start = 0, len = 4; uint8_t acc = 70; uint8_t tag = 0; };   /* tag: the caller's index, carried */
/* the motif op on n notes of a phrase of L sixteenths (or steps): out holds the developed notes (clipped to the phrase, one per
   start, as motif_step did); returns the count; *outL the phrase's length after (augment: min(2L, maxL)). cap: out's size. */
int develop(const MNote *in, int n, int L, uint8_t op, int8_t arg, int maxL, MNote *out, int cap, int *outL);
```
`motif_step` keeps its chain lookup and cadence handling and calls `develop(m.note, m.n, L, st.op, st.arg, 32, o.note, MOTIF_MAX * 2, &L2)`. `OPS` gains `"rotate"` (arg ±1…63: starts move by arg mod L).
- [ ] **Step 1: Failing tests:** `test_develop` on the line degrees `0 2 1 4` at starts `0 1 2 3`, L 8: seq +2 → `2 4 3 6`; invert → `0 −2 −1 −4`; retro → degrees `4 1 2 0` at starts `4 5 6 7`; augment (maxL 64) → starts `0 2 4 6`, L 16; diminish → 8 notes; fragment 2 → 2 notes; rotate +3 → starts `3 4 5 6`; rotate −1 → starts `7 0 1 2` (sorted by start in out); `tag` follows each note; cap 3 → 3 notes. And the guard: `ROUTE_NOTES_HASH` and every existing composer test unchanged (composer_test passes; `core_test.js` row 0 passes).
- [ ] **Step 2–4:** RED, extract (no behaviour change for the route), GREEN (composer_test + `core_test.js`).
- [ ] **Step 5: Commit** `seq 1: comp::develop - the route chain's ops in one function, rotate added`.

### Task 4: Melody's config and grid mode (read only, nothing plays differently yet)

**Files:** `core/piece.cpp`, `core/test.cpp`.

**Interfaces (Produces):**
```cpp
struct MelStep { int8_t d = -1, s = 0, o = 0; bool acc = false; uint8_t p = 100, c = 0; };   /* d -1: rest */
struct MelPat { uint8_t len = 16; MelStep st[64]; };
struct MelCfg { MelPat pat[3]; uint8_t npat = 1; /* B, C absent: copies of A */
    struct { uint8_t op; int8_t arg; } chain[8]; uint8_t nchain = 1; uint8_t cadence = 0 /* off root fifth auto */, breath = 0;
    MelSlice sl[8]; int ns = 0; int lo = 48, hi = 72; double gate, vary, attack, decay, sustain, release, gain, mix; };
struct RhythmCfg { ...; bool grid = false; form::Cfg form; };   /* grid = form.present */
```
`rhythm_of` reads `melody.len`, up to 64 `steps` (5th/6th fields `p`, `c`, clamped), `pats[0..1]`, `chain` (op names through the same names as `comp`, args clamped −63…63, fragment 1–64), `cadence`, `breath`, and `form::form_of(j->get("form"), r.form)`; `r.grid = r.form.present`. `MEL_LINE`'s default fills `pat[0]` as today.
- [ ] **Step 1: Failing tests** (`test_seq`): a JSON with every new key reads back (a test getter `fs_piece_test_rhythm_cfg(const char *json, char *out, int size)` that prints the parsed config as JSON — add to `fieldscape.h` under tests); `{"melody":{}}` → len 16, every `p` 100, `c` 0, npat 1, nchain 1 repeat, grid false; Review Focus 4 junk → clamps, 64 steps max, 8 chain entries; **patch read**: `fs_piece_rhythm_config` with a maximal JSON (3 × 64 steps, 16 tokens, 8 chain) warm ≤ 1.0 ms (median of 50 after 5 warm-up, the existing timing pattern); `seq kept` still passes.
- [ ] **Step 2–4:** RED, implement, GREEN (`core_test.js seq`, then the whole `core_test.js` once).
- [ ] **Step 5: Commit** `seq 1: melody's patterns, chain, phrase rules and the form read into the config`.

### Task 5: Melody plays the form

**Files:** `core/piece.cpp`, `core/test.cpp`.

- `Rhythm` gains `long long g0 = -1` (unused unless grid). In `rhythm_step`, for `R.melody && r.grid`: the tick `k = ticks − 1`; `Pos p = form::at(r.form, k / 16)`; stride from `r.div`; `rel = k − 16·p.start_bar`; fire only when `rel % stride == 0`; `n = rel / stride`. The section's pattern `pat = p.sec`'s `pat` (F: the previous section's; −1: nothing); `len = pat.len`; `loop = n / len`, `i = n % len`; loops in the occurrence `= ceil(16·bars / stride / len)`. The step to play: the pattern developed by (prime ? the section's `dev` : repeat) then by `chain[loop % nchain]` — computed **once per loop start** into `R.mdev` (a `MNote[64]` + count kept in `Rhythm`, no allocation) via `comp::develop`; a step's `tag` gives back its slice/octave/p/c. `breath`: the last `breath` steps of the occurrence rest. Probability: `form::draw(seed, bar, L_PROB, i + 64·loop) < p/100`. Condition: `form::cond_ok`. Cadence: the last sounding step of the occurrence (found when the loop is developed) has its degree set to 0 (root) or 2 (5th) (auto: 0 when the next section is A or the form wraps, else 2). `vary` draws from a `form::Stream{seed, bar, L_VARY}`. `fire_melody` takes the step and a draw function (`rnd` for the old path, the stream for grid) — degrees beyond 0–4 fold by octaves.
- Old path (`!r.grid`): `R.mstep = (R.mstep + 1) % pat[0].len` (16 → today), `pat[0]` only, draws from `rnd` exactly as today.
- [ ] **Step 1: Failing tests** (`test_seq`, note logs from `on_note` role 30 with tick times; the slice a 220 Hz sine):
  1. polymeter: A `len 5`, steps all on, no form keys but `"form":{}` → onsets every step; degree pattern period 5 steps across bar lines for 8 bars.
  2. sections: `order "A B"`, A all root, B all 5th, bars 2 → bars 0–1 root, 2–3 5th, 4 root (pass 1).
  3. chain `[["repeat",0],["seq",1]]`, A len 4 in a 1-bar section at 16n → loop 0 degrees as written, loop 1 each +1, loop 2 as written.
  4. prime: `order "A A'"`, A dev `["invert",0]` → the second section's degrees = `develop(A, invert)` note for note; `"auto"` with two seeds picks a valid op and the same op on every pass.
  5. probability 50 on all 16 steps, 400 loops: 50 ± 5 % play; the log twice identical; another `form.seed` → a different log.
  6. conditions: `1:2` steps only on even loops; `fill` steps only in an F section and on fill bars of `fill 4`; `first` only on loop 0.
  7. cadence auto, `order "A B"`: the last note of A's occurrence is the 5th, of B's the root; `breath 2`: the last two steps of each occurrence silent.
  8. join (A-3): added at bar 0 and at bar 5 → the logs from bar 7 on are identical (times and frequencies).
  9. independence: two renders with different `fixed_draw` seeds, route voices off → output bit-identical.
  10. clicks: a 4-bar form with gate 1, attack 0.3, release 0.6 (long notes) — click metric ≤ 4 at each section start; RMS of the bar before vs after each section change ± 1 dB when both sections are the same pattern.
  11. `seq kept` still passes (old path untouched).
- [ ] **Step 2–4:** RED, implement, GREEN (`core_test.js seq`, then all of `core_test.js`).
- [ ] **Step 5: Commit** `seq 1: melody plays its form - sections, chain on repeats, primes, probability, conditions, cadence`.

### Task 6: The live read

**Files:** `core/piece.cpp`, `core/fieldscape.h`, `core/engine.cpp`, `web/core-worklet.js`, `web/build.sh`, `web/build-lab.sh`, `core/test.cpp`.

**Interfaces (Produces):** `int fs_piece_form(fs_device *d, int handle, float *out4)` — `out4` = order index, bar in section, pass, the step playing; returns 1 for a grid point, 0 otherwise, −1 no such handle (written back by the audio thread with the other point reads). `int fs_engine_form(fs_engine *e, float *out4)` — the watched point (`fs_engine_watch`). The worklet's `live()` posts `form: Float32Array(4)` beside `point` when the export exists.
- [ ] **Step 1: Failing tests:** `fs_piece_form` over 6 bars of `order "A B"` bars 2: index 0,0,1,1,0,0 at the bars' middles; bar in section 0,1,0,1,0,1; pass 0,0,0,0,1,1; a non-grid point → 0.
- [ ] **Step 2–4:** RED, implement, GREEN; `_fs_piece_form,_fs_engine_form` in both build scripts; `sh tools/mac-wasm.sh` (its `cmp` passes); `node core/tests/exports.mjs` if it lists exports.
- [ ] **Step 5: Commit** `seq 1: the form's position, live`.

### Task 7: Cost

**Files:** `core/test.cpp`, `core/tests/run.py`.
- [ ] **Step 1:** In `test_seq`: the route of `composer_test`'s first cost line (fm/fm/am arpeggio-strum-swells) with **four** melody points in grid mode — 64-step A, B, C, chain of 8, probability on half the steps, conditions, cadence auto, form of 16 tokens — 60 s in 128-frame blocks, each block timed (`emscripten_get_now`); the same with the four points' `form` and new keys removed. Print `RESULT seqcost case=melody4 p999=… max=… over15=… mean_ms=… base_mean_ms=… (ok|OVER)` (ok: p99.9 < 1.0, over15 ≤ 2, mean − base ≤ 0.02) and `RESULT seqread ms=… (ok|OVER)` (the Task 4 read, ≤ 1.0).
- [ ] **Step 2:** `run.py`: parse both into rows `Q` ("sequencer cost, four melody points + an arpeggio route", "sequencer patch read, maximal JSON"). Run `core_test.js` alone, three times, record the numbers in `scratch/seq-ledger.md`. Over budget → profile `rhythm_step`'s grid branch first (the develop runs once per loop start, not per step).
- [ ] **Step 3: Commit** `seq 1: the sequencer's cost, measured`.

### Task 8: The model on the page

**Files:** Create `web/seq-model.js` (`window.FsSeqModel`, CommonJS-safe as `web/fx-model.js`), `tests/seq-model.test.mjs`.

**Interfaces (Produces):** `SECTIONS` (letters, labels, defaults — the core's `DEFAULTS`), `CONDS` (`COND_NAMES`, with labels "always", "every 2nd, first", …), `OPS` (names, labels, arg ranges), `PRESETS` (`AABA`, `ABAB`, `ABAC`, `A A' B`, `ABACA`, each also `+ F + X`), `parseOrder(str)` / `fmtOrder(tokens)` (the core's rules), `formAt(form, bar)` (the same numbers as `form::at`, for the strip's preview clock), `melodyDefaults()`, `clean(rhythm, kind)` (drops every new key at its default; drops `form` when nothing new remains **and** `form.on` is false; never touches old keys), `ensureForm(rhythm)` (adds `form` with a fresh seed `1 + floor(random · 2^31)`), `generatePhrase(seed, { slices, len })` → `{ A: {len, steps}, B, C, chain, cadence }` (deterministic: its own splitmix of the seed, the spec's rules).
- [ ] **Tests:** `COND_NAMES`, the op names and every `DEFAULTS` row read from `core/form.hpp` / `core/composer.cpp` equal the model's; `parseOrder` cases of Task 2 (`"ZZZ"` → `["A"]`, 300 tokens → 16, `A'` primes); `formAt` = the Task 2 table; `clean` on `defaultRhythm()` + `melodyOf` output → no `form`, no new key (A-2), and keeps a non-default `len`; the spec's JSON example survives `clean`; `generatePhrase(1, {slices: 8, len: 16})` equals a recorded golden object (written on first run, then frozen — a generator change must be deliberate, since kept seeds recall through it); same seed twice equal; 100 seeds: A ends on degree 0, B on 2; B's successive interval signs are A's mirrored on ≥ 70 % of positions; C has ≤ 60 % of A's notes. RED → GREEN (`npm test`) → commit `seq 1: the model on the page`.

### Task 9: The Melody mock — HUMAN GATE (C-13)

**Files:** Create `design/seq/melody-mock.html` (static; the frame and tokens of `design/points/melody-mock.html`; values from `Design System/Tokens.md` only).
- [ ] **First, the baseline:** on main `39bcc43`, open a draft Melody, Rhythm and Grains point at 1440×900 and 1024×700 and record `scrollHeight − innerHeight` and the worst child spill of `#rp-body` in `scratch/seq-ledger.md` (the "not worse" reference for all three parts).
- [ ] Frames, each at 1440×900 and 1024×700: (1) the Melody panel with the **form strip** (Form on, chips `A A B A′ F C`, bar 6 lit, the playhead, preset menu, fill/vary) and the waveform shortened by the strip's height; (2) the Line column: pattern tabs A B C, `len` 24, page buttons with 17–32 selected and steps past 24 dimmed, the chain chips (repeat · seq +1 · repeat · invert) and cadence/breath; (3) the step popover open with slice, octave, accent, probability 50 %, condition `1:2`; (4) a section chip open (bars, pattern, dev); (5) Generate: seed field, Generate, Keep, three kept chips; (6) states: form off, no recording, finding onsets, sound off ("preview — press Sound"), a 64-step pattern on page 4.
- [ ] Measure every frame (each child's right/bottom inside its container; the overflow not worse than the baseline), contrast every text/surface pair mechanically (C-7), screenshot, show Kerem, **wait for his yes**; record his words and any change in `scratch/seq-ledger.md`; commit `seq 1: the melody mock, approved by Kerem`.

### Task 10: The form strip and the Melody panel

**Files:** Create `web/seq.js` (`window.FsSeq.formStrip(container, { kind: "melody"|"rhythm"|"grains", get, set, live, tempo })`, `FsSeq.pager(...)`), `web/seq.css`; modify `index.html` (`renderMelodyPanel`: strip, pattern tabs, len, pager, popover's p/c, chain chips, phrase rules, Generate/seed/Keep/recall through `FsSeqModel.generatePhrase`, one undo step per generation if the panel has undo; `melodyOf` keeps today's defaults; every new write goes through `FsSeqModel.ensureForm` + `clean`; `<script>`/`<link>` tags; the worklet's `form` read into `core.form`), `core/tests/web_melody.mjs` (extended).
- [ ] **Step 1: Failing browser test** (`web_melody.mjs`; a draft point, the page-made `WAV`, no Supabase): **A-2:** open the panel, play, move `gate`, `vary`, a cell, Generate a line → the stored `rhythm` has no `form` and no new key; set `len` 24 → `form` appears with a seed, `melody.len` 24; page 2 shows steps 17–32, page 3 disabled; a step's probability 50 % and condition `1:2` stored as `[d,s,o,acc,50,1]`; a chain chip added stores `chain`; the strip: preset `ABAC` → `order "A B A C"`; a chip's bars 2 stored; Form off → `form.on` false; Generate → A/B/C stored, seed shown, Keep → `kept` has it, a kept chip restores the same A (deep-equal); with sound on, the lit chip and `core.form[0]` agree over 3 bars; keyboard: Tab reaches every chip and cell, arrows move, Enter opens; **fit:** 1440×900 and 1024×700, panel overflow and spill not worse than the baseline; screenshots `30-melody-form.png`, `31-melody-popover.png`.
- [ ] **Step 2–4:** RED; build to the approved mock; GREEN; also `web_plain.mjs`, `web_mixer.mjs`, `npm test`, `npm run check`.
- [ ] **Step 5: Commit** `seq 1: the form strip and the melody panel - patterns, chain, phrase rules, generate`.

### Task 11: Builds

- [ ] `TEST_BUILD = 24` (`android-app/.../Chrome.kt`, `ios/App.swift`); `sh tools/mac-wasm.sh`; Android `cd android-app && ./gradlew assembleDebug` → `C:/Users/kerem/OneDrive/Desktop/Fieldscape-test-24.apk`; iOS: tar-sync the whole `core/` + `ios/` to the Mac, `sh ios/build.sh` (rc 0). No app UI (Decision 4). Commit `seq 1: Test 24`.

### Task 12: Verify, review, release

- [ ] `sh tools/mac-tests.sh && FS_PREBUILT=1 python core/tests/run.py` (alone, idle; every row incl. FX and Q); `npm test`; `web_melody`, `web_plain`, `web_mixer`, `web_core` once each (not `web_sound`).
- [ ] Whole-branch review by the most capable model available (the diff and the spec, not a summary), the Review Focus list in hand; one fix dispatch; scoped re-review.
- [ ] `scratch/seq-ledger.md`: built, measured (cost, read, click and level numbers), **unverified** (phone CPU; how it sounds on a walk).
- [ ] Test link for Kerem (`node tools/serve.mjs 8765` + the cloudflared tunnel — **ask Kerem before starting it**); he runs `fsListen._gate(true)`. Merge `seq-1` → main and push **only on his OK**; verify live (fetch the deployed `web/core.wasm`, byte-identical to the local one; `FS_URL=https://keremaltaylar.github.io/Fieldscape/ node core/tests/web_melody.mjs` once); tag `v8.1-seq-melody-live`; `node --env-file=.env.local tools/backup.mjs v8.1-seq-melody-live`; copy the APK into the backup; add a "v8.1 — Form and Melody" section to `Notes/FieldArc/Fieldscape-Features.md` in the vault.

---

# Part 2 — Rhythm (branch `seq-2`, from main after v8.1 is live)

### Task 1: Rhythm's config

**Files:** `core/piece.cpp`, `core/test.cpp`.

**Interfaces (Produces):** `HitCfg` gains `uint8_t len = 0 /* 0: steps */; float ratchet = 0; uint8_t rN = 2;`; `RhythmCfg` gains `uint8_t groove = 0 /* straight swing16 swing8 shuffle layback */; float groove_amt = 0; struct { uint8_t len = 0, pulses = 0, rot = 0; float db = 0; } accent; float mutate = 0; uint8_t build = 0;`. `rhythm_of` reads them, clamped (spec section C).
- [ ] **Step 1: Failing tests:** every key reads back through `fs_piece_test_rhythm_cfg`; absent → today's values; junk clamps; the maximal read (four hits with every key + a form) ≤ 1.0 ms warm; `seq kept` (H0, H1) passes.
- [ ] **Step 2–5:** RED, implement, GREEN, commit `seq 2: rhythm's cycles, ratchets, groove, accents, mutation and build read into the config`.

### Task 2: Rhythm plays the form

**Files:** `core/piece.cpp`, `core/test.cpp`.

- Grid hits (`!R.grains && r.grid`): position from the transport as Part 1 Task 5 (`Pos`, `rel`, `n`); per hit `len_s = len ? len : steps`, `at_s = n % len_s`, `loop_s = n / len_s`; pulses `round(pulses_s × density)` with density = the section's × (build ramp: `1 + 0.5·(1 − to_change_frac)` over the last `build` bars when the next section differs) × (fill bar: ×2 for mid and high), clamped 0…len_s; the sentence combo from `(bar / sentenceBars) % 4` when `has_sentence`; prime: rotate `+round(vary·len_s/4)` × (seeded sign). **Mutation:** at `at_s == 0` the flip set for `loop_s` is replayed into `R.mut[s]` (a `uint64_t` bitmask, len ≤ 64) from the occurrence's loop 0 (off-form: from `loop_s − loop_s % 16`): each loop flips `1 + (draw < 0.5)` steps chosen by `form::draw(seed, start_bar, L_MUT, 1000·s + j)`; a flip that would make the set exceed `round(mutate·len_s/4)` instead clears the oldest. The step fires if `euclid ^ mut`. Ratchet: `draw(L_RATCHET) < ratchet (+0.5 in a fill's last beat / build)` → `rN' = min(rN, floor(step_s / 0.025))` starts at `time + i·step_s/rN'`, level −2 dB each, through the same PlayV start (its 20 ms fade). Accent: `euclid_at(pulses, len, rot, n % len)` → `+db`. Groove: the step's time `+ offset(t, amt, k)` (delays only; swing16 odd 16ths `amt·step16/3`, swing8 the off-8ths `amt·step8/3`, shuffle = swing8 and −2 dB on the off-8th, layback beats 2 and 4 `amt·0.020` s). Humanise draws from `form::Stream{seed, bar, L_HUMAN}`.
- Old path unchanged.
- [ ] **Step 1: Failing tests** (note logs, roles 10–13; sources the Task 1 tones):
  1. polymeter: low len 5 pulses 2, mid len 7 pulses 3, high len 16 pulses 5 → each hit's onsets periodic in its own len; the joint pattern returns at step 560 and not before.
  2. density: `order "A X"`, X density 0.15 → ≤ 2 hits a bar in X; A unchanged against the no-form grid render.
  3. fills: `fill 4` → bars 3, 7 have more mid+high onsets than bars 2, 6; low identical.
  4. build 2 before `A → B`: onsets in the 2 bars before the change ≥ those 2 bars earlier.
  5. ratchets: `ratchet 1, rN 4` at 16n 90 bpm → 4 onsets per step 41.7 ms apart ± 1 sample, levels −2 dB steps ± 0.3; at 16n 160 bpm (93.75 ms) → 3 onsets (31.25 ms ≥ 25); click metric ≤ 4 at each retrigger on a sustained 220 Hz source.
  6. groove swing16 amt 1 → odd-16th onsets late by step/3 ± 1 sample, even ones on the grid; layback → beats 2 and 4 late 20 ms ± 1 sample; no onset early, ever.
  7. accent len 3 pulses 1 db 6 → every third step's level +6 ± 0.5 dB.
  8. mutation 0.5 len 16: per loop ≥ 1 step differs from the previous loop; the set never exceeds 2 flips from the original; replay determinism: added at bar 0 vs bar 9 → identical logs from bar 11.
  9. A-3 independence and twice-identical as Part 1 Task 5 (9).
  10. clicks: a section change and a fill while a hit's stretch tail (`stretch 0.8`) rings → click metric ≤ 4; equal-density section change RMS ± 1 dB.
  11. `seq kept` passes.
- [ ] **Step 2–5:** RED, implement, GREEN, commit `seq 2: rhythm plays its form - cycles, density, fills, builds, ratchets, groove, accents, mutation`.

### Task 3: The model

**Files:** `web/seq-model.js`, `tests/seq-model.test.mjs`.
- [ ] `rhythmDefaults()`, `GROOVES` (core order), `clean` for the new keys (per hit and point level), `generateForm(seed, "rhythm")` (a preset + densities: A 1, B 1.3, X 0.15 + `fill 8` + `build 1`, seeded). Tests: groove names equal the core's (read `piece.cpp`); `clean(defaultRhythm())` adds nothing; a non-default `voices.low.len` is kept; generateForm deterministic. RED → GREEN → commit `seq 2: rhythm in the model`.

### Task 4: Cost

- [ ] `test_seq` adds `RESULT seqcost case=hits4 …` (four grid hit points, every hit ratchet 1 rN 4 at 16n, stretch 0.5 on two, mutate 1, accent, groove, form of 16 tokens, beside the arpeggio route; base = the same without the new keys) and `case=mixed4` (two melody + two hits); `run.py` rows Q. Three runs, ledger. Commit `seq 2: rhythm's cost, measured`.

### Task 5: The Rhythm mock — HUMAN GATE (C-13)

**Files:** Create `design/seq/rhythm-mock.html`.
- [ ] Frames at 1440×900 and 1024×700 (and the tabbed layout under 1000 wide): the form strip with density per section (a small bar in each chip); a hit card with `cycle` and `ratchet ×3`, its **pattern | effects** toggle on pattern, and the same card on effects; the pattern drawings with dimmed cells past each cycle and outlined mutated cells; the Phrase column with groove (template + amount and a tiny timing sketch), accent cycle, mutate, build; states: no hits attached, form off, sound off. Measure (not worse than the baseline), contrast, screenshot, **Kerem's yes**, ledger, commit `seq 2: the rhythm mock, approved by Kerem`.

### Task 6: The Rhythm panel

**Files:** `index.html` (`renderRhythmPanel`, `hitCard`, `drawPattern`/`markPattern` for own cycles and mutations — the core's live read `fs_engine_form` gives the step; mutated steps are drawn from `FsSeqModel`'s copy of the replay rule), `web/seq.js` (the strip's density field), create `core/tests/web_rhythm.mjs` (as `web_melody.mjs`: a draft Rhythm point, four page-made WAV hits).
- [ ] **Step 1: Failing browser test:** A-2 on an old Rhythm point (open, play, Generate a pattern, Randomize effects → no `form`, no new key); every new control writes its key (iterate the model's tables); the card's toggle shows effects, then pattern, and the card's height stays within 2 px of today's; the strip's density writes `sections.B.density`; fit as Part 1 Task 10 at both sizes and tabbed; screenshots `32-rhythm-form.png`. RED → build to the mock → GREEN (+ `web_melody`, `npm test`, `npm run check`) → commit `seq 2: the rhythm panel - cycles, ratchets, groove, accents, mutation, the form`.

### Task 7: Builds

- [ ] `TEST_BUILD = 25`; wasm; APK `Fieldscape-test-25.apk`; iOS rc 0. Commit `seq 2: Test 25`.

### Task 8: Verify, review, release

- [ ] As Part 1 Task 12 (run.py once, `web_rhythm` + `web_melody` once, whole-branch review, ledger with unverified = phone CPU with four ratcheting points, test link, merge on Kerem's OK, verify live, tag `v8.2-seq-rhythm-live`, backup + APK, features note).

---

# Part 3 — Grains (branch `seq-3`, from main after v8.2 is live)

### Task 1: Grains' config

**Files:** `core/piece.cpp`, `core/test.cpp`.

**Interfaces (Produces):** `struct Scene { float offset, count, pulses, grain, pitch, pspread, resonate; uint8_t has; /* bitmask of keys set */ };` `GrainCfg` gains `double pspread = 0; Scene scene[4]; uint8_t nscene = 0; bool on_chord = false; bool lane_on = false; uint8_t lane_len = 16; float lane[64]; /* -1 off */ double scan = 0;`. Read and clamped as spec section D.
- [ ] **Step 1: Failing tests:** round trip through `fs_piece_test_rhythm_cfg`; absent → today; junk clamps (5 scenes → 4, `pos` 7 → 1, strings → defaults); maximal read ≤ 1.0 ms; `seq kept` (G0, G1) passes. RED → GREEN → commit `seq 3: grain scenes, lane, scan and pitch spread read into the config`.

### Task 2: Grains play the form

**Files:** `core/piece.cpp`, `core/test.cpp`.

- Grid grains: position as Part 1 Task 5. Per burst, the effective `GrainCfg`: the base fields; the scene target = `scenes[on_chord ? H.chord mod n : section.scene]` (F: the previous section's) with the previous section's scene as the start, interpolated by `min(1, (bars since the section start + step fraction) / glide)` (glide 0: the target at once); integers rounded; prime: `offset + 0.25·vary` (wrapping) and `pitch +` one chord interval chosen by `draw(seed, letter, L_PRIME)`; `scan`: `offset += scan × ((bar mod L) + frac) / L` (L = form bars; off-form 16), wrapped into 0–1; lane on: a burst on step `n % lane_len` when `lane[i] ≥ 0`, at `offset = lane[i]` (roam still applies), the Euclidean pulses skipped; `pspread`: each grain's rate × `2^(round(±draw·pspread)/12)` or the chord interval nearest (as vary's in-harmony jump) when `follow`/`resonate`; every draw from `form::Stream{seed, bar, L_GRAIN}`. `resonate` from a scene goes to the existing glided setting. Old path unchanged.
- [ ] **Step 1: Failing tests** (`fs_piece_point`'s grain marks for positions; the 8c noise source):
  1. scan 1, `order "A A"` bars 4 (L 8), roam 0, scatter 0: mean read position per bar within ±0.03 of `offset + bar/8` (mod 1), monotonic.
  2. lane len 4 `[0.1, -1, 0.6, 0.9]`, roam 0, scatter 0 → bursts on steps 0, 2, 3 only, at 0.1/0.6/0.9 ± 1 %.
  3. scenes: A scene 0 `{count 2, grain 40}`, B scene 1 `{count 16, grain 200}`, glide 2 → at B's second bar line the bursts use count 16 ± 0, grain 200 ± 1; in between, count rises monotonically; 100 ms RMS stays within the two scenes' levels ± 1.5 dB; click metric ≤ 4 across the morph.
  4. sceneOnChord with a two-chord route walked across its change → the scene switches on the bar of the chord change and not before.
  5. pspread 7, follow 0 → grain rates spread over ±7 semitones in whole steps; with resonate 0.5 on a m7 chord → every offset is a chord interval.
  6. prime: `A A'` → A′'s mean position = A's + 0.25·vary (mod 1) ± 0.03, the same on two passes.
  7. A-3 twice-identical, independence, and join (bar 0 vs bar 5 → marks identical from bar 7).
  8. `seq kept` passes.
- [ ] **Step 2–5:** RED, implement, GREEN, commit `seq 3: grains play the form - scenes, lane, scan, pitch spread`.

### Task 3: The model

**Files:** `web/seq-model.js`, `tests/seq-model.test.mjs`.
- [ ] `grainsDefaults()`, `SCENE_KEYS` (the core's order), `captureScene(grains)` / `recallScene(grains, i)`, `clean` for the new keys, `generateForm(seed, "grains")` (four scenes spread over position/size/density, glide 2–4, seeded). Tests: keys equal the core's; `clean` of an old grains object adds nothing; capture → recall round-trips; deterministic. Commit `seq 3: grains in the model`.

### Task 4: Cost

- [ ] `RESULT seqcost case=grains4` (four grid grains points: count 24, grain 300 ms, lane 64, four scenes gliding, scan 1, pspread 7, resonate 0.5 on two, beside the arpeggio route; base = without the new keys) and `case=all4` (one point of each device + a fourth melody); rows Q; three runs, ledger. Commit `seq 3: grains' cost, measured`.

### Task 5: The Grains mock — HUMAN GATE (C-13)

**Files:** Create `design/seq/grains-mock.html`.
- [ ] Frames at 1440×900 and 1024×700: the form strip with a scene number in each chip and the glide drawn as a ramp between chips; the Line column on **lane** (cells as vertical position faders, their positions marked on the waveform) and on **pulses**; the Cloud column with `scan` and `pitch spread`; the **envelope | scenes** toggle on scenes (four slots, Store / Recall, the lamp on the scene playing, `on chord`); the waveform showing the scan's travelling read band; states: no recording, form off (scan over 16 bars, said), sound off. Measure (not worse than the baseline), contrast, screenshot, **Kerem's yes**, ledger, commit `seq 3: the grains mock, approved by Kerem`.

### Task 6: The Grains panel

**Files:** `index.html` (`renderGrainPanel`, `grainWaveStart`'s draw: lane marks and the scan band), `web/seq.js` (scene + glide in the strip), create `core/tests/web_grains.mjs`.
- [ ] **Step 1: Failing browser test:** A-2 on an old Grains point (open, play, Generate a pattern → no `form`, no new key); lane on writes `grains.lane`, a cell's fader writes its position, the Euclidean rows dim; Store scene 2 captures the current fields, Recall restores them; `on chord` writes `sceneOnChord`; scan/pspread write; the strip's scene/glide write `sections.*`; with sound on the lamp follows the playing scene (`core.form`); fit at both sizes; screenshots `33-grains-form.png`, `34-grains-scenes.png`. RED → build to the mock → GREEN (+ `web_melody`, `web_rhythm`, `npm test`, `npm run check`) → commit `seq 3: the grains panel - scenes, lane, scan, the form`.

### Task 7: Builds

- [ ] `TEST_BUILD = 26`; wasm; APK `Fieldscape-test-26.apk`; iOS rc 0. Commit `seq 3: Test 26`.

### Task 8: Verify, review, release

- [ ] As Part 1 Task 12 (run.py once, `web_grains` + `web_rhythm` + `web_melody` once, whole-branch review, ledger with unverified = phone CPU with one point of each device, test link, merge on Kerem's OK, verify live, tag `v8.3-seq-grains-live`, backup + APK, features note).
