/* The Fieldscape core in an AudioWorklet. The main thread fetches core.wasm and passes its bytes
   in processorOptions: { wasm, device, params: [[index, value], ...] }. Params can also arrive
   later on the port as [index, value]. Same C interface as iOS and Android (core/fieldscape.h). */
class FieldscapeCore extends AudioWorkletProcessor {
  constructor(opts) {
    super();
    const o = opts.processorOptions;
    let mem;
    const inst = new WebAssembly.Instance(new WebAssembly.Module(o.wasm), {
      /* views are re-created on every call, so memory growth needs no notice */
      env: new Proxy({}, { get: () => () => 0 }),
      wasi_snapshot_preview1: new Proxy({
        /* the core's timing stats; the audio thread has only Date.now(), so on the web these
           are millisecond-coarse - phone timing comes from the native hosts */
        clock_time_get: (id, prec, ptr) => { new BigInt64Array(mem.buffer, ptr, 1)[0] = BigInt(Date.now()) * 1000000n; return 0; }
      }, { get: (t, k) => t[k] || (() => 0) })
    });
    const x = this.x = inst.exports;
    mem = x.memory;
    if (x._initialize) { x._initialize(); }
    /* No TextEncoder in AudioWorkletGlobalScope; device ids are ASCII. */
    const name = Uint8Array.from(o.device + "\0", (ch) => ch.charCodeAt(0));
    const p = x.malloc(name.length);
    new Uint8Array(x.memory.buffer, p, name.length).set(name);
    this.dev = x.fs_create(p);
    x.free(p);
    x.fs_prepare(this.dev, sampleRate, 128);
    for (const [i, v] of o.params || []) { x.fs_set_param(this.dev, i, v); }
    this.stats = x.malloc(32);
    this.port.onmessage = (e) => {
      const m = e.data;
      if (Array.isArray(m)) { x.fs_set_param(this.dev, m[0], m[1]); }
      else if (m.type === "source") {
        try { this.setSource(m.channels); this.port.postMessage({ type: "source", frames: m.channels[0].length }); }
        catch (err) { this.port.postMessage({ type: "error", where: "source", message: String(err) }); }
      }
      else if (m.type === "note") { x.fs_bench_note(this.dev, m.hz, x.fs_bench_time(this.dev) + m.in, m.dur, m.vel); }
      else if (m.type === "stop") { x.fs_bench_stop(this.dev); }
      /* the lab's Route panel (sample harmony 3a), device "piece": a route's patch, the walk along it, a role's recording and
         its analysis, the chord playing. Strings arrive as UTF-8 bytes (no TextEncoder in this scope). */
      else if (m.type === "route") { const p = this.str(m.bytes); x.fs_piece_default_tuning(this.dev, m.tuning); this.route = x.fs_piece_add_route(this.dev, p); x.free(p); }
      else if (m.type === "patch") { const p = this.str(m.bytes); x.fs_piece_set_route(this.dev, this.route, p); x.free(p); }
      else if (m.type === "walk") { x.fs_piece_walk(this.dev, m.off ? -1 : this.route, m.t || 0, m.off ? 1e9 : 0); }
      else if (m.type === "role") {
        const n = m.channels[0].length, ptrs = x.malloc(4 * m.channels.length);
        const bufs = m.channels.map(() => x.malloc(4 * n));
        if (!ptrs || bufs.some((p) => !p)) {      /* out of memory: say so, never write at address 0 */
          bufs.forEach((p) => p && x.free(p)); if (ptrs) { x.free(ptrs); }
          this.port.postMessage({ type: "error", where: "role", message: "out of memory" }); return;
        }
        bufs.forEach((p, k) => new Float32Array(x.memory.buffer, p, n).set(m.channels[k]));
        new Uint32Array(x.memory.buffer, ptrs, bufs.length).set(bufs);
        x.fs_piece_role_source(this.dev, m.role, bufs.length, BigInt(n), ptrs);
        bufs.forEach((p) => x.free(p)); x.free(ptrs);
      }
      else if (m.type === "analysis") { const p = this.str(m.bytes); x.fs_piece_role_analysis(this.dev, m.role, p); x.free(p); }
      else if (m.type === "chord") {
        const cnt = x.malloc(4), lab = x.malloc(64), i = x.fs_piece_chord(this.dev, cnt, lab, 64);
        const count = new Int32Array(x.memory.buffer, cnt, 1)[0], b = new Uint8Array(x.memory.buffer, lab, 64);
        let e = 0; while (e < 64 && b[e]) { e++; }
        const label = b.slice(0, e); x.free(cnt); x.free(lab);
        this.port.postMessage({ type: "chord", i, count, label }, [label.buffer]);
      }
      else if (m.type === "ring") {             /* a copy only; the page does the measuring */
        if (!this.ring) { this.ring = x.malloc(4 * 65536); }
        const n = x.fs_bench_ring(this.dev, this.ring), a = new Float32Array(n);
        a.set(new Float32Array(x.memory.buffer, this.ring, n));
        this.port.postMessage({ type: "ring", samples: a }, [a.buffer]);
      }
      else if (m.type === "stats") {
        x.fs_stats(this.dev, this.stats);
        const v = new DataView(x.memory.buffer, this.stats, 32);
        this.port.postMessage({ type: "stats", late: v.getInt32(0, true), underruns: v.getInt32(4, true),
          maxMs: v.getFloat32(8, true), frames: Number(v.getBigInt64(16, true)), wraps: v.getInt32(24, true) });
      }
    };
  }
  str(u8) {      /* a NUL-terminated copy in wasm memory; free it after the call */
    const p = this.x.malloc(u8.length + 1), v = new Uint8Array(this.x.memory.buffer, p, u8.length + 1);
    v.set(u8); v[u8.length] = 0; return p;
  }
  /* Copies the recording into wasm memory once; the device reads it from there (host-owned). */
  setSource(channels) {
    const x = this.x, n = channels[0].length, ptrs = x.malloc(4 * channels.length);
    if (this.src) { x.fs_set_source(this.dev, 0, 0, 0); this.src.forEach((p) => x.free(p)); x.free(this.srcPtrs); }
    this.src = channels.map((c) => { const p = x.malloc(4 * n); new Float32Array(x.memory.buffer, p, n).set(c); return p; });
    new Uint32Array(x.memory.buffer, ptrs, channels.length).set(this.src);
    this.srcPtrs = ptrs;
    x.fs_set_source(this.dev, channels.length, n, ptrs);
  }
  process(inputs, outputs) {
    const x = this.x, out = outputs[0], inp = inputs[0], n = out[0].length;
    for (let c = 0; c < 2; c++) {
      if (inp && inp[c]) { new Float32Array(x.memory.buffer, x.fs_in(this.dev, c), n).set(inp[c]); }
    }
    x.fs_process(this.dev, n);
    for (let c = 0; c < out.length; c++) {
      out[c].set(new Float32Array(x.memory.buffer, x.fs_out(this.dev, Math.min(c, 1)), n));
    }
    return true;
  }
}
registerProcessor("fieldscape-core", FieldscapeCore);

/* The whole walk (core/engine.cpp) in an AudioWorklet: the four stretch voices, the piece and the
   mix, driven by positions from the page. Everything is called on this audio thread, between
   renders. Messages in: { type: "features" | "places", bytes: Uint8Array (UTF-8 GeoJSON) },
   { type: "walk", lon, lat }, { type: "source", kind: "S" | "R", index, sub, id, channels, pcm:
   Int16Array interleaved }. Out: { type: "need", bytes } (lines "S slot id path" / "R handle slot
   id path") and { type: "state", bytes } (JSON) - raw UTF-8, since this scope has neither
   TextEncoder nor TextDecoder. */
/* Light mode (fs_engine_light): a machine that keeps running late steps the engine down - 1 light, 2 lighter - and says so
   ({ type: "light", level }). Slow blocks are the core's own count (fs_engine_stats; Date.now()-coarse here, so a block is
   counted slow when it read 3 ms or more: it took over 2 ms of its 2.67). A step needs LIGHT_SHARE of the blocks in the last
   LIGHT_WINDOW s slow: a GC pause or a page load makes a few slow blocks, an overloaded machine (a 2017 MacBook Air on a heavy
   route) a third or more. Not counted: the first LIGHT_GRACE s after the engine starts, a route starts, or features, an edit,
   a recording, a pitch track, a role's recording or analysis arrive (a cold patch read costs 2-6 ms), nor the LIGHT_SETTLE s
   after a step. A steady stream of those (a setter dragging a knob) keeps detection off meanwhile - it errs toward full sound. It never steps back up;
   a reload starts at 0. */
const LIGHT_WINDOW = 2, LIGHT_SHARE = 0.1, LIGHT_GRACE = 3, LIGHT_SETTLE = 1;
class FieldscapeEngine extends AudioWorkletProcessor {
  constructor(opts) {
    super();
    let mem;
    /* tests only (processorOptions.testSlowMs, from window.__fa.testSlowMs): each block runs this many ms longer, inside the
       core's own timing - the wait follows the block's first clock read, which is fs_engine_process's start */
    const burnMs = +opts.processorOptions.testSlowMs || 0;
    const inst = new WebAssembly.Instance(new WebAssembly.Module(opts.processorOptions.wasm), {
      env: new Proxy({}, { get: () => () => 0 }),
      wasi_snapshot_preview1: new Proxy({
        clock_time_get: (id, prec, ptr) => {
          new BigInt64Array(mem.buffer, ptr, 1)[0] = BigInt(Date.now()) * 1000000n;
          if (this.burn) { this.burn = false; const end = Date.now() + burnMs; while (Date.now() < end) { /* a slow machine */ } }
          return 0;
        }
      }, { get: (t, k) => t[k] || (() => 0) })
    });
    this.burnMs = burnMs; this.burn = false;
    const x = this.x = inst.exports;
    mem = x.memory;
    if (x._initialize) { x._initialize(); }
    this.e = x.fs_engine_create(sampleRate, 128);
    /* the screen's live reads (fs_engine_morphs / _chord / _route), ~30 times a second */
    this.liveEvery = Math.max(1, Math.round(sampleRate / 128 / 30)); this.liveN = 0;
    this.morphs = x.malloc(7 * 24 * 8); this.nums = x.malloc(24); this.label = x.malloc(32);
    this.rolesP = x.fs_engine_roles ? x.malloc(4 * 24) : 0;     /* 3c.1: each role's level and notes (lab build only) */
    this.pointP = x.fs_engine_point ? x.malloc(4 * (2 + 3 * 96)) : 0; this.watching = false;   /* 8a: the open point's level, grains */
    this.statsP = x.fs_engine_stats ? x.malloc(32) : 0;
    this.fxP = x.fs_engine_fx_live ? x.malloc(4 * 32) : 0;     /* the route's master FX live values (core/modfx.hpp Live) */
    this.formP = x.fs_engine_form ? x.malloc(16) : 0;           /* seq 1: the watched point's form position (order index, bar in section, pass, step) */
    this.hitsP = x.fs_engine_hits ? x.malloc(64) : 0;           /* seq 2: its hits - each one's own step and this loop's mutation mask */
    this.light = 0; this.lightOn = !!(x.fs_engine_light && this.statsP);
    this.lwin = new Uint8Array(Math.round(LIGHT_WINDOW * sampleRate / 128)); this.lw = 0; this.ln = 0;   /* slow (1) or not, a block each */
    this.lneed = Math.ceil(LIGHT_SHARE * this.lwin.length); this.lgrace = 0; this.graceFor(LIGHT_GRACE);
    this.lslow = 0; this.lmax = 0; this.lroute = -1;   /* the core's slow count last read; the slowest block since the page last asked */
    this.port.onmessage = (ev) => {
      const m = ev.data;
      try {
        if (m.type === "features" || m.type === "upsert" || m.type === "source" || m.type === "track" || m.type === "analysis" || m.type === "role") { this.graceFor(LIGHT_GRACE); }
        if (m.type === "features" || m.type === "places") {
          const p = this.bytes(m.bytes);
          (m.type === "features" ? x.fs_engine_features : x.fs_engine_places)(this.e, p);
          x.free(p);
        } else if (m.type === "walk") {
          const need = x.fs_engine_step(this.e, m.lon, m.lat);
          this.port.postMessage({ type: "need", bytes: this.cstr(need) });
          this.port.postMessage({ type: "state", bytes: this.cstr(x.fs_engine_state(this.e)) });
        } else if (m.type === "upsert") {          /* a setter's edit: one feature, new or changed */
          const p = this.bytes(m.bytes);
          x.fs_engine_upsert(this.e, p);
          x.free(p);
        } else if (m.type === "remove") {
          const id = this.bytes(Uint8Array.from(m.id + "", (ch) => ch.charCodeAt(0)));
          x.fs_engine_remove(this.e, id);
          x.free(id);
        } else if (m.type === "solo") {
          const id = this.bytes(Uint8Array.from(m.id + "", (ch) => ch.charCodeAt(0)));
          x.fs_engine_solo(this.e, id);
          x.free(id);
        } else if (m.type === "mixer" && x.fs_engine_mixer) {   /* the cards' mute / solo and the playback choice */
          const mu = this.bytes(m.mute), so = this.bytes(m.solo);   /* UTF-8 bytes from the page */
          x.fs_engine_mixer(this.e, mu, so); x.fs_engine_playback(this.e, m.playback | 0);
          x.free(mu); x.free(so);
        } else if (m.type === "role") {           /* 3c lab mode: a role's recording (as FieldscapeCore) */
          const n = m.channels[0].length, ptrs = x.malloc(4 * m.channels.length), bufs = m.channels.map(() => x.malloc(4 * n));
          if (!ptrs || bufs.some((p) => !p)) { bufs.forEach((p) => p && x.free(p)); if (ptrs) { x.free(ptrs); } this.port.postMessage({ type: "error", message: "role: out of memory" }); return; }
          bufs.forEach((p, k) => new Float32Array(x.memory.buffer, p, n).set(m.channels[k]));
          new Uint32Array(x.memory.buffer, ptrs, bufs.length).set(bufs);
          x.fs_engine_role_source(this.e, m.role, bufs.length, BigInt(n), ptrs);
          bufs.forEach((p) => x.free(p)); x.free(ptrs);
        } else if (m.type === "analysis") {
          const p = this.bytes(m.bytes); x.fs_engine_role_analysis(this.e, m.role, p); x.free(p);
        } else if (m.type === "stats" && this.statsP) {   /* the core's own timing (fs_engine_stats): blocks slower than their audio
                                                             so far ("slow"; underruns too, as the dock reads it), the slowest since the
                                                             last ask - Date.now()-coarse here: a block reads 0, 1, 2 or 3+ ms, and a
                                                             128-frame block at 48 kHz lasts 2.67 */
          x.fs_engine_stats(this.e, this.statsP);
          const v = new DataView(x.memory.buffer, this.statsP, 32), slow = v.getInt32(4, true);
          const maxMs = Math.max(v.getFloat32(8, true), this.lmax); this.lmax = 0;   /* light mode's reads reset the core's slowest too */
          this.port.postMessage({ type: "stats", slow, underruns: slow, maxMs, light: this.light });
        } else if (m.type === "watch" && x.fs_engine_watch) {
          const id = this.bytes(Uint8Array.from((m.id || "") + "", (ch) => ch.charCodeAt(0)));
          x.fs_engine_watch(this.e, id); x.free(id); this.watching = !!m.id;
        } else if (m.type === "track" && x.fs_engine_source_track) {   /* 5 lab mode: a point recording's pitch track */
          const p = this.bytes(m.bytes), id = this.bytes(Uint8Array.from(m.id + "", (ch) => ch.charCodeAt(0)));
          x.fs_engine_source_track(this.e, m.kind.charCodeAt(0), m.index, m.sub, id, p);
          x.free(id); x.free(p);
        } else if (m.type === "source") {
          const n = m.pcm.length, p = x.fs_alloc_i16(n);
          new Int16Array(x.memory.buffer, p, n).set(m.pcm);
          const id = this.bytes(Uint8Array.from(m.id + "", (ch) => ch.charCodeAt(0)));
          x.fs_engine_source(this.e, m.kind.charCodeAt(0), m.index, m.sub, id, m.channels, BigInt(n / m.channels), p);
          x.free(id);
        }
      } catch (err) { this.port.postMessage({ type: "error", message: String(err && err.stack || err) }); }
    };
  }
  /* nums: clock (f64) at 0, root at 8, shown at 12, chord count at 16 (i32) */
  live() {
    const x = this.x, p = this.nums;
    const n = x.fs_engine_morphs(this.e, this.morphs, 24, p, p + 8, p + 12);
    const step = x.fs_engine_chord(this.e, p + 16, this.label, 32);
    const v = new DataView(x.memory.buffer, p, 24);
    const m = new Float64Array(7 * Math.max(0, n));
    m.set(new Float64Array(x.memory.buffer, this.morphs, m.length));
    let roles = null;
    if (this.rolesP) { x.fs_engine_roles(this.e, this.rolesP, 6); roles = new Float32Array(24); roles.set(new Float32Array(x.memory.buffer, this.rolesP, 24)); }
    let point = null;
    if (this.pointP && this.watching) {
      const c = x.fs_engine_point(this.e, this.pointP, 96);
      if (c >= 0) { point = new Float32Array(2 + 3 * c); point.set(new Float32Array(x.memory.buffer, this.pointP, 2 + 3 * c)); }
    }
    let fx = null;
    if (this.fxP && x.fs_engine_fx_live(this.e, 0, this.fxP)) { fx = new Float32Array(32); fx.set(new Float32Array(x.memory.buffer, this.fxP, 32)); }
    let form = null;
    if (this.formP && this.watching && x.fs_engine_form(this.e, this.formP) === 1) { form = new Float32Array(4); form.set(new Float32Array(x.memory.buffer, this.formP, 4)); }
    let hits = null;
    if (this.hitsP && this.watching && x.fs_engine_hits(this.e, this.hitsP) === 1) { hits = new Float32Array(16); hits.set(new Float32Array(x.memory.buffer, this.hitsP, 16)); }
    const tr = [m.buffer]; if (roles) { tr.push(roles.buffer); } if (point) { tr.push(point.buffer); } if (fx) { tr.push(fx.buffer); } if (form) { tr.push(form.buffer); } if (hits) { tr.push(hits.buffer); }
    const route = x.fs_engine_route(this.e);
    if (route !== this.lroute) { if (route >= 0) { this.graceFor(LIGHT_GRACE); } this.lroute = route; }   /* a route starts: its cold reads */
    this.port.postMessage({ type: "live", n, clock: v.getFloat64(0, true), root: v.getInt32(8, true), shown: v.getInt32(12, true),
      route, chord: { step, count: v.getInt32(16, true), label: this.cstr(this.label) }, morphs: m, roles, point, fx, form, hits }, tr);
  }
  bytes(u8) {      /* a NUL-terminated copy in wasm memory; free it after the call */
    const p = this.x.malloc(u8.length + 1);
    const v = new Uint8Array(this.x.memory.buffer, p, u8.length + 1);
    v.set(u8); v[u8.length] = 0;
    return p;
  }
  cstr(p) {
    const b = new Uint8Array(this.x.memory.buffer);
    let e = p; while (b[e]) { e++; }
    return b.slice(p, e);
  }
  graceFor(s) { this.lgrace = Math.max(this.lgrace, Math.round(s * sampleRate / 128)); this.lwin.fill(0); this.ln = 0; }
  /* a block's verdict into the window; a step when enough of it ran late (a few integer ops a block, no allocation) */
  watchLight() {
    const x = this.x;
    x.fs_engine_stats(this.e, this.statsP);
    if (!this.lstat || this.lstat.buffer !== x.memory.buffer) { this.lstat = new Int32Array(x.memory.buffer, this.statsP, 3); this.lstatF = new Float32Array(x.memory.buffer, this.statsP, 3); }
    const slow = this.lstat[1], s = slow > this.lslow ? 1 : 0;
    this.lslow = slow; if (this.lstatF[2] > this.lmax) { this.lmax = this.lstatF[2]; }
    if (this.lgrace > 0) { this.lgrace--; return; }
    this.ln += s - this.lwin[this.lw]; this.lwin[this.lw] = s; this.lw = this.lw + 1 === this.lwin.length ? 0 : this.lw + 1;
    if (this.ln >= this.lneed) {
      this.light++; x.fs_engine_light(this.e, this.light);
      this.port.postMessage({ type: "light", level: this.light });
      this.graceFor(LIGHT_SETTLE);
    }
  }
  process(inputs, outputs) {
    const x = this.x, out = outputs[0], n = out[0].length;
    this.burn = this.burnMs > 0;
    x.fs_engine_process(this.e, n);      /* the core times it (fs_engine_stats) */
    this.burn = false;
    if (this.lightOn && this.light < 2) { this.watchLight(); }
    for (let c = 0; c < out.length; c++) {
      out[c].set(new Float32Array(x.memory.buffer, x.fs_engine_out(this.e, Math.min(c, 1)), n));
    }
    if (++this.liveN >= this.liveEvery) { this.liveN = 0; this.live(); }
    return true;
  }
}
registerProcessor("fieldscape-engine", FieldscapeEngine);

/* The lab's master (sample harmony 2b): x2.5 (2c listening: x2 still "too low"), then a 5 ms look-ahead limiter to -1 dBFS. Kerem heard "clicks and clips"
   on dense Dry progressions: the oversampled curve before this rang past full scale (output peaks 1.14). Here the gain
   falls over the 5 ms before a peak arrives, so nothing passes -1 dBFS and nothing is shaped; quiet passages are
   exactly x2.5. Lab only - the walk's FieldscapeEngine never uses it. */
class FsLimiter extends AudioWorkletProcessor {
  constructor() {
    super();
    this.L = Math.round(sampleRate * 0.005); this.buf = [new Float32Array(this.L), new Float32Array(this.L)];
    this.peaks = new Float32Array(this.L); this.w = 0; this.g = 1;
    this.ka = 1 - Math.exp(-1 / (0.0008 * sampleRate)); this.kr = 1 - Math.exp(-1 / (0.15 * sampleRate));
  }
  process(inputs, outputs) {
    const inp = inputs[0] || [], out = outputs[0], n = out[0].length, C = 0.891, L = this.L;
    const src = (c, i) => 2.5 * (((inp[c] || inp[0]) || [])[i] || 0);   /* x2.5 (Kerem 2026-10-04: "too low") */
    for (let i = 0; i < n; i++) {
      let p = 0; for (let c = 0; c < out.length; c++) p = Math.max(p, Math.abs(src(c, i)));
      this.peaks[this.w] = p;
      let m = 0; for (let k = 0; k < L; k++) if (this.peaks[k] > m) m = this.peaks[k];   /* ponytail: an O(L) scan per sample (~0.05 ms a block); a monotonic deque if it ever costs */
      const tgt = m > C ? C / m : 1;
      this.g += (tgt - this.g) * (tgt < this.g ? this.ka : this.kr);
      for (let c = 0; c < out.length; c++) {
        const x = src(c, i), d = this.buf[c][this.w]; this.buf[c][this.w] = x;
        const y = d * this.g; out[c][i] = y > C ? C : y < -C ? -C : y;
      }
      this.w = (this.w + 1) % L;
    }
    return true;
  }
}
registerProcessor("fs-limiter", FsLimiter);
