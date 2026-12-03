import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
await import("../web/seq-model.js");      /* a browser script: it sets globalThis.FsSeqModel */
const M = globalThis.FsSeqModel;
const read = p => readFileSync(new URL("../" + p, import.meta.url), "utf8");
const hpp = read("core/form.hpp"), chpp = read("core/composer.hpp"), ccpp = read("core/composer.cpp"), piece = read("core/piece.cpp");
const html = read("index.html");
const f32 = Math.fround;

/* the page's own defaults, lifted from index.html so a change there shows here */
const lift = (a, b) => { const i = html.indexOf(a), j = html.indexOf(b, i); assert.ok(i > 0 && j > i, a); return html.slice(i, j); };
const page = Function(lift("var MEL_DEG", "/* Onsets:") + lift("function defaultRhythm()", "/* ---- Grains ----") +
  "return { defaultRhythm: defaultRhythm, melodyOf: melodyOf };")();
const oldRhythm = () => { const r = page.defaultRhythm(); page.melodyOf(r); return r; };

test("the tables are the core's: COND_NAMES, OP_NAMES, arg ranges, cadences, the section DEFAULTS", () => {
  const conds = hpp.slice(hpp.indexOf("COND_NAMES[NCOND] = {"), hpp.indexOf("};", hpp.indexOf("COND_NAMES[NCOND] = {")));
  const cn = [...conds.matchAll(/^\s*"([^"]+)",$/gm)].map(m => m[1]);
  assert.equal(cn.length, 12);
  assert.deepEqual(M.CONDS.map(c => c.id), cn);
  assert.equal(M.CONDS[1].label, "every 2nd, first");

  const ops = /OP_NAMES\[NOP\] = \{ ([^}]+) \}/.exec(ccpp)[1].split(",").map(s => s.trim().slice(1, -1));
  assert.deepEqual(M.OPS.map(o => o.id), ops);
  const en = /enum Op \{ ([^}]+) \}/.exec(chpp)[1].split(",").map(s => s.trim());
  assert.equal(en.length, ops.length + 1);   /* + NOP */
  const ca = /const double lo = (.+), hi = (.+);$/m.exec(chpp);
  const rng = (expr, op) => Function("op", en.map((e, i) => `const ${e} = ${i};`).join("") + "return " + expr)(op);
  M.OPS.forEach((o, i) => { assert.equal(o.min, rng(ca[1], i), o.id + " min"); assert.equal(o.max, rng(ca[2], i), o.id + " max"); });

  assert.deepEqual(M.CADENCES, /CAD\[4\] = \{ ([^}]+) \}/.exec(piece)[1].split(",").map(s => s.trim().slice(1, -1)));

  const sym = { PAT_PREV: -2, SCENE_PREV: 255 };
  en.forEach((e, i) => { sym["comp::" + e] = i; });
  const rows = [...hpp.matchAll(/^\s*\{ (\d+), ([\d.]+)f, ([-\w]+), ([:\w]+), (-?\d+), (true|false), (\w+), (\d+) \},\s*\/\* ([ABCFX]) \*\/$/gm)];
  assert.equal(rows.length, 5);
  const v = s => s in sym ? sym[s] : +s;
  rows.forEach((r, i) => {
    const s = M.SECTIONS[i];
    assert.equal(s.id, r[9]);
    assert.deepEqual([s.bars, f32(s.density), s.pat, s.devOp, s.devArg, s.devAuto, s.scene, s.glide],
      [+r[1], f32(+r[2]), v(r[3]), v(r[4]), +r[5], r[6] === "true", v(r[7]), +r[8]], s.id);
  });
  assert.equal(M.PAT_PREV, -2); assert.equal(M.SCENE_PREV, 255);
  /* the read ranges: form_of's clampd and rhythm_of's melody num() */
  const fr = [...hpp.matchAll(/clampd\((?:j|o), "(\w+)", [^,]+, ([-\d.]+), ([-\d.]+)\)/g)].map(m => [m[1], [+m[2], +m[3]]]);
  assert.equal(fr.length, 7);
  const mr = [...piece.matchAll(/(?<![a-z])num\((?:\w+->get\("(len|breath)"\)|x->at\(([45])\)), [-\d.]+, ([-\d.]+), ([-\d.]+)\)/g)]
    .map(m => [m[1] || (m[2] === "4" ? "p" : "c"), [+m[3], +m[4]]]);
  assert.equal(mr.length, 4);
  assert.deepEqual(Object.fromEntries(fr.concat(mr)), M.RANGES);
  const lim = /ORDER_MAX = (\d+), FORM_BARS_MAX = (\d+);/.exec(hpp);
  assert.deepEqual([M.LIMITS.order, M.LIMITS.formBars], [+lim[1], +lim[2]]);
  assert.ok(Object.isFrozen(M.SECTIONS) && Object.isFrozen(M.SECTIONS[0]) && Object.isFrozen(M.OPS));
});

test("parseOrder / fmtOrder: the core's rules", () => {
  assert.deepEqual(M.parseOrder("ZZZ"), ["A"]);
  assert.deepEqual(M.parseOrder(""), ["A"]);
  assert.deepEqual(M.parseOrder(42), ["A"]);
  assert.deepEqual(M.parseOrder("A A B A' C"), ["A", "A", "B", "A'", "C"]);
  assert.deepEqual(M.parseOrder("A·B′c'X"), ["A", "B'", "X"]);    /* U+2032 primes; lower case and a stray ' ignored */
  assert.deepEqual(M.parseOrder("A''F"), ["A'", "F"]);
  assert.equal(M.parseOrder("AB".repeat(150)).length, 16);
  assert.equal(M.fmtOrder(M.parseOrder("AAB A'F")), "A A B A' F");
  assert.equal(M.fmtOrder(["A'", "B"], true), "A′ B");             /* display: the prime sign */
});

test("formAt is form::at: the Task 2 table", () => {
  const f = { on: true, order: "A A B A' C" };
  const at = b => M.formAt(f, b);
  assert.deepEqual(at(0), { idx: 0, sec: 0, prime: false, bar_in: 0, bars: 4, start_bar: 0, pass: 0, fill: false, to_change: 8, prev_sec: 2 });
  assert.equal(at(4).idx, 1); assert.equal(at(4).sec, 0); assert.equal(at(4).to_change, 4);
  assert.equal(at(8).sec, 1); assert.equal(at(8).prev_sec, 0);
  assert.equal(at(12).sec, 0); assert.equal(at(12).prime, true); assert.equal(at(12).idx, 3);
  assert.equal(at(16).sec, 2); assert.equal(at(19).to_change, 1);
  assert.deepEqual([at(20).idx, at(20).pass, at(20).start_bar], [0, 1, 20]);
  const fl = { on: true, fill: 8, sections: { A: { bars: 16 } } };
  assert.equal(M.formAt(fl, 7).fill, true); assert.equal(M.formAt(fl, 15).fill, true); assert.equal(M.formAt(fl, 8).fill, false);
  const ff = { on: true, order: "A F", fill: 0 };
  assert.equal(M.formAt(ff, 4).fill, true); assert.equal(M.formAt(ff, 4).sec, 3); assert.equal(M.formAt(ff, 4).prev_sec, 0);
  assert.equal(M.formAt({ on: true, order: "FF" }, 1).prev_sec, 4);   /* all F: the break's */
  const off = M.formAt({ on: false, order: "A B" }, 1000);
  assert.deepEqual([off.sec, off.start_bar, off.bar_in, off.bars], [0, 0, 1000, 0]);
  assert.equal(M.formAt(undefined, 3).bar_in, 3);
  assert.equal(M.formAt({ on: false, fill: 4 }, 3).fill, true);
  /* junk */
  const j = M.formOf({ order: "ZZZ", seed: -5, sections: { A: { bars: "x" }, B: { bars: 0 }, C: { bars: 99 } } });
  assert.deepEqual([j.n, j.order[0], j.sec[0].bars, j.sec[1].bars, j.sec[2].bars], [1, 0, 4, 1, 16]);
  assert.equal(j.seed, 4294967291);
  assert.equal(M.formOf({ order: "C".repeat(16), sections: { C: { bars: 16 } } }).bars, 256);
  assert.deepEqual(M.formOf({ sections: { A: { dev: ["fragment", 0] }, B: { dev: ["seq", 9.7] }, C: { dev: ["nope", 1] } } }).sec.slice(0, 3).map(s => [s.devOp, s.devArg, s.devAuto]),
    [[6, 1, false], [1, 7, false], [0, 0, true]]);
});

test("clean: an old point stays old (A-2), new keys only when off their default", () => {
  const r = oldRhythm(), before = JSON.stringify(r);
  const same = (x, kind) => assert.equal(JSON.stringify(M.clean(x, kind)), JSON.stringify(x));   /* byte for byte: key order kept */
  assert.deepEqual(M.clean(r, "melody"), r);
  assert.equal(JSON.stringify(r), before);   /* never mutates */
  for (const kind of ["melody", "hits", "grains", undefined]) same(r, kind);
  /* unknown keys in odd places, a melody with keys around steps, an old grains block */
  const odd = { zz: 1, on: true, melody: { foo: 2, steps: [[0, 1, 0, 1], [-1, 0, 0, 0]], bar: [3], lo: "48" }, steps: 64,
    grains: { pulses: 11, x: null, offset: 0.15 }, voices: page.defaultRhythm().voices, last: "x" };
  same(odd, "melody"); same(odd, "grains"); same({ melody: { gate: 0.8, steps: [] } }, "melody");
  const noForm = oldRhythm(); noForm.form = { seed: 5 };
  assert.equal(JSON.stringify(M.clean(noForm, "melody")), before);   /* a form with nothing new in it goes */
  /* defaults written out are dropped */
  const d = oldRhythm(); Object.assign(d.melody, M.melodyDefaults());
  d.melody.steps = d.melody.steps.map(s => s.concat([100, 0]));
  d.form = { seed: 3, on: false, fill: 0, vary: 0.5, order: "A", sections: { A: { bars: 4, density: 1 }, F: { dev: ["repeat", 0] } } };
  assert.deepEqual(M.clean(d, "melody"), r);
  assert.equal(JSON.stringify(M.clean(d, "melody")), before);
  /* F's pat "the section before" is only its absence: the core clamps a stored pat to -1..2, so -2 reads as a rest */
  assert.equal(M.formOf({ sections: { F: { pat: -2 } } }).sec[3].pat, -1);
  /* a non-default len keeps; the form stays then */
  const l = oldRhythm(); l.melody.len = 5; M.ensureForm(l);
  const c = M.clean(l, "melody");
  assert.equal(c.melody.len, 5); assert.equal(c.form.seed, l.form.seed);
  assert.deepEqual(M.clean(Object.assign(oldRhythm(), { melody: Object.assign(oldRhythm().melody, { len: 999 }) })).melody.len, 64);
  /* a hits point: melody keys are cleaned but do not keep the form */
  assert.equal(M.clean(l, "hits").form, undefined);
  assert.equal(M.clean(l, "hits").melody.len, 5);
  /* on keeps the form alone */
  const o = oldRhythm(); o.form = { on: true, seed: 9 };
  assert.deepEqual(M.clean(o, "melody").form, { on: true, seed: 9 });
});

test("clean: junk clamps or drops; core parse quirks", () => {
  const r = oldRhythm();
  Object.assign(r.melody, {
    steps: [[0, 1, 0, true, 49.9, 300], [2, 2, 0, 0, "x", 3], [1, 1, 0, 0, 100, 7]],
    pats: [5, { len: 0, steps: [[3, 0, 0, 0, 100, 0]] }, { len: 3 }],
    chain: Array.from({ length: 40 }, (_, i) => i % 2 ? ["seq", 99] : ["bogus", 1]).concat([["fragment"]]),
    cadence: "zz", breath: 99, kept: [1, "x", 2.7, 3, 4, 5, 6, 7, 8, 9]
  });
  const m = M.clean(r, "melody").melody;
  assert.deepEqual(m.steps, [[0, 1, 0, true, 49], [2, 2, 0, 0, 100, 3], [1, 1, 0, 0, 100, 7]]);   /* c 300 → always; accent stays as written */
  assert.deepEqual(m.pats, [{}, { len: 1, steps: [[3, 0, 0, 0]] }]);   /* a non-object is a rest pattern; only two */
  assert.equal(m.chain.length, 8); assert.deepEqual(m.chain[0], ["seq", 7]);
  assert.equal(m.cadence, undefined); assert.equal(m.breath, 4);
  assert.deepEqual(m.kept, [1, 2, 3, 4, 5, 6, 7, 8]);
  assert.deepEqual(M.clean({ melody: { chain: [["fragment"], ["rotate", -99.5]] } }).melody.chain, [["fragment", 1], ["rotate", -63]]);
  assert.deepEqual(M.clean({ melody: { chain: [["nope", 1]] } }).melody, {});
  /* the form: junk out, sections compared to their own row */
  const f = M.clean({ form: { on: "yes", seed: 2.9, order: "ZZZ", fill: 5, vary: 7, sections: { A: { bars: "x", pat: "1", dev: "auto" }, F: { dev: "auto" }, Q: { bars: 2 }, X: 3 } } }).form;
  assert.deepEqual(f, { seed: 2, fill: 4, vary: 1, sections: { F: { dev: "auto" } } });
});

test("the spec's JSON example survives clean", () => {
  const ex = { on: true, seed: 48213, order: "A A B A' F C A B'", fill: 8, vary: 0.5,
    sections: { A: { bars: 4 }, B: { bars: 4, density: 1.4, pat: 1, scene: 1, dev: ["seq", 2] }, X: { bars: 2, density: 0.15 } } };
  const r = oldRhythm(); r.form = ex;
  const c = M.clean(r, "melody");
  assert.deepEqual(c.form, { on: true, seed: 48213, order: "A A B A' F C A B'", fill: 8, sections: { B: { density: 1.4, dev: ["seq", 2] } } });
  assert.deepEqual(M.formOf(c.form), M.formOf(ex));
  assert.deepEqual(M.clean(c, "melody"), c);   /* idempotent */
});

test("presets parse and each has a + fill + break twin", () => {
  assert.deepEqual(M.PRESETS.map(p => p.label), ["AABA", "ABAB", "ABAC", "A A′ B", "ABACA",
    "AABA + fill + break", "ABAB + fill + break", "ABAC + fill + break", "A A′ B + fill + break", "ABACA + fill + break"]);
  assert.deepEqual(M.parseOrder(M.PRESETS[3].order), ["A", "A'", "B"]);
  M.PRESETS.slice(5).forEach(p => assert.deepEqual(M.parseOrder(p.order).slice(-2), ["F", "X"]));
});

test("ensureForm adds a seed once, and the melody's cadence auto when unset (ruling)", () => {
  const w = oldRhythm(); M.ensureForm(w);
  assert.ok(w.form.seed >= 1 && w.form.seed <= 2 ** 31 && Number.isInteger(w.form.seed));
  assert.equal(w.melody.cadence, "auto");
  const c = M.clean(w, "melody");
  assert.equal(c.melody.cadence, "auto"); assert.deepEqual(c.form, { seed: w.form.seed });   /* the cadence is new: the form stays */
  const off = oldRhythm(); off.melody.cadence = "root"; M.ensureForm(off); assert.equal(off.melody.cadence, "root");
  const again = oldRhythm(); again.form = { seed: 4 }; M.ensureForm(again); assert.equal(again.melody.cadence, undefined);   /* only when made */
  const r = {}, f = M.ensureForm(r);
  assert.equal(r.form, f); assert.deepEqual(Object.keys(f), ["seed"]);
  assert.equal(M.ensureForm(r), f);
  const k = { form: { on: true, seed: 7 } }; M.ensureForm(k); assert.deepEqual(k.form, { on: true, seed: 7 });
});

const GOLDEN = {"A":{"len":16,"steps":[[0,0,0,1],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[1,7,0,1],[0,4,0,0],[1,4,0,0],[-1,0,0,0],[2,3,0,1],[-1,0,0,0],[1,3,0,0],[0,2,0,0],[1,4,0,1],[-1,0,0,0],[0,4,0,0],[-1,0,0,0]]},"B":{"len":16,"steps":[[4,0,0,1],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[3,7,0,1],[4,4,0,0],[3,4,0,0],[-1,0,0,0],[2,3,0,1],[-1,0,0,0],[3,3,0,0],[4,2,0,0],[3,4,0,1],[-1,0,0,0],[2,4,0,0],[-1,0,0,0]]},"C":{"len":16,"steps":[[0,7,1,1],[-1,0,0,0],[1,2,1,0],[-1,0,0,0],[1,1,1,1],[-1,0,0,0],[0,2,1,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0],[-1,0,0,0]]},"chain":[["repeat",0],["seq",1],["repeat",0],["invert",0]],"cadence":"auto"};   /* recorded 2026-12-01 on the first run; frozen */

test("generatePhrase: golden, deterministic, the phrase rules over 100 seeds", () => {
  const g = M.generatePhrase(1, { slices: 8, len: 16 });
  assert.deepEqual(g, GOLDEN);   /* kept seeds recall through this: a change must be deliberate */
  assert.deepEqual(M.generatePhrase(1, { slices: 8, len: 16 }), g);
  assert.notDeepEqual(M.generatePhrase(2, { slices: 8, len: 16 }), g);
  const notes = p => p.steps.filter(s => s[0] >= 0);
  const sign = x => Math.sign(x);
  for (let seed = 1; seed <= 100; seed++) {
    const { A, B, C, chain } = M.generatePhrase(seed * 7919, { slices: 3, len: 16 });
    const a = notes(A), b = notes(B), c = notes(C);
    assert.equal(A.steps.length, 16); assert.equal(a.at(-1)[0], 0, "A ends on the root");
    assert.equal(b.at(-1)[0], 2, "B ends on the 5th");
    assert.deepEqual(B.steps.map(s => s[0] >= 0), A.steps.map(s => s[0] >= 0), "B keeps A's rhythm");
    let mir = 0;
    for (let i = 1; i < a.length; i++) if (sign(b[i][0] - b[i - 1][0]) === -sign(a[i][0] - a[i - 1][0])) mir++;
    assert.ok(mir >= 0.7 * (a.length - 1), "B mirrors A " + seed);
    assert.ok(c.length <= 0.6 * a.length, "C is sparser " + seed);
    for (let i = 1; i < a.length; i++) assert.ok(Math.abs(a[i][0] - a[i - 1][0]) <= 2, "leaps <= 2");
    assert.ok([a, b, c].every(n => n.every(s => s[0] <= 4 && s[1] >= 0 && s[1] < 3)));
    assert.ok(A.steps.every((s, i) => s[0] < 0 || s[3] === (i % 4 === 0 ? 1 : 0)), "downbeats accented");
    assert.equal(chain.length, 4);
  }
  for (let seed = 1; seed <= 5000; seed++) {   /* C stays on degrees 0..2 (−1 would be a rest in the core) */
    const C = M.generatePhrase(seed, { slices: 8, len: 16 }).C;
    assert.ok(C.steps.every(s => s[0] === -1 ? s[2] === 0 : s[0] >= 0 && s[0] <= 2 && s[2] === 1), "C in range " + seed);
  }
  assert.equal(notes(M.generatePhrase(5, { slices: 8, len: 1 }).A)[0][0], 0);
  assert.equal(M.generatePhrase(5, { slices: 8, len: 64 }).A.steps.length, 64);
});

/* ---- Part 2: rhythm ---- */
test("rhythm: groove names and ranges are rhythm_of's", () => {
  assert.deepEqual(M.GROOVES, /GR\[5\] = \{ ([^}]+) \}/.exec(piece)[1].split(",").map(s => s.trim().slice(1, -1)));
  const body = piece.slice(piece.indexOf("static void rhythm_of("), piece.indexOf("const Json *ss = j ? j->get(\"sentenceSet\")"));
  const got = {};
  for (const m of body.matchAll(/get\("(\w+)"\)(?: : nullptr)?, ([-\d.]+), ([-\d.]+), ([-\d.]+)\)/g)) {
    const prev = got[m[1]]; const r = [+m[3], +m[4]];
    if (prev) assert.deepEqual(prev, r, m[1]); got[m[1]] = r;
  }
  assert.deepEqual(got, M.RH);   /* len, ratchet, rN, amt, pulses, rot, db, mutate, build */
  assert.deepEqual(M.rhythmDefaults().voices.low, { len: 0, ratchet: 0, rN: 2 });
  assert.ok(/fnum\(v->get\("len"\), 0,/.test(piece) && /fnum\(v->get\("rN"\), 2,/.test(piece));   /* the defaults */
  assert.ok(Object.isFrozen(M.GROOVES) && Object.isFrozen(M.RH));
});

test("rhythm: clean adds nothing to a default or old rhythm (A-2)", () => {
  const r = oldRhythm(), before = JSON.stringify(r);
  for (const kind of ["hits", "melody", "grains", undefined]) assert.equal(JSON.stringify(M.clean(r, kind)), before);
  assert.equal(JSON.stringify(M.clean(page.defaultRhythm(), "hits")), JSON.stringify(page.defaultRhythm()));
  const d = oldRhythm(), D = M.rhythmDefaults();
  for (const n of M.HIT_SLOTS) Object.assign(d.voices[n], D.voices[n]);
  Object.assign(d, { groove: { t: "straight", amt: 0 }, accent: { len: 0, pulses: 5, rot: 0, db: 0 }, mutate: 0, build: 0 });
  d.accent = { len: 0, pulses: 0, rot: 0, db: 0 }; d.form = { seed: 4 };
  assert.equal(JSON.stringify(M.clean(d, "hits")), before);   /* written-out defaults go, and the form with them */
});

test("rhythm: non-default keys are kept, junk clamps or drops", () => {
  const r = oldRhythm(); r.voices.low.len = 7; M.ensureForm(r);
  const c = M.clean(r, "hits");
  assert.equal(c.voices.low.len, 7); assert.equal(c.form.seed, r.form.seed);   /* new key keeps the form */
  assert.equal(M.clean(r, "grains").form, undefined);
  assert.equal(Object.keys(c.voices.low).at(-1), "len");
  const j = oldRhythm();
  Object.assign(j.voices.mid, { len: 99.9, ratchet: 4, rN: 9.5 }); Object.assign(j.voices.high, { len: "x", ratchet: "y", rN: 1 });
  Object.assign(j, { groove: { t: "layback", amt: 3 }, accent: { len: 70, pulses: "z", rot: 99, db: 12 }, mutate: -1, build: 2.5 });
  const k = M.clean(j, "hits");
  assert.deepEqual([k.voices.mid.len, k.voices.mid.ratchet, k.voices.mid.rN], [64, 1, 4]);
  assert.deepEqual(k.voices.high, oldRhythm().voices.high);
  assert.deepEqual(k.groove, { t: "layback", amt: 1 });
  assert.deepEqual(k.accent, { len: 64, pulses: 0, rot: 63, db: 9 });
  assert.equal(k.mutate, undefined); assert.equal(k.build, 3);
  assert.deepEqual(M.clean({ groove: { t: "nope", amt: 0.5 } }).groove, { t: "straight", amt: 0.5 });
  assert.equal(M.clean({ groove: "swing8" }).groove, undefined);
  assert.deepEqual(M.clean(k, "hits"), k);   /* idempotent */
});

test("generateForm(seed, rhythm): deterministic, seeded, the spec's densities", () => {
  const g = M.generateForm(7, "rhythm");
  assert.deepEqual(M.generateForm(7, "rhythm"), g);
  assert.ok(new Set(Array.from({ length: 40 }, (_, i) => M.generateForm(i + 1, "rhythm").form.order)).size > 1);
  assert.ok(new Set(Array.from({ length: 40 }, (_, i) => M.generateForm(i + 1, "rhythm").form.seed)).size > 30);
  for (let s = 1; s <= 40; s++) {
    const { form, build } = M.generateForm(s, "rhythm");
    assert.equal(build, 1); assert.equal(form.fill, 8); assert.equal(form.on, true);
    assert.deepEqual(M.parseOrder(form.order).slice(-2), ["F", "X"]);
    const c = M.formOf(form);
    assert.deepEqual([c.sec[0].density, c.sec[1].density, c.sec[4].density], [1, 1.3, 0.15]);
    assert.deepEqual(M.formOf(M.clean({ form }, "hits").form).order, c.order);
  }
});
