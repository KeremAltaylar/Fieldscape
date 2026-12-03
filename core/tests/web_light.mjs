/* Light mode (seq 1b, .superpowers/sdd/2026-12-01-sequencer-form/light-mode-brief.md): the engine steps itself down on a machine
   that keeps running late, and the page says so - "light mode" beside the status on the desk, a chip on the listener's panel.
   A heavy draft route in the sea (metal x3, the master FX all nine): no points, so nothing downloads from Storage.
   1: as this PC plays it, light mode never engages (its slow blocks per 2 s are printed: the threshold's margin).
   2: a slow machine (window.__fa.testSlowMs: the worklet makes every block 4 ms longer, inside the core's timing) - after a
      reload (which starts at level 0) light mode engages within the window, the note shows, and it stays.
     node tools/serve.mjs 8765    (repo root, in another shell)
     node core/tests/web_light.mjs          FS_SHOTS=<dir> for light-desk-1440.png, light-desk-1024.png, light-listener-*.png */
import { spawn } from "node:child_process";
import { mkdtempSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { targets, session } from "../../tools/cdp.mjs";

const URL = process.env.FS_URL || "http://localhost:8765/";
const SHOTS = process.env.FS_SHOTS || "";
const ROUTE = [[28.95, 40.93], [28.952, 40.931]];
const TIP = "This computer is running behind, so some effects are simplified. Phones and newer computers play the full sound.";
const ch = spawn("C:/Program Files/Google/Chrome/Application/chrome.exe",
  ["--headless=new", "--remote-debugging-port=9277", "--autoplay-policy=no-user-gesture-required", "--user-data-dir=" + mkdtempSync(join(tmpdir(), "fs-light-")), "about:blank"]);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (name, ok, got) => { console.log((ok ? "PASS " : "FAIL ") + name + (ok ? "" : "  (got " + JSON.stringify(got) + ")")); if (!ok) failed++; };
try {
  let t; for (let i = 0; i < 50 && !t; i++) { try { t = (await targets(9277))[0]; } catch { await sleep(200); } }
  const s = session(t); await s.ready;
  const errors = [];
  s.on((m) => { if (m.method === "Runtime.exceptionThrown") errors.push(JSON.stringify(m.params.exceptionDetails).slice(0, 400)); });
  await s.send("Runtime.enable"); await s.send("Page.enable");
  const ev = async (e) => (await s.send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result.value;
  const J = async (e) => JSON.parse(await ev("JSON.stringify(" + e + ")"));
  const size = async (w, h) => { await s.send("Emulation.setDeviceMetricsOverride", { width: w, height: h, deviceScaleFactor: 1, mobile: false }); await sleep(400); };
  const shot = async (name) => { if (!SHOTS) return; const r = await s.send("Page.captureScreenshot", { format: "png" }); writeFileSync(join(SHOTS, name + ".png"), Buffer.from(r.data, "base64")); };
  const stats = () => ev("new Promise(function (r) { if (!__fa.coreStats(function (m) { r({ slow: m.slow, maxMs: m.maxMs }); })) { r(null); } })");
  /* the page, signed in, with a heavy route under the walker and the sound on; slowMs: the test-only slow machine */
  const start = async (slowMs) => {
    await s.send("Page.navigate", { url: URL });
    for (let i = 0; i < 100 && !(await ev("!!(window.__fa && __fa.walkTo && window.fsListen && document.body.classList.contains('world'))")); i++) await sleep(300);
    await sleep(2500);
    await ev("fsListen._gate(true), 0"); await sleep(600);
    const fresh = !(await ev("window.__fa.light || 0")) && !(await ev("!!document.querySelector('.ls-light:not([hidden])')"));
    if (slowMs) { await ev(`window.__fa.testSlowMs = ${slowMs}, 0`); }
    const rid = await ev(`__fa.addRoute(${JSON.stringify(ROUTE)}, 'light test')`), R = JSON.stringify(rid);
    await ev(`__fa.patchEdit(${R}, function (p) {
      ["voice", "sect", "v3"].forEach(function (k) { p[k] = Object.assign({}, p[k], { on: true, synth: "metal" }); });
      p.comp = Object.assign({}, p.comp, { voice: { style: "strum", rate: "8n", tones: [0, 1, 2, 3, 4], spread: 20 }, sect: { style: "strum", rate: "8n", tones: [0, 1, 2, 3, 4], spread: 20 },
                                           v3: { style: "swells", rate: "2n", tones: [0, 1, 2, 3, 4] } });
      p.mfx = FsFxModel.clean({ ret: 1, shift: { mix: 1, hz: 30, fb: 0.3 }, swarm: { mix: 1, zero: 1 }, phase: { mix: 1, stages: 12 }, comb: { mix: 1 }, vowel: { mix: 1 },
                                cloud: { mix: 1, dens: 40, size: 500, spray: 0.5 }, tape: { mix: 1, drive: 0.5 }, echo: { mix: 1, shift: 5, wobble: 0.5, tone: 0.3 }, space: { mix: 1 } }); }), 0`);
    /* when each level and the route arrive, in the page, from Sound (ms) */
    await ev(`(function(){ var t0 = performance.now(); __fa._lt = {}; setInterval(function () { var l = __fa.light || 0;
      if (l && !__fa._lt[l]) { __fa._lt[l] = performance.now() - t0; }
      if (!__fa._lt.route && __fa.core && __fa.core.route_id === ${R}) { __fa._lt.route = performance.now() - t0; } }, 50); })(), 0`);
    await ev("fsListen.sound()");
    let on = false;
    for (let i = 0; i < 40 && !on; i++) { await ev(`__fa.walkTo(${ROUTE[0][0] + 0.0005 + i * 1e-7}, ${ROUTE[0][1] + 0.00025})`); await sleep(400); on = await ev(`!!(window.__fa.core && __fa.core.route_id === ${R})`); }
    return { R, on, fresh };
  };

  await size(1440, 900);
  /* 1: as this PC plays it */
  const a = await start(0);
  check("the heavy route plays", a.on, a);
  const slow = []; let lvl = 0;
  for (let i = 0; i < 20; i++) { await sleep(1000); const m = await stats(); slow.push(m ? m.slow : -1); lvl = Math.max(lvl, (await ev("window.__fa.light || 0"))); }
  const per2 = slow.slice(2).map((v, i) => v - slow[i]);
  console.log("this PC: slow blocks so far each second " + JSON.stringify(slow) + "; most in any 2 s " + Math.max(...per2) + " (a step needs 75 of 750)");
  check("a normal run never engages light mode", lvl === 0 && !(await ev("!!document.querySelector('.ls-light:not([hidden])')")), { lvl });

  /* 2: a slow machine; the reload starts at 0 */
  const b = await start(4);
  check("after a reload the level is 0 and the note hidden", b.fresh, b);
  for (let i = 0; i < 60 && (await ev("window.__fa.light || 0")) < 2; i++) await sleep(250);
  const lt = await J("__fa._lt"), at1 = (lt[1] || -1e3) / 1000, at2 = (lt[2] || -1e3) / 1000, ar = (lt.route || -1e3) / 1000;
  console.log(`slow machine, from Sound: route playing at ${ar} s, light at ${at1} s, lighter at ${at2} s`);
  check("…light mode engages within the window: after the 3 s grace, within 8 s of Sound", at1 >= 3 && at1 <= 8, lt);
  check("…and steps to lighter while it still runs late (1 s settle + the window)", at2 > at1 + 1 && at2 <= at1 + 4, lt);
  const contrast = (sel, bgSel) => ev(`(function(){
    var c = document.createElement('canvas').getContext('2d');
    function rgb(css) { c.clearRect(0, 0, 1, 1); c.fillStyle = '#000'; c.fillStyle = css; c.fillRect(0, 0, 1, 1); var d = c.getImageData(0, 0, 1, 1).data; return [d[0], d[1], d[2]]; }
    function bgOf(e) { for (; e; e = e.parentElement) { var b = getComputedStyle(e).backgroundColor; if (b && b !== 'rgba(0, 0, 0, 0)' && b !== 'transparent') { return b; } } return getComputedStyle(document.body).backgroundColor; }
    function L(p) { var v = p.map(function (x) { x /= 255; return x <= 0.04045 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4); }); return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]; }
    var e = document.querySelector(${JSON.stringify(sel)}), f = L(rgb(getComputedStyle(e).color)), g = L(rgb(bgOf(document.querySelector(${JSON.stringify(bgSel)}))));
    return (Math.max(f, g) + 0.05) / (Math.min(f, g) + 0.05); })()`);
  /* the chip beside Sound - signed in (the desk) and signed out (the listener), panel open and folded */
  const chip = () => J("(function(){ var e = [].filter.call(document.querySelectorAll('.ls-light'), function (x) { return x.offsetWidth > 0; })[0]; if (!e) return null; var b = e.getBoundingClientRect(), h = e.parentNode.getBoundingClientRect(); return { text: e.textContent, title: e.title, w: b.width, inside: b.right <= h.right + 1 && b.left >= h.left - 1, page: document.documentElement.scrollWidth - innerWidth }; })()");
  for (const [who, gate] of [["desk", true], ["listener", false]]) {
    await ev(`fsListen._gate(${gate}), 0`); await sleep(1200);
    for (const [w, hgt] of [[1440, 900], [1024, 700]]) {
      await size(w, hgt); await sleep(600);
      const c = await chip();
      check(`${who} ${w} x ${hgt}: the chip beside Sound with its tooltip, inside its row, no sideways scroll`, !!c && /light mode/i.test(c.text) && c.title === TIP && c.w > 0 && c.inside && c.page <= 0, c);
      if (w === 1440) { const cr = await contrast(".ls-light", "#ls-panel"); check(`…contrast at least 4.5:1`, cr >= 4.5, cr); }
      await shot(`light-${who}-${w}`);
    }
  }
  /* review I1: Sound never moves when the chip appears - its rect with the chip and without (the state's light masked, a GPS
     fix "HOLDING" shown: the widest head), open and folded, at desk, laptop and phone widths; and nothing spills sideways */
  await ev(`(function(){ if (fsListen._lightMask) return 0; var o = fsListen.state; fsListen._lightMask = true;
    fsListen.state = function () { var st = o.apply(this, arguments); if (window.__lightOff) { st.light = 0; } if (window.__holding) { st.gps = { on: true, held: true, acc: 12 }; } return st; }; return 0; })()`);
  const soundAt = async (on) => { await ev(`window.__lightOff = ${!on}, fsListen._changed(), 0`); await sleep(400); return J(`(function(){
    var v = function (sel) { return [].filter.call(document.querySelectorAll(sel), function (x) { return x.offsetWidth > 0; })[0]; };
    var b = v('#ls-sound'), c = v('.ls-light'), r = b.getBoundingClientRect(), row = b.parentNode.getBoundingClientRect();
    return { x: r.x, y: r.y, w: r.width, chip: !!c, inside: [].every.call(b.parentNode.children, function (k) { var q = k.getBoundingClientRect(); return !q.width || (q.left >= row.left - 1 && q.right <= row.right + 1); }),
             spill: [].filter.call(b.parentNode.children, function (k) { var q = k.getBoundingClientRect(); return q.width && (q.left < row.left - 1 || q.right > row.right + 1); }).map(function (k) { return k.className + ' ' + k.textContent.slice(0, 20); }),
             row: [row.left, row.right], page: document.documentElement.scrollWidth - innerWidth }; })()`); };
  for (const [w, hgt, mob] of [[1440, 900, false], [1024, 700, false], [390, 844, true], [360, 780, true], [320, 640, true]]) {
    await s.send("Emulation.setDeviceMetricsOverride", { width: w, height: hgt, deviceScaleFactor: mob ? 2 : 1, mobile: mob }); await sleep(700);
    for (const fold of [false, true]) {
      if (fold !== (await ev("!!document.querySelector('#ls-bar') && !document.querySelector('#ls-bar').hidden"))) { await ev("document.getElementById('ls-grip').click(), 0"); await sleep(500); }
      await ev("window.__holding = true, 0");
      const off = await soundAt(false), on = await soundAt(true);
      check(`${w} px ${fold ? "folded" : "open"}: Sound stays put when the chip appears, nothing spills (GPS holding)`,
        !off.chip && on.chip && Math.abs(on.x - off.x) <= 0.5 && Math.abs(on.y - off.y) <= 0.5 && Math.abs(on.w - off.w) <= 0.5 && on.inside && on.page <= 0, { off, on });
      if (w === 390) await shot(`light-listener-phone-${fold ? "folded" : "open"}`);
    }
  }
  await ev("window.__holding = false, window.__lightOff = false, fsListen._changed(), 0");
  /* review M6: the sentence reaches a screen reader with the chip, and is announced once */
  const a11y = await J(`(function(){ var c = document.querySelector('.ls-light'), l = document.getElementById('ls-light-said');
    return { said: l && l.getAttribute('role') === 'status' && l.textContent, inChip: c && c.querySelector('.ls-vh') && c.querySelector('.ls-vh').textContent }; })()`);
  check("the chip's sentence is read with it and announced once (a status region)", !!a11y.said && a11y.said.indexOf(TIP) >= 0 && !!a11y.inChip && a11y.inChip.indexOf(TIP) >= 0, a11y);
  await sleep(4000);
  check("light mode stays engaged", (await ev("window.__fa.light || 0")) === 2 && !!(await ev("!!document.querySelector('.ls-light:not([hidden])')")), await ev("window.__fa.light"));
  check("no page errors", errors.length === 0, errors);
} catch (e) { console.log("FAIL " + (e && e.stack || e)); failed++; }
finally { ch.kill(); }
console.log(failed ? failed + " FAILED" : "all passed");
process.exit(failed ? 1 : 0);
