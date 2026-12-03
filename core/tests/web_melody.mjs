/* Melody, the fourth point device (Kerem, 2026-10-29): a draft point's recording cut into slices at its onsets, each heard at
   its pitch; the panel's line edited; the point heard on the walk; the panel on one screen, desk and phone. Nothing is published.
     node tools/serve.mjs 8765    (repo root, in another shell)
     node core/tests/web_melody.mjs */
import { spawn } from "node:child_process";
import { mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { targets, session } from "../../tools/cdp.mjs";

const URL = process.env.FS_URL || "http://localhost:8765/";
const ch = spawn("C:/Program Files/Google/Chrome/Application/chrome.exe",
  ["--headless=new", "--remote-debugging-port=9268", "--autoplay-policy=no-user-gesture-required", "--user-data-dir=" + mkdtempSync(join(tmpdir(), "fs-melody-")), "about:blank"]);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (name, ok, got) => { console.log((ok ? "PASS " : "FAIL ") + name + (ok ? "" : "  (got " + JSON.stringify(got) + ")")); if (!ok) failed++; };
/* 1.5 s of a decaying click train as a WAV file, built in the page */
const WAV0 = `(function(name){ var sr = 22050, n = sr * 1.5, b = new ArrayBuffer(44 + n * 2), v = new DataView(b);
  function s(o, t) { for (var i = 0; i < t.length; i++) v.setUint8(o + i, t.charCodeAt(i)); }
  s(0, "RIFF"); v.setUint32(4, 36 + n * 2, true); s(8, "WAVEfmt "); v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true);
  v.setUint32(24, sr, true); v.setUint32(28, sr * 2, true); v.setUint16(32, 2, true); v.setUint16(34, 16, true); s(36, "data"); v.setUint32(40, n * 2, true);
  for (var i = 0; i < n; i++) v.setInt16(44 + i * 2, (Math.random() * 2 - 1) * 12000 * Math.exp(-(i % 4000) / 800), true);
  return new File([b], name, { type: "audio/wav" }); })`;
const WAV = `(function(name){ var sr = 22050, n = sr * 2, b = new ArrayBuffer(44 + n * 2), v = new DataView(b), hz = [220, 261.6, 329.6, 0, 220, 293.7, 196, 0];
  function s(o, t) { for (var i = 0; i < t.length; i++) v.setUint8(o + i, t.charCodeAt(i)); }
  s(0, "RIFF"); v.setUint32(4, 36 + n * 2, true); s(8, "WAVEfmt "); v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true);
  v.setUint32(24, sr, true); v.setUint32(28, sr * 2, true); v.setUint16(32, 2, true); v.setUint16(34, 16, true); s(36, "data"); v.setUint32(40, n * 2, true);
  for (var i = 0; i < n; i++) { var k = Math.floor(i / (sr / 4)), t = (i % (sr / 4)) / sr, f = hz[k], e = Math.exp(-t * 9);
    var x = f ? Math.sin(2 * Math.PI * f * i / sr) : (Math.random() * 2 - 1); v.setInt16(44 + i * 2, x * e * 14000, true); }
  return new File([b], name, { type: "audio/wav" }); })`;
try {
  let t; for (let i = 0; i < 50 && !t; i++) { try { t = (await targets(9268))[0]; } catch { await sleep(200); } }
  const s = session(t); await s.ready;
  await s.send("Runtime.enable"); const logs = []; s.on((msg) => { if (msg.method === "Runtime.consoleAPICalled") logs.push(msg.params.args.map((a) => a.value || a.description).join(" ")); }); await s.send("Page.enable");
  const ev = async (e) => (await s.send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result.value;
  await s.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });
  await s.send("Page.navigate", { url: URL });
  for (let i = 0; i < 100 && !(await ev("!!(window.__fa && __fa.walkTo && window.fsListen && document.body.classList.contains('world'))")); i++) await sleep(300);
  await sleep(3000);
  await ev("fsListen._gate(true), 0"); await sleep(800);
  const place = async (lon, lat) => {
    await ev(`__fa.map.jumpTo({ center: [${lon}, ${lat}], zoom: 17 }), 0`); await sleep(1200);
    await ev("document.querySelector(\"#ls-tools [data-mode='point']\").click(), 0"); await sleep(400);
    const c = JSON.parse(await ev("JSON.stringify((function(){ var b = __fa.map.getContainer().getBoundingClientRect(), p = __fa.map.project(__fa.map.getCenter()); return { x: b.x + p.x, y: b.y + p.y }; })())"));
    await s.send("Input.dispatchMouseEvent", { type: "mousePressed", x: c.x, y: c.y, button: "left", clickCount: 1 });
    await s.send("Input.dispatchMouseEvent", { type: "mouseReleased", x: c.x, y: c.y, button: "left", clickCount: 1 });
    await sleep(1200);
    return ev("fsListen.selected()");
  };
  const at = async (id) => JSON.parse(await ev(`JSON.stringify(__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].geometry.coordinates)`));
  const walkHear = async ([lon, lat]) => {
    let best = -120;
    for (let i = 0; i < 30 && best < -50; i++) { await ev(`__fa.walkTo(${lon + i * 1e-7}, ${lat})`); await sleep(400); best = Math.max(best, await level()); }
    return best;
  };

  const level = () => ev("__fa.coreLevel ? __fa.coreLevel() : -120");
  const hear = async ([lon, lat]) => {
    let e = 0; for (let i = 0; i < 8; i++) { await ev(`__fa.walkTo(${lon + i * 1e-7}, ${lat})`); await sleep(250); e += Math.pow(10, (await level()) / 10); }
    return 10 * Math.log10(e / 8 + 1e-30);
  };
  /* Melody (Kerem, 2026-10-29): a draft point, a recording of eight notes 0.25 s apart, two of them noise */
  const P = [29.09, 41.05];
  const id = await place(P[0], P[1]);
  await ev(`(function(){ var dt = new DataTransfer(); dt.items.add(${WAV}("m.wav")); var inp = document.getElementById("rec-file"); inp.files = dt.files; inp.dispatchEvent(new Event("change")); })()`);
  await sleep(2500);
  check("the card offers Melody", await ev("!!document.querySelector(\".recmode [data-amode='melody']\")"), null);
  await ev("document.querySelector(\".recmode [data-amode='melody']\").click(), 0"); await sleep(600);
  await ev("document.querySelector('#ls-card #f-rhythm').click(), 0");
  let m = null;
  for (let i = 0; i < 30; i++) { await sleep(500); m = JSON.parse(await ev(`JSON.stringify((__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].properties.rhythm || {}).melody || null)`)); if (m && m.slices && m.slices.length) break; }
  console.log("slices", JSON.stringify(m && m.slices));
  check("its slices are found at the onsets (8, 0.25 s apart)", m && m.slices.length === 8 && m.slices.every((s, i) => Math.abs(s[0] - i * 0.25) < 0.03), m && m.slices);
  const hz = m ? m.slices.map((s) => s[2]) : [];
  const near = (a, b) => a > 0 && Math.abs(1200 * Math.log2(a / b)) < 40;
  check("each pitched slice is heard at its note (A3 C4 E4 · A3 D4 G3)", near(hz[0], 220) && near(hz[1], 261.6) && near(hz[2], 329.6) && near(hz[4], 220) && near(hz[5], 293.7) && near(hz[6], 196), hz);
  check("the noise slices are unpitched", hz[3] === 0 && hz[7] === 0, hz);
  await sleep(800);
  const ui = JSON.parse(await ev(`JSON.stringify({ title: document.getElementById("rp-title").textContent, cells: document.querySelectorAll("#rp-body .melgrid .mc").length,
    lit: document.querySelectorAll("#rp-body .melgrid .mc.on").length, rows: document.querySelectorAll("#rp-body .melsl").length, scroll: document.documentElement.scrollHeight - innerHeight })`));
  check("the panel: Melody, 5 x 16 cells, a line already in it, 8 slices listed", /Melody/.test(ui.title) && ui.cells === 80 && ui.lit >= 6 && ui.rows === 8, ui);
  check("it fits one screen", ui.scroll === 0, ui);
  /* a cell placed, a lit one opened */
  await ev("document.querySelectorAll('#rp-body .melgrid .mc')[1 * 16 + 1].click(), 0"); await sleep(400);
  const st1 = JSON.parse(await ev(`JSON.stringify(__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].properties.rhythm.melody.steps[1])`));
  check("clicking a cell puts that step's note on that degree (the 7th)", st1[0] === 3, st1);
  await ev("document.querySelectorAll('#rp-body .melgrid .mc')[1 * 16 + 1].click(), 0"); await sleep(400);
  check("clicking a lit cell opens its slice / octave / accent / plays / on loops", await ev("!document.querySelector('#rp-body .melpop').hidden && document.querySelectorAll('#rp-body .melpop .melseg').length === 5"), null);
  await ev("[].filter.call(document.querySelectorAll('#rp-body .melpop button'), function (b) { return b.textContent === '+1'; })[0].click(), 0"); await sleep(300);
  check("the octave is set", await ev(`__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].properties.rhythm.melody.steps[1][2]`) === 1, null);
  /* A-2: old controls (gate, vary, a cell, a step's slice/octave) never write the form or a new key */
  const R = async () => JSON.parse(await ev(`JSON.stringify(__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].properties.rhythm)`));
  const NEW = ["len", "pats", "chain", "cadence", "breath", "seed", "kept"];
  const oldOnly = (r) => !("form" in r) && NEW.every((k) => !(k in r.melody)) && r.melody.steps.every((x) => x.length <= 4);
  const knob = (k, v) => ev(`(function(){ var i = document.querySelector('#rp-body input[data-k=${k}]'); i.value = ${v}; i.dispatchEvent(new Event('input', { bubbles: true })); return 0; })()`);
  await knob("gate", 0.6); await knob("vary", 0.5); await sleep(200);
  await ev("document.querySelectorAll('#rp-body .melgrid .mc')[2 * 16 + 6].click(), 0"); await sleep(300);
  const r0 = await R();
  check("A-2: gate, vary, a cell and a step's octave leave no form and no new key", oldOnly(r0) && r0.melody.gate === 0.6 && r0.melody.steps[6][0] === 2, r0);
  check("the desk's Generate writes a phrase now (Generate a line gone)", await ev("[].some.call(document.querySelectorAll('#rp-body button'), function (b) { return b.textContent === 'Generate'; }) && ![].some.call(document.querySelectorAll('#rp-body button'), function (b) { return b.textContent === 'Generate a line'; })"), null);
  await ev("document.querySelector('#rp-close, #rhythmpanel .ppclose') && document.querySelector('#rp-close, #rhythmpanel .ppclose').click(), 0"); await sleep(300);
  await ev("document.querySelector(\"#ls-tools [data-mode='select']\").click(), 0"); await sleep(300);
  await ev("fsListen.select(null), 0"); await sleep(300);
  await ev("__fa.walkTo(29.2, 41.2)"); await sleep(300);
  await ev("document.querySelector('#ls-sound').click()"); await sleep(2500);
  const Q = await at(id);   /* where it was placed */
  let best = -120; for (let i = 0; i < 30 && best < -45; i++) { await ev(`__fa.walkTo(${Q[0] + i * 1e-7}, ${Q[1]})`); await sleep(400); best = Math.max(best, await level()); }
  const lv = await hear(Q);
  check("walked into, the melody point sounds", lv > -50, [best, lv]);
  check("A-2: playing it wrote nothing new", oldOnly(await R()), await R());

  /* seq 1 Part 1 Task 10: the form strip and the Melody panel's new controls (design/seq/melody-mock.html), at the point, sound on */
  const open = async () => { await ev(`fsListen.select(${JSON.stringify(id)}), 0`); await sleep(700); await ev("document.querySelector('#ls-card #f-rhythm').click(), 0"); await sleep(1200); };
  const click = (sel, i = 0) => ev(`(function(){ var e = document.querySelectorAll(${JSON.stringify(sel)})[${i}]; if (!e) return false; e.click(); return true; })()`);
  const byText = (sel, t) => ev(`(function(){ var e = [].filter.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent.trim() === ${JSON.stringify(t)}; })[0]; if (!e) return false; e.click(); return true; })()`);
  const key = async (k, code, vk) => { for (const type of ["keyDown", "keyUp"]) await s.send("Input.dispatchKeyEvent", { type, key: k, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, text: type === "keyDown" && k === "Enter" ? "\r" : undefined }); await sleep(250); };
  await open();
  const opened = await R();
  check("A-2: opening the panel with its strip wrote nothing", oldOnly(opened) && await ev("!!document.querySelector('#rp-body .seq-strip')"), opened);
  /* final review N3, A-2: breath to 0 and cadence to "off" through their real events reach commitNew's "nothing changed" branch */
  await ev("(function(){ var i = document.querySelector('#rp-body input[data-k=breath]'); i.value = 0; i.dispatchEvent(new Event('input', { bubbles: true })); return 0; })()"); await sleep(200);
  await ev("(function(){ var c = document.querySelector('#rp-body select[data-k=cadence]'); c.value = 'off'; c.dispatchEvent(new Event('change', { bubbles: true })); return 0; })()"); await sleep(300);
  const n3 = await R();
  check("A-2: breath 0 and cadence off on an old point: the rhythm unchanged, no form, no melody.cadence", JSON.stringify(n3) === JSON.stringify(opened) && !("form" in n3) && !("cadence" in n3.melody), n3.form || n3.melody.cadence);
  /* final review m5: Delete on a panel control (Generate) never deletes the point */
  await ev("[].filter.call(document.querySelectorAll('#rp-body .melgen button'), function (b) { return b.textContent === 'Generate'; })[0].focus(), 0");
  await key("Delete", "Delete", 46);
  check("Delete with Generate focused: the point is still there, still selected", await ev(`__fa.features().some(function (f) { return f.properties.id === ${JSON.stringify(id)}; }) && fsListen.selected() === ${JSON.stringify(id)}`), null);
  /* fix round 1, A-2: a new control pressed at its current default writes nothing (no form, no cadence) */
  await click("#rp-body .seq-fill button", 0); await sleep(400);
  await click("#rp-body .melgrid .mc.on", 0); await sleep(400);
  await byText("#rp-body .melpop button", "100 %"); await sleep(300);
  await byText("#rp-body .melpop button", "always"); await sleep(300);
  await key("Escape", "Escape", 27);
  await click("#rp-body .melchain .melcc", 0); await sleep(400);
  await byText("#rp-body .seq-pop button", "repeat"); await sleep(300);
  await key("Escape", "Escape", 27);
  const still = await R();
  check("A-2: fill off, a step's 100 % / always, the chain's repeat pressed again: the rhythm unchanged, no form, no cadence", JSON.stringify(still) === JSON.stringify(opened), still.form || still.melody.cadence);
  /* fix round 1, a11y: Enter on a lit step moves the focus into its popover; Escape gives it back to the step */
  await ev("document.querySelector('#rp-body .melgrid .mc.on').focus(), 0");
  const stepLabel = await ev("document.activeElement.getAttribute('aria-label')");
  await key("Enter", "Enter", 13);
  check("Enter on a step: the focus is inside its popover (a named dialog)", await ev("!!document.activeElement.closest('#rp-body .melpop') && document.querySelector('#rp-body .melpop').getAttribute('role') === 'dialog' && !!document.querySelector('#rp-body .melpop').getAttribute('aria-label')"), null);
  await key("Escape", "Escape", 27);
  check("Escape: the focus is back on the step", await ev("document.activeElement.getAttribute('aria-label')") === stepLabel, await ev("document.activeElement.getAttribute('aria-label')"));
  await ev("document.querySelector('#rp-body .seq-fill button').focus(), 0");
  await ev("document.querySelector('#rp-body .seq-power').click(), 0"); await sleep(500);
  await ev("document.querySelector('#rp-body .seq-chip').focus(), 0"); await key("Enter", "Enter", 13);
  check("Enter on a chip: the focus is inside the section's popover (a named dialog)", await ev("!!document.activeElement.closest('#rp-body .seq-pop') && !!document.querySelector('#rp-body .seq-pop').getAttribute('aria-label')"), null);
  await key("Escape", "Escape", 27);
  await ev("document.querySelector('#rp-body .seq-power').click(), 0"); await sleep(500);
  /* len 24 */
  await ev("(function(){ var i = document.querySelector('#rp-body .melpat input'); i.value = 24; i.dispatchEvent(new Event('change', { bubbles: true })); return 0; })()"); await sleep(500);
  let r1 = await R();
  check("steps 24: the form appears with a seed, melody.len 24", !!r1.form && typeof r1.form.seed === "number" && r1.melody.len === 24, r1.form);
  await click("#rp-body .seq-pages button", 1); await sleep(500);
  const pg = JSON.parse(await ev("JSON.stringify({ first: document.querySelector('#rp-body .melgrid .mc').getAttribute('aria-label'), dis: [].map.call(document.querySelectorAll('#rp-body .seq-pages button'), function (b) { return b.disabled; }), past: document.querySelectorAll('#rp-body .melgrid .mc.past').length })"));
  check("page 2 shows steps 17-32, pages 3 and 4 disabled, 25-32 dimmed", /^step 17,/.test(pg.first) && pg.dis.join() === "false,false,true,true" && pg.past === 8 * 5, pg);
  /* step 21: placed on the 5th, then its probability 50 % and condition 1:2 */
  await click("#rp-body .melgrid .mc", 2 * 16 + 4); await sleep(400);
  await click("#rp-body .melgrid .mc", 2 * 16 + 4); await sleep(400);
  await byText("#rp-body .melpop button", "50 %"); await sleep(300);
  await byText("#rp-body .melpop button", "1:2"); await sleep(300);
  r1 = await R();
  check("a step's probability 50 % and condition 1:2 stored as [d,s,o,acc,50,1]", JSON.stringify((r1.melody.steps[20] || []).slice(4)) === "[50,1]" && (r1.melody.steps[20] || [])[0] === 2, r1.melody.steps[20]);
  await key("Escape", "Escape", 27);
  check("Escape closes the step's popover, the point stays selected", await ev(`document.querySelector('#rp-body .melpop').hidden && fsListen.selected() === ${JSON.stringify(id)}`), null);
  /* the chain */
  await click("#rp-body .melchain .add"); await sleep(500);
  r1 = await R();
  check("a chain chip added stores the chain", Array.isArray(r1.melody.chain) && r1.melody.chain.length === 2, r1.melody.chain);
  await key("Escape", "Escape", 27);
  /* the strip: a preset, a chip's bars, form off and on */
  await ev("(function(){ var s = document.querySelector('#rp-body .seq-presets'); var i = [].map.call(s.options, function (o) { return o.textContent; }).indexOf('ABAC'); s.value = s.options[i].value; s.dispatchEvent(new Event('change', { bubbles: true })); return 0; })()"); await sleep(500);
  r1 = await R();
  check("preset ABAC: order 'A B A C', the form on", r1.form.order === "A B A C" && r1.form.on === true, r1.form);
  check("the strip shows four chips", await ev("document.querySelectorAll('#rp-body .seq-chip:not(.add)').length") === 4, null);
  await click("#rp-body .seq-chip", 0); await sleep(400);
  check("a chip opens its section", await ev("!!document.querySelector('#rp-body .seq-pop')"), null);
  await byText("#rp-body .seq-pop .seq-step button", "−"); await sleep(400);
  await byText("#rp-body .seq-pop .seq-step button", "−"); await sleep(400);
  r1 = await R();
  check("a chip's bars 2 stored (and the popover stays open)", !!(r1.form.sections && r1.form.sections.A && r1.form.sections.A.bars === 2) && await ev("!!document.querySelector('#rp-body .seq-pop')"), r1.form);
  await key("Escape", "Escape", 27);
  /* the lit chip follows the engine's form over 3 bars (72 bpm: 3.3 s a bar) */
  const live = [];
  for (let i = 0; i < 12; i++) {
    await sleep(900);
    live.push(JSON.parse(await ev("new Promise(function (ok) { requestAnimationFrame(function () { var c = document.querySelector('#rp-body .seq-chip.play'); ok(JSON.stringify([c ? +c.dataset.i : null, __fa.coreForm ? __fa.coreForm[0] : null, !!document.querySelector('#rp-body .seq-head.preview')])); }); })")));
  }
  console.log("lit chip vs core.form[0]", JSON.stringify(live));
  check("with sound on, the lit chip and core.form[0] agree over 3 bars (and it moved)", live.every((x) => x[1] !== null && x[0] === x[1] && !x[2]) && new Set(live.map((x) => x[1])).size > 1, live);
  /* seq 1b (clicks on a 2017 MacBook Air): the strip touches the DOM only when the position moves - over 2 s (under one
     bar at 72 bpm, at most one bar change and a few steps) a handful of mutations, not one a frame; the head still glides */
  const mut = JSON.parse(await ev(`new Promise(function (ok) { var n = 0, h = document.querySelector('#rp-body .seq-head'), x0 = h.getBoundingClientRect().left;
    var mo = new MutationObserver(function (l) { n += l.length; }); mo.observe(document.querySelector('#rp-body .seq-strip'), { attributes: true, childList: true, subtree: true, characterData: true });
    setTimeout(function () { mo.disconnect(); ok(JSON.stringify([n, Math.abs(h.getBoundingClientRect().left - x0)])); }, 2000); })`));
  console.log("strip mutations in 2 s, head moved px", JSON.stringify(mut));
  check("the strip is quiet between positions (<= 12 mutations in 2 s, was one a frame) and the head glides", mut[0] <= 12 && mut[1] > 0, mut);
  /* review M4/M5: a resize re-reads the chips (the head lands on the lit chip), and reduced motion steps the head (no glide) */
  await s.send("Emulation.setEmulatedMedia", { features: [{ name: "prefers-reduced-motion", value: "reduce" }] });
  await s.send("Emulation.setDeviceMetricsOverride", { width: 1300, height: 900, deviceScaleFactor: 1, mobile: false }); await sleep(600);
  const rm = JSON.parse(await ev(`JSON.stringify((function () { var h = document.querySelector('#rp-body .seq-head'), c = document.querySelector('#rp-body .seq-chip.play'), hb = h.getBoundingClientRect(), cb = c.getBoundingClientRect();
    return [h.getAnimations().length, hb.left >= cb.left - 2 && hb.left <= cb.right + 2]; })())`));
  check("after a resize under reduced motion: no glide, the head on the lit chip", rm[0] === 0 && rm[1], rm);
  await s.send("Emulation.setEmulatedMedia", { features: [] });
  await s.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false }); await sleep(600);
  check("motion allowed again: the head glides", await ev("document.querySelector('#rp-body .seq-head').getAnimations().length === 1"), null);
  /* keyboard */
  await ev("document.querySelector('#rp-body .seq-chip').focus(), 0");
  await key("ArrowRight", "ArrowRight", 39);
  check("ArrowRight moves to the next chip", await ev("document.activeElement.classList.contains('seq-chip') && document.activeElement.dataset.i === '1'"), null);
  await key("Enter", "Enter", 13);
  check("Enter opens it", await ev("!!document.querySelector('#rp-body .seq-pop')"), null);
  await key("Escape", "Escape", 27);
  check("Escape closes it and gives the chip back its focus", await ev("!document.querySelector('#rp-body .seq-pop') && document.activeElement.dataset.i === '1'"), null);
  await ev("document.querySelector('#rp-body .melgrid .mc:not(:disabled)').focus(), 0");
  await key("ArrowRight", "ArrowRight", 39);
  const kc = await ev("document.activeElement.getAttribute('aria-label')");
  check("arrows move between the grid's cells", /^step 18, 9/.test(kc), kc);
  check("every chip and every cell inside the length is a tab stop", await ev("[].every.call(document.querySelectorAll('#rp-body .seq-chip, #rp-body .melgrid .mc:not(.past)'), function (b) { return b.tagName === 'BUTTON' && !b.disabled && b.tabIndex >= 0; })"), null);
  /* form off */
  await click("#rp-body .seq-power"); await sleep(500);
  r1 = await R();
  check("Form off: form.on false, the strip says so", !r1.form.on && await ev("!!document.querySelector('#rp-body .seq-offmsg')"), r1.form);
  await click("#rp-body .seq-power"); await sleep(500);
  /* Generate, Keep, recall */
  await byText("#rp-body .melgen button", "Generate"); await sleep(500);
  const g1 = await R();
  const seed1 = g1.melody.seed;
  check("Generate: A, B and C stored, the seed shown", Array.isArray(g1.melody.pats) && g1.melody.pats.length === 2 && g1.melody.steps.length === 24 && typeof seed1 === "number" &&
    await ev("document.querySelector('#rp-body .melseed input').value") === String(seed1), { seed: seed1, pats: g1.melody.pats && g1.melody.pats.length });
  await byText("#rp-body .melgen button", "Keep"); await sleep(400);
  check("Keep: kept has the seed", ((await R()).melody.kept || []).indexOf(seed1) >= 0, (await R()).melody.kept);
  await byText("#rp-body .melgen button", "Generate"); await sleep(500);
  const g2 = await R();
  await byText("#rp-body .melkept button", String(seed1)); await sleep(500);
  const g3 = await R();
  check("a kept chip restores the same A", g2.melody.seed !== seed1 && JSON.stringify(g3.melody.steps) === JSON.stringify(g1.melody.steps) && g3.melody.seed === seed1, [seed1, g2.melody.seed, g3.melody.seed]);
  await ev("document.querySelector('#rp-body .melkept button').focus(), 0");
  await s.send("Input.dispatchKeyEvent", { type: "keyDown", key: "z", code: "KeyZ", windowsVirtualKeyCode: 90, modifiers: 2 }); await s.send("Input.dispatchKeyEvent", { type: "keyUp", key: "z", code: "KeyZ", windowsVirtualKeyCode: 90, modifiers: 2 }); await sleep(500);
  check("Ctrl+Z undoes the generation (one step)", (await R()).melody.seed === g2.melody.seed, (await R()).melody.seed);
  /* fix round 1: an edit after a generation ends its undo - Ctrl+Z keeps the edit */
  await byText("#rp-body .melgen button", "Generate"); await sleep(500);
  await click("#rp-body .melgrid .mc:not(.on):not(.half):not(.past)", 0); await sleep(400);
  const edited = await R();
  await ev("document.querySelector('#rp-body .melgen button').focus(), 0");
  await s.send("Input.dispatchKeyEvent", { type: "keyDown", key: "z", code: "KeyZ", windowsVirtualKeyCode: 90, modifiers: 2 }); await s.send("Input.dispatchKeyEvent", { type: "keyUp", key: "z", code: "KeyZ", windowsVirtualKeyCode: 90, modifiers: 2 }); await sleep(500);
  check("Generate, then a cell edited, then Ctrl+Z: the edit is kept", JSON.stringify(await R()) === JSON.stringify(edited), null);
  /* fit, and the screenshots: the form on, then a step's popover open */
  const fit = () => ev(`(function(){ var b = document.getElementById('rp-body'), br = b.getBoundingClientRect(), sp = 0, who = '', low = 0;
    [].forEach.call(b.querySelectorAll('*'), function (e) { var r = e.getBoundingClientRect(); if (!r.width && !r.height) return; if (e.closest('[hidden]')) return;
      var o = Math.max(r.right - br.right, r.bottom - br.bottom, br.left - r.left); if (o > sp + 0.5) { sp = o; who = e.className || e.tagName; } low = Math.max(low, r.bottom); });
    return JSON.stringify({ page: document.documentElement.scrollHeight - innerHeight, scroll: b.scrollHeight - b.clientHeight, spill: Math.round(sp * 10) / 10, who: String(who), free: Math.round(br.bottom - low) }); })()`);
  const fs = await import("node:fs");
  for (const [w, h] of [[1440, 900], [1024, 700]]) {
    await s.send("Emulation.setDeviceMetricsOverride", { width: w, height: h, deviceScaleFactor: 1, mobile: false }); await sleep(900);
    await open(); await sleep(600);
    const a = JSON.parse(await fit());
    await click("#rp-body .melgrid .mc.on"); await sleep(500);
    const b = JSON.parse(await fit());
    console.log("fit " + w + "x" + h, JSON.stringify(a), "popover", JSON.stringify(b));
    check(`fit ${w}x${h}: page 0, #rp-body scroll 0, spill 0 (popover open too)`, a.page === 0 && a.scroll <= 0 && a.spill === 0 && b.page === 0 && b.scroll <= 0 && b.spill === 0, [a, b]);
    if (w === 1440) {
      await key("Escape", "Escape", 27);
      fs.writeFileSync("build/30-melody-form.png", Buffer.from((await s.send("Page.captureScreenshot", { format: "png" })).data, "base64"));
      await click("#rp-body .melgrid .mc.on"); await sleep(400);
      fs.writeFileSync("build/31-melody-popover.png", Buffer.from((await s.send("Page.captureScreenshot", { format: "png" })).data, "base64"));
      await key("Escape", "Escape", 27);
    } else {
      await key("Escape", "Escape", 27);
      fs.writeFileSync("build/30-melody-form-1024.png", Buffer.from((await s.send("Page.captureScreenshot", { format: "png" })).data, "base64"));
    }
  }
  /* contrast (C-7): every enabled text in the strip and the Line column's new rows, against what is under it */
  const con = JSON.parse(await ev(`(function(){ var cv = document.createElement('canvas'); cv.width = cv.height = 1; var x = cv.getContext('2d', { willReadFrequently: true });
    function rgb(c) { x.clearRect(0, 0, 1, 1); x.fillStyle = '#000'; x.fillStyle = c; x.fillRect(0, 0, 1, 1); var d = x.getImageData(0, 0, 1, 1).data; return [d[0], d[1], d[2], d[3] / 255]; }
    function lum(c) { return c.slice(0, 3).map(function (v) { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }).reduce(function (s, v, i) { return s + v * [0.2126, 0.7152, 0.0722][i]; }, 0); }
    function under(e) { var st = []; for (; e; e = e.parentElement) { var c = rgb(getComputedStyle(e).backgroundColor); if (c[3] > 0) { st.push(c); if (c[3] >= 1) break; } } var o = [16, 20, 18];
      for (var i = st.length - 1; i >= 0; i--) { var a = st[i][3]; o = [0, 1, 2].map(function (k) { return st[i][k] * a + o[k] * (1 - a); }); } return o; }
    var worst = 99, who = '';
    [].forEach.call(document.querySelectorAll('#rp-body .seq-strip *, #rp-body .melpat *, #rp-body .seq-pages *, #rp-body .melchain *, #rp-body .melgen *, #rp-body .melkept *'), function (e) {
      if (![].some.call(e.childNodes, function (n) { return n.nodeType === 3 && n.textContent.trim(); })) return;
      if (e.closest(':disabled, [aria-disabled=true]')) return;
      var cs = getComputedStyle(e), fg = rgb(cs.color), bg = under(e), op = 1; for (var q = e; q; q = q.parentElement) op *= +getComputedStyle(q).opacity;
      fg = [0, 1, 2].map(function (k) { return fg[k] * fg[3] * op + bg[k] * (1 - fg[3] * op); });
      var L1 = lum(fg), L2 = lum(bg), r = (Math.max(L1, L2) + 0.05) / (Math.min(L1, L2) + 0.05); if (r < worst) { worst = r; who = (e.className || e.tagName) + ' "' + e.textContent.trim().slice(0, 20) + '"'; } });
    return JSON.stringify({ worst: Math.round(worst * 100) / 100, who: who }); })()`));
  console.log("contrast", JSON.stringify(con));
  check("contrast: enabled text in the new controls >= 4.5:1", con.worst >= 4.5, con);
  await ev("document.querySelector('#rp-close, #rhythmpanel .ppclose') && document.querySelector('#rp-close, #rhythmpanel .ppclose').click(), 0"); await sleep(300);
  /* a phone: the Line tab fits */
  await s.send("Emulation.setDeviceMetricsOverride", { width: 390, height: 844, deviceScaleFactor: 2, mobile: true }); await sleep(1200);
  await ev(`fsListen.select(${JSON.stringify(id)}), 0`); await sleep(900);
  await ev("document.querySelector('#ls-card #f-rhythm').click(), 0"); await sleep(1500);
  const ph = JSON.parse(await ev(`(function(){ var out = {}; ["Line", "Slices", "Note"].forEach(function (t) {
      var b = [].filter.call(document.querySelectorAll('#rp-body .pptabs button'), function (x) { return x.textContent === t; })[0]; if (b) b.click();
      var over = [].map.call(document.querySelectorAll('#rp-body *'), function (e) { return e.scrollHeight - e.clientHeight > 1 && getComputedStyle(e).overflowY !== 'visible' ? (e.className || e.tagName) + ':' + (e.scrollHeight - e.clientHeight) : null; }).filter(Boolean);
      var g = document.querySelector('#rp-body .melgrid'), gw = g && g.getBoundingClientRect();
      out[t] = { tab: !!b, over: over, page: document.documentElement.scrollHeight - innerHeight, wide: gw ? Math.round(gw.right) : null }; });
    return JSON.stringify(out); })()`));
  check("on a phone each tab fits without scrolling", Object.values(ph).every((x) => x.tab && !x.over.length && x.page === 0), ph);
  check("on a phone the line is inside the screen", ph.Line.wide !== null && ph.Line.wide <= 390, ph.Line);
  const shot = await s.send("Page.captureScreenshot", { format: "png" });
  (await import("node:fs")).writeFileSync(process.env.SHOT || "build/melody-phone.png", Buffer.from(shot.data, "base64"));
  await s.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false }); await sleep(1200);
  await ev(`fsListen.select(${JSON.stringify(id)}), 0`); await sleep(900);
  await ev("document.querySelector('#ls-card #f-rhythm').click(), 0"); await sleep(1500);
  const shot2 = await s.send("Page.captureScreenshot", { format: "png" });
  (await import("node:fs")).writeFileSync(process.env.SHOT2 || "build/melody-desk.png", Buffer.from(shot2.data, "base64"));
} finally { ch.kill(); }
process.exit(failed ? 1 : 0);
