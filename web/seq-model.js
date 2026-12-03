/* The sequencer form (docs/superpowers/specs/2026-12-01-sequencer-form-design.md): the page's copy of core/form.hpp
   (COND_NAMES, DEFAULTS, form_of, at), comp::OP_NAMES / clamp_arg and the melody keys piece.cpp reads; clean (what to store:
   no silent upgrade, A-2), presets, ensureForm and the phrase generator. tests/seq-model.test.mjs reads the C++ tables and
   fails if the two drift. No DOM. */
(function (root) {
  var LET = "ABCFX", A = 0, F = 3, X = 4, PAT_PREV = -2, SCENE_PREV = 255;
  /* [id, label, bars, density, pat, dev op, dev arg, dev auto, scene, glide] - form::DEFAULTS */
  var SECTIONS = [["A", "A", 4, 1.0, 0, 0, 0, true, 0, 2], ["B", "B", 4, 1.3, 1, 0, 0, true, 1, 2], ["C", "C", 4, 0.8, 2, 0, 0, true, 2, 2],
    ["F", "Fill", 1, 1.6, PAT_PREV, 0, 0, false, SCENE_PREV, 0], ["X", "Break", 2, 0.15, -1, 0, 0, false, 3, 1]].map(function (s) {
    return { id: s[0], label: s[1], bars: s[2], density: s[3], pat: s[4], devOp: s[5], devArg: s[6], devAuto: s[7], scene: s[8], glide: s[9] };
  });
  var CONDS = [["always", "always"], ["1:2", "every 2nd, first"], ["2:2", "every 2nd, second"], ["1:4", "every 4th, first"],
    ["2:4", "every 4th, second"], ["3:4", "every 4th, third"], ["4:4", "every 4th, fourth"], ["fill", "in a fill"], ["!fill", "not in a fill"],
    ["first", "first loop"], ["!first", "not the first loop"], ["last", "last loop"]].map(function (c) { return { id: c[0], label: c[1] }; });
  /* comp::OP_NAMES and comp::clamp_arg's ranges */
  var OPS = [["repeat", "repeat"], ["seq", "sequence", -7, 7], ["invert", "invert"], ["retro", "retrograde"], ["augment", "augment"],
    ["diminish", "diminish"], ["fragment", "fragment", 1, 64], ["cadence", "cadence"], ["rotate", "rotate", -63, 63]].map(function (o) {
    return { id: o[0], label: o[1], min: o[2] || 0, max: o[3] || 0 };
  });
  var CADENCES = ["off", "root", "fifth", "auto"];
  var NCOND = CONDS.length;
  /* rhythm_of's seq-2 keys: the groove names (index = the core's) and fnum's ranges [lo, hi]; the test parses both */
  var GROOVES = ["straight", "swing16", "swing8", "shuffle", "layback"];
  var RH = { len: [0, 64], ratchet: [0, 1], rN: [2, 4], amt: [0, 1], pulses: [0, 64], rot: [0, 63], db: [0, 9], mutate: [0, 1], build: [0, 4] };
  var HIT_SLOTS = ["low", "mid", "high", "rand"];
  /* the core's read ranges [lo, hi]: form_of's clampd (form.hpp) and rhythm_of's melody num() (piece.cpp); the test parses both */
  var RANGES = { fill: [0, 8], vary: [0, 1], bars: [1, 16], density: [0, 2], pat: [-1, 2], scene: [0, 3], glide: [0, 16],
    len: [1, 64], breath: [0, 4], p: [0, 100], c: [0, 255] };
  /* order tokens and form bars: form.hpp ORDER_MAX / FORM_BARS_MAX (parsed); chain 8 and pats 2: piece.cpp rhythm_of's
     "n < 8" and "i < 2" loops (not parsed) */
  var LIMITS = { order: 16, formBars: 256, chain: 8, pats: 2 };
  var PRESETS = [["AABA", "A A B A"], ["ABAB", "A B A B"], ["ABAC", "A B A C"], ["A A′ B", "A A' B"], ["ABACA", "A B A C A"]];
  PRESETS = PRESETS.map(function (p) { return { label: p[0], order: p[1] }; })
    .concat(PRESETS.map(function (p) { return { label: p[0] + " + fill + break", order: p[1] + " F X" }; }));

  function num(v) { return typeof v === "number" && isFinite(v); }
  function obj(v) { return !!v && typeof v === "object" && !Array.isArray(v); }
  function clamp(v, lo, hi) { return v < lo ? lo : v > hi ? hi : v; }
  function clampd(o, k, def) { return num(o[k]) ? clamp(o[k], RANGES[k][0], RANGES[k][1]) : def; }   /* form::clampd */
  function rng01(k, v) { return clamp(v, RANGES[k][0], RANGES[k][1]); }
  function opIndex(name) { for (var k = 0; k < OPS.length; k++) { if (OPS[k].id === name) { return k; } } return -1; }
  function clampArg(op, a) { var o = OPS[op]; if (!num(a)) { a = o.min > 0 ? o.min : 0; } return Math.trunc(clamp(a, o.min, o.max)); }
  function u32(s) { return (Math.trunc(s) % 4294967296) >>> 0; }

  /* order: letters A B C F X, ' or U+2032 after one = prime; anything else ignored; <= 16 tokens; empty = ["A"] */
  function parseOrder(str) {
    var o = typeof str === "string" ? str : "", out = [], i;
    for (i = 0; i < o.length && out.length < LIMITS.order; i++) {
      if (LET.indexOf(o[i]) < 0) { continue; }
      var pr = o[i + 1] === "'" || o[i + 1] === "′";
      out.push(o[i] + (pr ? "'" : ""));
      if (pr) { i++; }
    }
    return out.length ? out : ["A"];
  }
  function fmtOrder(tokens, display) { return tokens.join(" ").replace(/'/g, display ? "′" : "'"); }

  /* form::form_of: rhythm.form -> the core's Cfg */
  function formOf(j) {
    var c = { present: false, on: false, seed: 1, fill: 0, vary: 0.5, sec: SECTIONS.map(function (s) {
      return { bars: s.bars, density: s.density, pat: s.pat, devOp: s.devOp, devArg: s.devArg, devAuto: s.devAuto, scene: s.scene, glide: s.glide };
    }), order: [A], prime: [false], n: 1, bars: 4 };
    if (!obj(j)) { return c; }
    c.present = true;
    c.on = j.on === true;
    c.seed = num(j.seed) ? u32(j.seed) : 1;
    var f = clampd(j, "fill", 0); c.fill = f >= 8 ? 8 : f >= 4 ? 4 : 0;
    c.vary = clampd(j, "vary", 0.5);
    if (obj(j.sections)) {
      c.sec.forEach(function (t, i) {
        var o = j.sections[LET[i]], d;
        if (!obj(o)) { return; }
        t.bars = Math.trunc(clampd(o, "bars", t.bars));
        t.density = clampd(o, "density", t.density);
        if (num(o.pat)) { t.pat = Math.trunc(rng01("pat", o.pat)); }
        if (num(o.scene)) { t.scene = Math.trunc(rng01("scene", o.scene)); }
        t.glide = Math.trunc(clampd(o, "glide", t.glide));
        if (o.dev !== undefined) {
          d = o.dev;
          var op = Array.isArray(d) && typeof d[0] === "string" ? opIndex(d[0]) : -1;
          t.devAuto = op < 0;
          t.devOp = op < 0 ? 0 : op;
          t.devArg = op < 0 ? 0 : clampArg(op, num(d[1]) ? d[1] : 0);
        }
      });
    }
    var tok = parseOrder(j.order);
    c.order = tok.map(function (t) { return LET.indexOf(t[0]); });
    c.prime = tok.map(function (t) { return t.length > 1; });
    c.n = 0; c.bars = 0;
    for (var i = 0; i < tok.length; i++) {   /* total <= 256 bars: the last sections dropped */
      if (i && c.bars + c.sec[c.order[i]].bars > LIMITS.formBars) { break; }
      c.bars += c.sec[c.order[i]].bars; c.n++;
    }
    c.order.length = c.prime.length = c.n;
    return c;
  }

  /* form::at: where transport bar `bar` (>= 0) falls; `form` is the stored object (or an absent one) */
  function formAt(form, bar) {
    var c = formOf(form), p = { idx: 0, sec: A, prime: false, bar_in: 0, bars: 0, start_bar: 0, pass: 0, fill: false, to_change: 0, prev_sec: A }, k, s;
    if (!c.on) {
      p.bar_in = Math.min(bar, 0x3FFFFFFF); p.to_change = 0x3FFFFFFF;
      p.fill = !!c.fill && (bar + 1) % c.fill === 0;
      return p;
    }
    var L = c.bars > 0 ? c.bars : 1, pos = bar % L, start = 0;
    p.pass = Math.floor(bar / L);
    while (p.idx < c.n - 1 && pos >= start + c.sec[c.order[p.idx]].bars) { start += c.sec[c.order[p.idx++]].bars; }
    p.sec = c.order[p.idx]; p.prime = c.prime[p.idx];
    p.bars = c.sec[p.sec].bars; p.bar_in = pos - start; p.start_bar = p.pass * L + start;
    p.prev_sec = X;
    for (k = 1; k <= c.n; k++) { s = c.order[(p.idx + c.n - k) % c.n]; if (s !== F) { p.prev_sec = s; break; } }
    p.fill = p.sec === F || (!!c.fill && (bar + 1) % c.fill === 0);
    p.to_change = p.bars - p.bar_in;
    for (k = 1; k < c.n; k++) { s = c.order[(p.idx + k) % c.n]; if (s !== p.sec) { break; } p.to_change += c.sec[s].bars; }
    return p;
  }

  /* the new melody keys' defaults (rhythm.melody); a step's p 100 and c 0 */
  function melodyDefaults() { return { len: 16, chain: [["repeat", 0]], cadence: "off", breath: 0 }; }

  /* a step [d, s, o, acc, p, c]: p and c as the core reads them, dropped at 100 / 0; the first four fields as written */
  function cleanStep(x) {
    if (!Array.isArray(x) || x.length <= 4) { return x; }
    var p = num(x[4]) ? Math.trunc(rng01("p", x[4])) : 100, c = num(x[5]) ? Math.trunc(rng01("c", x[5])) : 0;
    if (c >= NCOND) { c = 0; }
    return x.slice(0, 4).concat(c ? [p, c] : p !== 100 ? [p] : []);
  }
  function cleanSteps(st) { return Array.isArray(st) ? st.map(cleanStep) : st; }
  function cleanLen(v) { return num(v) ? Math.trunc(rng01("len", v)) : 16; }
  /* rhythm.melody's new keys; returns [the melody, anything new left] */
  function cleanMelody(m) {
    var out = {}, k, nw = false;
    if (m.steps !== undefined) {
      out.steps = cleanSteps(m.steps);
      nw = Array.isArray(out.steps) && out.steps.some(function (x) { return Array.isArray(x) && x.length > 4; });
    }
    var len = cleanLen(m.len);
    if (len !== 16) { out.len = len; }
    if (Array.isArray(m.pats) && m.pats.length) {   /* a non-object entry is a pattern of rests, as {} */
      out.pats = m.pats.slice(0, LIMITS.pats).map(function (o) {
        if (!obj(o)) { return {}; }
        return inOrder(o, { len: cleanLen(o.len) !== 16 ? cleanLen(o.len) : undefined, steps: o.steps !== undefined ? cleanSteps(o.steps) : undefined });
      });
    }
    if (Array.isArray(m.chain)) {
      var ch = [];
      m.chain.forEach(function (x) {
        var op = Array.isArray(x) && typeof x[0] === "string" ? opIndex(x[0]) : -1;
        if (op >= 0 && ch.length < LIMITS.chain) { ch.push([OPS[op].id, clampArg(op, num(x[1]) ? x[1] : NaN)]); }
      });
      if (ch.length && JSON.stringify(ch) !== JSON.stringify(melodyDefaults().chain)) { out.chain = ch; }
    }
    if (CADENCES.indexOf(m.cadence) > 0) { out.cadence = m.cadence; }
    var br = num(m.breath) ? Math.trunc(rng01("breath", m.breath)) : 0;
    if (br) { out.breath = br; }
    if (num(m.seed)) { out.seed = u32(m.seed); }
    if (Array.isArray(m.kept)) {
      var kp = m.kept.filter(num).map(u32).slice(0, 8);
      if (kp.length) { out.kept = kp; }
    }
    ["len", "pats", "chain", "cadence", "breath", "seed", "kept"].forEach(function (q) { if (out[q] !== undefined) { nw = true; } });
    MEL_NEW.forEach(function (q) { if (!(q in out)) { out[q] = undefined; } });   /* at its default: dropped */
    return [inOrder(m, out), nw];
  }
  /* src's keys in src's order: a key of vals replaces its value (dropped when vals holds it as undefined), the rest copied */
  function inOrder(src, vals) {
    var out = {}, k;
    for (k in src) { if (!(k in vals)) { out[k] = src[k]; } else if (vals[k] !== undefined) { out[k] = vals[k]; } }
    return out;
  }
  var MEL_NEW = ["len", "pats", "chain", "cadence", "breath", "seed", "kept"];
  /* fnum: a number, else def; clamped. ints truncate (the core's uint8 cast), build rounds (lround) */
  function rh(k, v, def, round) { var x = num(v) ? clamp(v, RH[k][0], RH[k][1]) : def; return round ? Math.round(x) : x; }
  function rhInt(k, v, def) { return Math.trunc(rh(k, v, def)); }
  /* the defaults the new rhythm keys leave: nothing stored (voices.*.len 0 = steps) */
  function rhythmDefaults() {
    var v = {};
    HIT_SLOTS.forEach(function (n) { v[n] = { len: 0, ratchet: 0, rN: 2 }; });
    return { voices: v, groove: { t: "straight", amt: 0 }, accent: { len: 0, pulses: 0, rot: 0, db: 0 }, mutate: 0, build: 0 };
  }
  /* rhythm's new keys, each dropped at its default; returns [vals for inOrder, anything new left] */
  function cleanRhythm(r) {
    var vals = {}, nw = false;
    if (obj(r.voices)) {
      var vs = {};
      HIT_SLOTS.forEach(function (n) {
        var v = r.voices[n];
        if (!obj(v)) { return; }
        var len = rhInt("len", v.len, 0), rat = rh("ratchet", v.ratchet, 0), rn = rhInt("rN", v.rN, 2);
        vs[n] = inOrder(v, { len: len || undefined, ratchet: rat || undefined, rN: rn !== 2 ? rn : undefined });
        if (len || rat || rn !== 2) { nw = true; }
      });
      vals.voices = inOrder(r.voices, vs);
    }
    var g = r.groove, gt = obj(g) ? GROOVES.indexOf(g.t) : -1, ga = obj(g) ? rh("amt", g.amt, 0) : 0;
    vals.groove = gt > 0 || ga ? { t: gt >= 0 ? GROOVES[gt] : "straight", amt: ga } : undefined;
    var a = obj(r.accent) ? { len: rhInt("len", r.accent.len, 0), pulses: rhInt("pulses", r.accent.pulses, 0), rot: rhInt("rot", r.accent.rot, 0), db: rh("db", r.accent.db, 0) } : null;
    vals.accent = a && (a.len || a.pulses || a.rot || a.db) ? a : undefined;
    vals.mutate = rh("mutate", r.mutate, 0) || undefined;
    vals.build = rh("build", r.build, 0, true) || undefined;
    ["groove", "accent", "mutate", "build"].forEach(function (k) { if (vals[k] !== undefined) { nw = true; } });
    return [vals, nw];
  }
  function sameDev(a, b) { return a.devAuto === b.devAuto && (a.devAuto || (a.devOp === b.devOp && a.devArg === b.devArg)); }
  /* rhythm.form minus everything at its default; null when nothing but the seed is left */
  function cleanForm(j) {
    if (!obj(j)) { return null; }
    var c = formOf(j), out = {}, nw = false;
    if (c.on) { out.on = true; }
    if (num(j.seed)) { out.seed = c.seed; }
    var tok = parseOrder(j.order);
    if (tok.length > 1 || tok[0] !== "A") { out.order = fmtOrder(tok.slice(0, c.n)); }
    if (c.fill) { out.fill = c.fill; }
    if (c.vary !== 0.5) { out.vary = c.vary; }
    var ss = {};
    c.sec.forEach(function (t, i) {
      var d = SECTIONS[i], q = {};
      ["bars", "density", "pat", "scene", "glide"].forEach(function (k) { if (t[k] !== d[k]) { q[k] = t[k]; } });
      if (!sameDev(t, d)) { q.dev = t.devAuto ? "auto" : [OPS[t.devOp].id, t.devArg]; }
      if (Object.keys(q).length) { ss[LET[i]] = q; }
    });
    if (Object.keys(ss).length) { out.sections = ss; }
    Object.keys(out).forEach(function (k) { if (k !== "seed") { nw = true; } });
    var o = {};
    for (var k in j) { if (out[k] !== undefined) { o[k] = out[k]; } }   /* the stored order (keys the core ignores go) */
    return { form: o, nw: nw };
  }
  /* what to store: old keys exactly as given, new keys only off their default (A-2). The form goes when it is off and nothing new
     is left (the device's own new keys count: kind "melody" | "hits" | "grains"). Never mutates rhythm. */
  function clean(rhythm, kind) {
    var r = obj(rhythm) ? rhythm : {}, vals = {}, nw = false;
    if (obj(r.melody)) {
      var m = cleanMelody(r.melody);
      vals.melody = m[0];
      if (kind === "melody") { nw = m[1]; }
    }
    var h = cleanRhythm(r);
    Object.keys(h[0]).forEach(function (k) { vals[k] = h[0][k]; });
    if (kind === "hits") { nw = nw || h[1]; }
    var f = cleanForm(r.form);
    vals.form = f && (f.nw || nw) ? f.form : undefined;
    return inOrder(r, vals);
  }
  /* the form, made the first time a new control leaves its default: a fresh seed, and the melody's cadence auto if unset.
     Only when the form is made: a cadence later set to "off" is stored as absent and must stay off. */
  function ensureForm(rhythm) {
    if (!obj(rhythm.form)) {
      rhythm.form = { seed: 1 + Math.floor(Math.random() * 2147483648) };
      if (obj(rhythm.melody) && rhythm.melody.cadence === undefined) { rhythm.melody.cadence = "auto"; }   /* spec: auto when a form is made */
    }
    return rhythm.form;
  }

  /* Generate a phrase: deterministic from seed (its own splitmix64). A: a contour over the chord degrees, mostly steps, a leap
     (<= 2) then a step back, ~2 notes in 3, downbeats accented, ending on the root. B answers A: the same rhythm, every interval
     mirrored (4 - A), ending on the 5th. C contrasts: half A's notes on even steps, the register's upper half (octave +1). */
  function rng(seed) {
    var M64 = 0xFFFFFFFFFFFFFFFFn, s = BigInt(u32(num(seed) ? seed : 1));
    return function () {
      s = (s + 0x9E3779B97F4A7C15n) & M64;
      var z = s;
      z = ((z ^ (z >> 30n)) * 0xBF58476D1CE4E5B9n) & M64;
      z = ((z ^ (z >> 27n)) * 0x94D049BB133111EBn) & M64;
      z ^= z >> 31n;
      return Number(z >> 11n) / 9007199254740992;
    };
  }
  /* m degrees from the root, inside 0..top, ending on the root: steps of 1, a leap of 2 sometimes and then a step back */
  function contour(r, m, top) {
    var out = [], cur = 0, back = 0, j, mv;
    for (j = 0; j < m; j++) {
      if (j) {
        mv = back ? -back : (r() < 0.8 ? 1 : 2) * (r() < 0.5 ? -1 : 1);
        back = Math.abs(mv) === 2 ? Math.sign(mv) : 0;
        if (cur + mv < 0 || cur + mv > top) { mv = -mv; back = -back; }
        cur = clamp(cur + mv, 0, top);   /* a leap reflected off both walls (top 2, from 1): stays a step inside */
        if (cur > m - 1 - j) { cur = m - 1 - j; back = 0; }   /* the root stays reachable by steps (the last one before was <= m - j) */
      }
      out.push(cur);
    }
    return out;
  }
  function generatePhrase(seed, opt) {
    var r = rng(seed), o = opt || {}, len = cleanLen(o.len), ns = num(o.slices) ? Math.trunc(clamp(o.slices, 1, 8)) : 8, i;
    var on = [];
    for (i = 0; i < len; i++) { if (i % 4 === 0 || r() < 5 / 9) { on.push(i); } }   /* downbeats + 5/9 of the rest: ~2 in 3 */
    var da = contour(r, on.length, 4);
    var rest = function () { return [-1, 0, 0, 0]; }, slice = function () { return Math.floor(r() * ns); };
    var a = [], b = [], c = [], k;
    for (i = 0; i < len; i++) { a.push(rest()); b.push(rest()); c.push(rest()); }
    on.forEach(function (st, j) {
      var acc = st % 4 === 0 ? 1 : 0, s = slice();
      a[st] = [da[j], s, 0, acc];
      b[st] = [j === on.length - 1 ? 2 : 4 - da[j], s, 0, acc];
    });
    var even = [];
    for (i = 2; i < len; i += 2) { even.push(i); }
    for (i = even.length - 1; i > 0; i--) { k = Math.floor(r() * (i + 1)); var t = even[i]; even[i] = even[k]; even[k] = t; }
    var cs = [0].concat(even.slice(0, Math.max(0, Math.floor(on.length / 2) - 1))).sort(function (x, y) { return x - y; });
    var dc = contour(r, cs.length, 2);
    cs.forEach(function (st, j) { c[st] = [dc[j], slice(), 1, st % 4 === 0 ? 1 : 0]; });
    return { A: { len: len, steps: a }, B: { len: len, steps: b }, C: { len: len, steps: c },
      chain: [["repeat", 0], ["seq", 1], ["repeat", 0], ["invert", 0]], cadence: "auto" };
  }

  /* a Rhythm form, seeded: one of the "+ fill + break" presets, the table's densities (A 1, B 1.3, X 0.15), a fill every 8 bars and a
     1-bar build. Returns { form, build }: the page stores form under rhythm.form and build on the rhythm. */
  function generateForm(seed, kind) {
    var r = rng(seed), tw = PRESETS.slice(PRESETS.length / 2), p = tw[Math.floor(r() * tw.length)];
    var form = { on: true, seed: 1 + Math.floor(r() * 2147483647), order: fmtOrder(parseOrder(p.order)), fill: 8,
      sections: { A: { density: 1 }, B: { density: 1.3 }, X: { density: 0.15 } } };
    return kind === "rhythm" ? { form: form, build: 1 } : { form: form };
  }

  function freeze(o) { Object.freeze(o); Object.keys(o).forEach(function (k) { if (o[k] && typeof o[k] === "object" && !Object.isFrozen(o[k])) { freeze(o[k]); } }); return o; }
  [SECTIONS, CONDS, OPS, CADENCES, PRESETS, RANGES, LIMITS, GROOVES, RH, HIT_SLOTS].forEach(freeze);
  var api = { SECTIONS: SECTIONS, CONDS: CONDS, OPS: OPS, CADENCES: CADENCES, PRESETS: PRESETS, PAT_PREV: PAT_PREV, SCENE_PREV: SCENE_PREV, RANGES: RANGES, LIMITS: LIMITS, GROOVES: GROOVES, RH: RH, HIT_SLOTS: HIT_SLOTS, rhythmDefaults: rhythmDefaults, generateForm: generateForm,
    parseOrder: parseOrder, fmtOrder: fmtOrder, formOf: formOf, formAt: formAt, melodyDefaults: melodyDefaults, clean: clean,
    ensureForm: ensureForm, generatePhrase: generatePhrase };
  if (typeof module === "object" && module.exports) { module.exports = api; } else { root.FsSeqModel = api; }
})(typeof globalThis !== "undefined" ? globalThis : this);
