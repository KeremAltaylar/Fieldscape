# Sequencer form: a shared Form, longer Melody, a living Rhythm, Grain scenes (2026-12-01)

Kerem, 2026-12-01 (his words, binding): "I want to improve the melody sequencer and rhythm maker and grain as they make
more complex and longer and variable sequences and like longer and formal ones" — and, after the four suggestions below:
"okay do all these and plan".

1. **A shared Form layer** (once, in the core, used by all three devices): a point holds a few sections (A, B, C, fill,
   break) and an arrangement like `A A B A · C · A' B'`, each section N bars on the route's clock; a prime (A′) is the
   section developed.
2. **Melody:** variable pattern length (1–64 steps, polymeter against the bar); several patterns (they become A/B/C);
   development on repeats reusing the route melody's chain (repeat, sequence ±N, invert, retrograde, rotate, augment…);
   phrase rules (a cadence on the root/5th at a phrase's end; B answers A's contour; written rests); per-step probability
   and conditions (every Nth loop, only in a fill); Generate a phrase from a seed (keep/recall).
3. **Rhythm:** a cycle length per hit (polymeter); fills every 4/8 bars and a build before a section change; ratchets
   (2–4 rapid repeats); swing/groove templates; an accent cycle of its own length; a density curve over the form (sparse
   A, dense B, near-silent break); mutation (each loop changes 1–2 hits; a slider for how far from the original).
4. **Grains:** scenes (snapshots of position, density, pitch spread, grain size, body) morphing over bars and minutes;
   a step lane (grains on steps, each step its own recording position); scan (the read position travels through the
   file over the whole form); scenes may change on chord changes.

The calls Kerem has not made are under **Decisions** (defaults he can overturn) and **Open questions**. Nothing in a
panel is built before its mock is approved by Kerem (C-13).

## What the code is today (found 2026-12-01, main `39bcc43`, v8.0)

- **The three devices live in the route piece, not in the mix.** `core/piece.cpp`: a point set to Rhythm (`audio_mode`
  "hits"), Grains or Melody is a `Rhythm` in `Piece::rh[FS_MAX_VOICES]` (4), added by
  `fs_piece_rhythm_add(d, rhythm_json, kind)` (kind 0 hits, 1 grains, 2 melody) with the point's `properties.rhythm`
  dumped verbatim — by the web engine (`core/engine.cpp`), Android (`jni.cpp`) and iOS (`RouteSound.swift`) alike. **So
  every key added inside `rhythm` reaches the apps with no app code change.** `fs_piece_rhythm_config` re-reads it on an
  edit (`rhythm_of`, on the calling thread; on the web the worklet's message handler is the audio thread: ≤ 1 ms warm).
- **The clock.** `Piece::tick()` runs every sixteenth (`ticks`, never reset; it runs with or without a route, 72 bpm
  before any) and calls `rhythm_step(time)` each sixteenth. Each point counts its own `R.tick`/`R.step` **from the moment
  it was added**, so today a point's pattern phase depends on when the walker came near it. A bar is 16 sixteenths.
  Chords change on `harmony_bar` (a bar line) by the walker's position along the route (`chord_index(t_along)`).
- **Randomness.** One audio-thread stream `Piece::rnd` (xorshift; tests replace it with `fs_piece_test_hooks`) is drawn by
  the route's voices and by every point (hit humanise ±0.6 %, ±0.75 dB; grain scatter, rate, vary; melody vary). So no
  point's output is reproducible on its own. The route composition has its own seeded draw, `comp::rand01(seed, bar,
  voice, n)` (splitmix64, `core/composer.cpp`).
- **Rhythm (hits):** `RhythmCfg` — `steps` 4–64 (one pattern length for all four hits), `div` (step length), `idiom`
  (metric accent), four `HitCfg` (`pulses`, `rotate`, `gain`, `pitch`, crush/drive/delay/stretch); a **sentence**: four
  related pulse/rotate combos per hit (`sentenceSet`) cycled every `sentenceBars` (counted per point). The page's
  `defaultRhythm()` also stores `swing: 0`, **which the core never reads**.
- **Grains:** one Euclidean line (`grains.pulses`, `rotate` on `steps`) and per pulse a burst (`offset`, `roam`, `grain`
  size, `count`, `spread`, `scatter`, `pitch`, `vary`, envelope, `mix`), plus `follow`, `resonate` + `body`
  (String/Tube/Bell, gliding 0.3 s). `fs_piece_point` reports recent grains (place, length) for the waveform.
- **Melody:** `rhythm.melody` — a fixed **16-step** line (`steps`: `[degree −1..4, slice 0..7, octave −1..1, accent]`),
  up to 8 slices found on the page, register `lo` (36/48/60), `gate`, `vary`, envelope, `gain`, `mix`; `R.mstep & 15`.
  The page: `renderMelodyPanel` (index.html ~6065), `generateLine`, the `melgrid` 16×5 cell grid with a popover.
- **The route melody's chain** (`core/composer.cpp` `motif_step`): ops `repeat · seq ±N · invert · retro · augment ·
  diminish · fragment · cadence` on `comp::MNote {deg, oct, start, len, acc}` — the development this spec reuses.
- **Panels:** `soundColumns` (four columns; tabs under 1000 × 700), `pointColumn` (This point) first, the recording's
  waveform across the top. Setter only; listeners and apps show cards, no device panels.

## A. The Form (shared, core) — Kerem 1

### Model

A point's form lives in **`rhythm.form`**, shared by the three devices (a Grains point ignores the melody fields of a
section and so on). Absent object = today's behaviour exactly (A-1).

```json
"form": {
  "on": true,                     // sections play; false: one endless section (the other form keys still apply)
  "seed": 48213,                  // every draw on this point; written by the page when the form is first made
  "order": "A A B A' F C A B'",   // 1–16 tokens from A B C F X, ' = prime; "·" and junk ignored; empty = "A"
  "fill": 8,                      // 0 off · 4 · 8: the last bar of every N bars of a section is a fill bar
  "vary": 0.5,                    // 0–1: how far a prime moves from its section
  "sections": {
    "A": { "bars": 4 },
    "B": { "bars": 4, "density": 1.4, "pat": 1, "scene": 1, "dev": ["seq", 2] },
    "X": { "bars": 2, "density": 0.15 }
  }
}
```

| Section field | Range | A | B | C | F (fill) | X (break) | Used by |
|---|---|---|---|---|---|---|---|
| `bars` | 1–16 | 4 | 4 | 4 | 1 | 2 | all |
| `density` | 0–2 | 1 | 1.3 | 0.8 | 1.6 | 0.15 | Rhythm |
| `pat` | −1 rest · 0 A · 1 B · 2 C | 0 | 1 | 2 | the section before | −1 | Melody |
| `dev` | an op + arg, or `"auto"` | auto | auto | auto | — | — | Melody (its prime) |
| `scene` | 0–3 | 0 | 1 | 2 | the section before | 3 | Grains |
| `glide` | 0–16 bars | 2 | 2 | 2 | 0 | 1 | Grains |

Limits: total form ≤ 256 bars; `order` ≤ 16 tokens; anything else clamped or dropped (never a crash).

### Bar math (deterministic)

- The **bar** is the piece's transport bar `b = ticks / 16` — the route's clock, never the walk (Decision 1). The form
  length `L = Σ bars of order`; the form position is `b mod L`; `pass = b / L`. Walking onto another route keeps the
  transport, so the form keeps its place; a tempo change moves only the seconds.
- `form::at(cfg, b)` → `Pos { idx (order index), sec (A B C F X), prime, bar_in, bars, start_bar, pass, fill, to_change
  (bars left before the next section starts with a different letter) }`. `fill` is true in an F section and on the last
  bar of every `fill` bars of any other section. `on: false` = one section A from bar 0, endless.
- A device's step inside a section counts from the section's first sixteenth: `n = (k − 16·start_bar) / stride`, fired
  when the remainder is 0 (k = the tick, stride = the step length in sixteenths). **A point that comes into hearing
  mid-route therefore plays exactly what it would have played had it been sounding all along** (Decision 2).
- **Grid mode.** A point whose `rhythm` holds a `form` object is in grid mode: its steps come from the transport as
  above, and **every draw it makes** (humanise, scatter, vary, probability, mutation, ratchet) comes from
  `form::draw(seed, bar, lane, n)` (= `comp::rand01`), not from `Piece::rnd`. Same seed + same bar → the same notes, on
  every device, whatever else plays (A-3). A point without `form` keeps its counter and `Piece::rnd`, untouched (A-1).
  The page writes `form` (with its seed) the first time any new control leaves its default, and never otherwise (A-2).

### Primes

A′ is section A **developed**: Melody applies the section's `dev` op to its pattern (`auto`: a seeded pick of
`seq ±(1 + round(2·vary))`, invert, retro, rotate `round(len·vary/2)`); Rhythm rotates each hit by
`round(vary · len/4)` (seeded sign) and adds `round(2·vary)` extra mutations; Grains moves the scene's position by
`0.25 · vary` (wrapping) and its pitch by one chord interval (seeded). A prime's draws are keyed by `(seed, its letter)`
only, so every A′ in a form is the same A′ and every pass of the form repeats it (A-3); the variety over time comes from
the chain, probability and mutation, which are keyed by the bar.

## B. Melody (Part 1) — Kerem 2

Stored in `rhythm.melody` beside today's keys. Defaults = today.

| Key | Range | Default | What |
|---|---|---|---|
| `len` | 1–64 steps | 16 | pattern A's length; `steps` holds up to 64 entries (missing ones are rests) |
| `steps[i]` | `[d, s, o, acc, p, c]` | p 100, c 0 | two optional fields: `p` probability 0–100 %, `c` condition (table below) |
| `pats` | 0–2 objects `{len, steps}` | none (B = C = A) | patterns B and C |
| `chain` | ≤ 8 × `[op, arg]` | `[["repeat",0]]` | development on repeats: loop k of a pattern inside a section plays `chain[k mod n]` |
| `cadence` | off · root · fifth · auto | off (auto when a form is made) | the last sounding note of a section lands on the root / the 5th; auto: root before A or at the form's end, 5th elsewhere |
| `breath` | 0–4 steps | 0 | the last N steps of each section rest (written rests at the phrase's end) |
| `seed`, `kept` | int; ≤ 8 ints | — | the generator's seed; seeds kept for recall |

- **Ops** are the route chain's, from one function: `repeat · seq ±1…7 · invert · retro · augment · diminish · fragment N ·
  rotate ±N`. `comp::develop()` is extracted from `motif_step` (which then calls it — the route's notes hash unchanged)
  and gains `rotate` (`OP_ROTATE`, appended before `NOP`; the route chain parser accepts "rotate" too, the dock is
  unchanged). A melody step becomes an `MNote` (start = step, len 1, `tag` = the source step so slice, octave, p and c
  ride along). A developed degree may leave 0–4: it folds by octaves (`tones[d mod n] + 12·floor(d/n)`); rest is a flag,
  never degree −1.
- **Conditions** (`c`; loop = the pattern's repeats since its section began): 0 always · 1 `1:2` · 2 `2:2` · 3 `1:4` ·
  4 `2:4` · 5 `3:4` · 6 `4:4` · 7 fill · 8 not fill · 9 first · 10 not first · 11 last. One table in `core/form.hpp`,
  mirrored by the page's model (a test compares them).
- **Polymeter:** a 5-step pattern of 16ths walks across the bar; at a section start every pattern starts at step 0.
- **Without a form** (no `form`): `len`, `pats`… are still read; the line counts as today (`R.mstep mod len`) — so a
  16-step point with none of the new keys is unchanged to the sample.
- **Generate a phrase** (page, `FsSeqModel.generatePhrase(seed, {slices, len})`, deterministic): A = a contour over the
  chord degrees (steps mostly by one degree, a leap ≤ 2 then a step back, ~2 notes in 3, downbeats accented) ending on the
  root; **B answers A** (its successive intervals A's mirrored, same rhythm, ending on the 5th); C contrasts (half the
  density, longer notes via rests, the register's other half). Writes A/B/C, `chain` (`repeat`, `seq +1`, `repeat`,
  `invert`), `cadence: auto`, the seed. Each press rolls a new seed; the seed field can be typed; **Keep** adds the seed
  to `kept` (≤ 8, chips; a chip recalls it). One Ctrl+Z undoes a generation (as the dock's Generate form).
- **Live read:** `fs_piece_form(d, handle, out4)` → order index, bar in section, pass, step now; `fs_engine_form(e, out4)`
  for the watched point; the worklet posts `form` with `point`.

## C. Rhythm (Part 2) — Kerem 3

Stored in `rhythm` (point level) and `rhythm.voices.<low|mid|high|rand>` (per hit). Every default = off/today.

| Key | Range | Default | What |
|---|---|---|---|
| `voices.*.len` | 1–64 | = `steps` | the hit's own cycle: `euclid(pulses·density, len, rotate)` at `n mod len` (polymeter) |
| `voices.*.ratchet` | 0–1 | 0 | chance a hit is ratcheted |
| `voices.*.rN` | 2–4 | 2 | repeats in a ratchet, inside the step; each −2 dB; spacing ≥ 25 ms (fewer repeats when the step is short) |
| `groove` | `{t, amt}`: t straight · swing16 · swing8 · shuffle · layback; amt 0–1 | straight, 0 | **delays only**: swing16 the odd 16ths by `amt·⅓` of a 16th, swing8 the off-8ths, shuffle = swing8 + the off-8th −2 dB, layback beats 2 and 4 by `amt·20` ms |
| `accent` | `{len 0–64 (0 off), pulses, rot, db 0–9}` | off | an Euclidean accent pattern on its own cycle, + `db` on the hits that land on it |
| `mutate` | 0–1 | 0 | each loop of a hit flips 1–2 steps (seeded); at most `round(mutate·len/4)` steps away from the original at once (a flip past that reverts an earlier one) |
| `build` | 0–4 bars | 0 | the last N bars before a section change: density rises linearly to ×1.5 and ratchet chance to +0.5 |
| form `fill` / F | — | — | a fill bar: mid and high pulses ×2 (clamped), ratchet chance +0.5 in the last beat; low unchanged |
| section `density` | 0–2 | table A | pulses × density (rounded, clamped 0…len) |

- Mutation is a pure function of the bar: the flip set at loop j is replayed from the section's start (or from the last
  multiple of 16 loops when the form is off) — ≤ 64 tiny steps at a loop start, no state carried, no allocation.
- In grid mode the **sentence** keeps cycling, from the bar: index = `(bar / sentenceBars) mod 4`.
- `swing` (stored by the page, never read) stays unread; `groove` is the new key (A-1).

## D. Grains (Part 3) — Kerem 4

Stored in `rhythm.grains`.

| Key | Range | Default | What |
|---|---|---|---|
| `scenes` | ≤ 4 × `{offset, count, pulses, grain, pitch, pspread, resonate}` | none | snapshots; a missing key = the grain field itself |
| `pspread` | 0–12 st | 0 | pitch spread: each grain moved by a seeded ±pspread, whole semitones, or the chord's intervals when `follow`/`resonate` is on |
| `sceneOnChord` | bool | false | the scene is `scenes[chord step mod n]` (the form's section scene otherwise) |
| `lane` | `{on, len 1–64, pos: [0–1 or −1] }` | off | a burst on every step whose `pos` ≥ 0, read at that position (`roam` still moves it); replaces the Euclidean pulses while on |
| `scan` | 0–1 | 0 | the read position moves `scan × (form position / L)` through the file over the whole form (16 bars when the form is off), wrapping |
| section `scene`, `glide` | 0–3; 0–16 bars | table A | at a section start the scene becomes the target; numbers move linearly over `glide` bars, integers rounded per burst |

- Morphs are read once per burst: a grain is enveloped, so a moved value never clicks; `resonate` keeps its 0.3 s glide.
- "Over minutes": a form of seven 16-bar sections at 72 bpm is 6 min 13 s; glides up to 16 bars (53 s).

## E. The panels (setter, browser only)

Each panel keeps its frame: the waveform across the top, `soundColumns`, This point first. Exact geometry is the mock's.

- **The form strip** (all three; `web/seq.js` `FsSeq.formStrip`): one row of height `--s-8` between the waveform and the
  columns — a Form on/off switch; the arrangement as chips (`A A B A′ F C`), each as wide as its bars, the bar playing
  lit and a playhead from `fs_engine_form`; a preset menu (AABA · ABAB · ABAC · A A′ B · ABACA, each also "+ fill +
  break"); clicking a chip opens its section (bars, and the device's field: density / pattern + dev / scene + glide);
  `fill` 0/4/8 and `vary` at the strip's end. **The waveform gives back the strip's height** so the panel does not grow.
- **Melody:** above the grid, pattern tabs **A B C** with `len` (a stepper 1–64); the grid shows 16 steps at a time with
  page buttons `1–16 · 17–32 · 33–48 · 49–64` (a toggle, not a scroll: C-8; only pages inside `len` enabled); cells past
  `len` dimmed. The step popover gains probability (25/50/75/100 %) and condition (the table's names). Under the grid:
  the chain as chips (repeat, seq +1 …, add/remove) and the phrase rules (cadence, breath). Generate column: seed field,
  Generate, Keep, the kept chips.
- **Rhythm:** each hit card's pattern rows gain `cycle` (len) and `ratchet` (+ `×2/×3/×4`); the card's effects rows move
  behind a **pattern | effects** toggle in the card head, so a card is no taller than today. The Phrase column gains
  groove (template + amount), accent cycle (len, pulses, dB), mutate, build. The pattern drawings show each hit's own
  cycle (cells past it dimmed) and mutations as outlined cells while they play.
- **Grains:** the Line column gains a **pulses | lane** toggle; the lane is a row of cells, each a small vertical position
  fader (empty = off), its positions marked on the waveform; `scan` and `pspread` join the Cloud column. A **Scenes** row
  (four slots: Store from the current sound, Recall, a lamp on the scene playing, `on chord` switch) shares the Envelope
  column through an **envelope | scenes** toggle.
- **States (C-5):** no recording (today's text); form off (strip shows `Form off — one section, endless`); the playhead
  without sound (`preview — press Sound`, the strip still advances on a preview clock); a junk order (`A` shown);
  generating (button busy one frame). Keyboard: every chip/cell focusable, arrows move, Enter opens, Delete clears.
- **Fit (V-2):** at 1440×900 and 1024×700 the panel's `scrollHeight − innerHeight` and children spill are **not worse
  than on main `39bcc43`** (measured first and recorded; the 1024×700 patch-screen overflow is pre-existing and out of
  scope) — plus screenshots. Phones and the listener view get no new UI (Decision 4).

## Acceptance criteria

- **A-1 Kept.** A point with no `form` and none of the new keys renders **byte-identical** to main `39bcc43`: hits,
  grains and melody, the default config and a full old config each, 20 s with fixed draws (hashes recorded on `39bcc43`
  before any change); the route-alone hash and `ROUTE_NOTES_HASH` unchanged.
- **A-2 No silent upgrade.** Opening, editing old controls of, or saving an old point never writes `form` or a new key
  (browser test on a draft point).
- **A-3 Deterministic.** Grid point rendered twice → identical; with a different global draw seed (route voices off) →
  identical; a different `form.seed` → different. Added at bar 0 vs bar 5: the note logs from bar 7 on are identical.
- **A-4 Form math.** `form::at` matches hand-worked cases (order "A A B A' C", bars 4/4/4/…: bar 0 A, 4 A, 8 B, 12 A′,
  16 C, 20 wraps to pass 1); fill flags at 8-bar fills; junk orders clamp.
- **A-5 Melody.** A 5-step pattern repeats every 5 steps across bar lines; section B plays pattern B from its first
  sixteenth; `chain` loop k is `develop(op_k)` of the written pattern (degrees and starts compared note by note); A′ =
  `develop(A, dev)`; probability 50 % plays 50 ± 5 % over 400 loops; `1:2` only on even loops; fill-only steps only in
  F/fill bars; cadence auto ends sections on root/5th; breath 2 silences the last two steps.
- **A-6 Rhythm.** Hit cycles 5/7/16 return to phase after 560 steps (lcm); density 0.15 leaves ≤ 2 hits a bar; fill bars
  have more mid/high hits than their neighbours; ratchets: N onsets inside the step, ≥ 25 ms apart, each −2 dB; groove
  swing16 at amt 1 delays odd 16ths by ⅓ of a 16th ± 1 sample; accent cycle adds its dB ± 0.5 on its steps; mutate 0.5
  keeps each hit within `round(0.5·len/4)` flipped steps of the original, and ≥ 1 step differs per loop.
- **A-7 Grains.** Scan 1 over an 8-bar form: the grains' read positions rise monotonically (mod 1) across the form within
  ±0.03 of `offset + bar/8`; lane steps fire at their positions ± 1 %; a scene change with glide 2 bars reaches the target
  values at the second bar line; `sceneOnChord` switches on the chord change bar.
- **A-8 No clicks, no level jumps.** The click metric (below) ≤ 4 at every section change, fill, mutation, ratchet, scene
  morph and pattern switch, on a melody of sustained notes, hits on a 220 Hz tone and grains of pink noise. A scene morph's
  100 ms RMS stays inside the two scenes' levels ± 1.5 dB (no dip, no spike); a section change with equal density keeps
  the level ± 1 dB.
- **A-9 Real time.** Nothing new allocates, locks or sorts on the audio thread; `RhythmCfg` stays a POD copied through
  the inbox. **Cost** (wasm `-O1`, Node, 128 frames): four grid points with every feature on (4 hits × ratchets, 64-step
  melody × 3 patterns + chain, grains with lane + scenes + scan) beside an fm/fm/am arpeggio route: p99.9 < 1.0 ms and
  ≤ 2 blocks over 1.5 ms (the composer's line); the features' added mean over the same points without them ≤ 0.02 ms a
  block; `fs_piece_rhythm_config` with a maximal JSON ≤ 1 ms warm. Phones: 3–4× desktop, so ≤ 4 ms worst block at 128 is
  the release gate on Kerem's phone (unverified until then).
- **A-10 Storage.** Junk (`"order":"ZZZ"`, 300 tokens, `len` 0/999, 500 steps, 40 chain entries, strings for numbers)
  clamps; the page's `FsSeqModel.clean` stores only what differs from the default; tables in the page equal the core's.
- **A-11 Fit** as section E; every control keyboard-reachable; rulebook (C-1 tokens, C-5 states, C-8, C-9, C-13, V-2).

**The click metric** (as the FX work): over the 50 ms after a change, `max |y[n] − 2y[n−1] + y[n−2]|` ≤ 4 × its
maximum over the 500 ms before.

## Decisions (controller defaults, 2026-12-01 — Kerem can overturn any)

1. **The form advances on bars of the route's clock**, never on the walk or GPS (Kerem rejected walk-driven modulation
   as too heavy, 2026-11-17). Chords still change where the route puts them; Grain scenes may follow them (D).
2. **Each point has its own form, locked to the route's bar grid**: a point entering hearing mid-route joins at the
   current bar position, deterministically (grid mode, A).
3. **Order:** Part 1 the form + Melody (`seq-1`), Part 2 Rhythm (`seq-2`), Part 3 Grains (`seq-3`); each branch from main
   after the previous part is live.
4. **Setter browser UI only** (the point's sound panel). Phones and the listener view get no new UI; the apps play the
   same core, so they sound the new features after a rebuild, and old points sound exactly as before (A-1).
5. **A mock** (static HTML, screenshots at 1440×900 and 1024×700) **is approved by Kerem before each part's UI.**
6. **The form lives in `rhythm.form`**, one object for all three devices; its presence switches a point to grid mode.
   Consequence: the first time a setter turns on any new feature, that point's pattern phase snaps to the bar grid once.
7. **The old `swing` key stays unread**; groove is a new key, delays only (nothing is scheduled early).
8. **The route's own composition does not drive point forms** (independent; a point's sections are its own).
9. **Groove, ratchets and accent cycles are Rhythm's** (as asked); Melody and Grains get none this round.
10. **`rotate` joins the shared chain ops**; the route's chain parser accepts it, the dock does not offer it.

## Open questions for Kerem (each has the default above)

1. A point's form: **join the route's bar grid** (default) — or start from A whenever you walk into its range?
2. Rhythm's existing **sentence** (four related patterns every N bars): keep it running beside the form (default), or
   let the form replace it once a form is on?
3. **Three melody patterns and four grain scenes** — enough (default), or more?

## Build order

Part 1 the form + Melody → Part 2 Rhythm → Part 3 Grains. Each part: kept hashes first, mock approved by Kerem before
its UI, a test link, merge only on his OK, verify live, tag, back up.
Plan: `docs/superpowers/plans/2026-12-01-sequencer-form.md`.
