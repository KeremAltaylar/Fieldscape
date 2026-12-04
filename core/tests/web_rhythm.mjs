/* seq 2 Part 2 Task 6: the Rhythm panel (design/seq/rhythm-mock.html, Kerem approved 2026-12-04) - a draft Rhythm point with four
   page-made WAV hits: A-2 on the old point, every new control writes its key (the model's tables) and leaves it at its default,
   disabled controls, the card's pattern | effects toggle, the strip's density, the live step and mutations from the core, the
   fit at 1440x900, 1024x700 and tabbed. Nothing is published; no Supabase recording is read.
     node tools/serve.mjs 8765    (repo root, in another shell)
     node core/tests/web_rhythm.mjs */
import { spawn } from "node:child_process";
import { mkdtempSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { targets, session } from "../../tools/cdp.mjs";

const URL = process.env.FS_URL || "http://localhost:8765/";
const ch = spawn("C:/Program Files/Google/Chrome/Application/chrome.exe",
  ["--headless=new", "--remote-debugging-port=9269", "--autoplay-policy=no-user-gesture-required", "--user-data-dir=" + mkdtempSync(join(tmpdir(), "fs-rhythm-")), "about:blank"]);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (name, ok, got) => { console.log((ok ? "PASS " : "FAIL ") + name + (ok ? "" : "  (got " + JSON.stringify(got) + ")")); if (!ok) failed++; };
/* 0.4 s of a decaying tone at hz, as a WAV file built in the page */
const WAV = `(function(name, hz){ var sr = 22050, n = Math.round(sr * 0.4), b = new ArrayBuffer(44 + n * 2), v = new DataView(b);
  function s(o, t) { for (var i = 0; i < t.length; i++) v.setUint8(o + i, t.charCodeAt(i)); }
  s(0, "RIFF"); v.setUint32(4, 36 + n * 2, true); s(8, "WAVEfmt "); v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true);
  v.setUint32(24, sr, true); v.setUint32(28, sr * 2, true); v.setUint16(32, 2, true); v.setUint16(34, 16, true); s(36, "data"); v.setUint32(40, n * 2, true);
  for (var i = 0; i < n; i++) v.setInt16(44 + i * 2, Math.sin(2 * Math.PI * hz * i / sr) * Math.exp(-i / sr * 12) * 14000, true);
  return new File([b], name, { type: "audio/wav" }); })`;
/* today's card (seq-2 33e57cb, 1440x900, four hits attached, steps 64): 367 px, measured in this test's RED run */
const CARD_TODAY = 367;
try {
  let t; for (let i = 0; i < 50 && !t; i++) { try { t = (await targets(9269))[0]; } catch { await sleep(200); } }
  const s = session(t); await s.ready;
  await s.send("Runtime.enable"); await s.send("Page.enable");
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
  const P = [29.11, 41.07];
  const id = await place(P[0], P[1]);
  await ev("document.querySelector(\".recmode [data-amode='hits']\").click(), 0"); await sleep(600);
  const HZ = { low: 110, mid: 330, high: 880, free: 550 };
  for (const slot of ["low", "mid", "high", "free"]) {
    await ev(`[].filter.call(document.querySelectorAll('#hitgrid .hitrow'), function (r) { return r.querySelector('span').textContent === ${JSON.stringify(slot)}; })[0].querySelector('button').click(), 0`);
    await ev(`(function(){ var dt = new DataTransfer(); dt.items.add(${WAV}(${JSON.stringify(slot + ".wav")}, ${HZ[slot]})); var inp = document.getElementById("hit-file"); inp.files = dt.files; inp.dispatchEvent(new Event("change")); })()`);
    await sleep(1200);
  }
  const R = async () => JSON.parse(await ev(`JSON.stringify(__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].properties.rhythm || {})`));
  const SLOTS = JSON.parse(await ev("JSON.stringify(FsSeqModel.HIT_SLOTS)")), GROOVES = JSON.parse(await ev("JSON.stringify(FsSeqModel.GROOVES)"));
  /* the new keys: rhythmDefaults' (voices.*.len/ratchet/rN, groove, accent, mutate, build) and the form */
  const newKeys = (r) => { const k = []; if ("form" in r) k.push("form"); ["groove", "accent", "mutate", "build"].forEach((q) => { if (q in r) k.push(q); });
    SLOTS.forEach((sl) => ["len", "ratchet", "rN"].forEach((q) => { if (r.voices && r.voices[sl] && q in r.voices[sl]) k.push(sl + "." + q); })); return k; };
  check("four hits attached", await ev(`(function(){ var f = __fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0]; return f.properties.audio_mode === "hits" && ["low", "mid", "high", "rand"].every(function (k) { return !!f.properties.hits[k]; }); })()`), null);

  const open = async () => { await ev(`fsListen.select(${JSON.stringify(id)}), 0`); await sleep(700); await ev("document.querySelector('#ls-card #f-rhythm').click(), 0"); await sleep(1200); };
  const close = async () => { await ev("document.querySelector('#rp-close').click(), 0"); await sleep(300); };
  const click = (sel, i = 0) => ev(`(function(){ var e = document.querySelectorAll(${JSON.stringify(sel)})[${i}]; if (!e || e.disabled) return false; e.click(); return true; })()`);
  const byText = (sel, t) => ev(`(function(){ var e = [].filter.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent.trim() === ${JSON.stringify(t)}; })[0]; if (!e) return false; e.click(); return true; })()`);
  /* a range or select by its selector: false when missing or disabled (a disabled control never writes) */
  const put = (sel, v) => ev(`(function(){ var i = document.querySelector(${JSON.stringify(sel)}); if (!i || i.disabled) return false; i.value = ${JSON.stringify(String(v))};
    i.dispatchEvent(new Event(i.tagName === 'SELECT' ? 'change' : 'input', { bubbles: true })); return true; })()`);
  const card = (sl) => `#rp-body .hitcard[data-slot=${sl}]`;
  const cardH = (sl) => ev(`(function(){ var c = document.querySelector(${JSON.stringify(card(sl))}) || document.querySelector('#rp-body .rpat[data-slot=${sl}]').closest('.hitcard');   /* today's card: its slot on the drawing */
    return Math.round(c.getBoundingClientRect().height * 10) / 10; })()`);

  /* A-2: open, the card's height today; Generate a pattern, Randomize effects - nothing new */
  await open();
  const r0 = await R();
  check("A-2: opening the panel wrote no form and no new key", newKeys(r0).length === 0 && !!(await ev("document.querySelector('#rp-body .seq-strip')")), newKeys(r0));
  const h0 = await cardH("low");
  console.log("card height (pattern), 1440x900:", h0, "today:", CARD_TODAY);
  await byText("#rp-body button", "Generate a pattern"); await sleep(400);
  await byText("#rp-body button", "Randomize effects"); await sleep(400);
  const r1 = await R();
  check("A-2: Generate a pattern and Randomize effects write no form and no new key", newKeys(r1).length === 0, newKeys(r1));

  /* the card: pattern | effects, one height (C-8: a toggle, not a scrollbar) */
  const hasToggle = await click(card("low") + " .hithead .seq-seg button", 1); await sleep(500);
  const h1 = await cardH("low");
  const fxShown = await ev(`!!document.querySelector(${JSON.stringify(card("low") + " input[data-k=crush]")}) && !document.querySelector(${JSON.stringify(card("low") + " input[data-k=ratchet]")})`);
  await click(card("low") + " .hithead .seq-seg button", 0); await sleep(500);
  const h2 = await cardH("low");
  const patShown = await ev(`!!document.querySelector(${JSON.stringify(card("low") + " input[data-k=ratchet]")}) && !document.querySelector(${JSON.stringify(card("low") + " input[data-k=crush]")})`);
  console.log("card heights: pattern", h0, "effects", h1, "pattern again", h2);
  check("the card's toggle shows its effects, then its pattern", hasToggle && fxShown && patShown, [hasToggle, fxShown, patShown]);
  /* the mock (six rows either way) is shorter than today's nine-row card - it is what gives the strip its height at 1024x700 - so
     "today's height" is held as: one height both ways (within 2 px), never taller than today's */
  check("the card is one height both ways (within 2 px) and no taller than today's", Math.abs(h1 - h0) <= 2 && Math.abs(h2 - h0) <= 2 && Math.max(h0, h1, h2) <= CARD_TODAY + 2, [h0, h1, h2, CARD_TODAY]);
  check("A-2: the toggle writes nothing", newKeys(await R()).length === 0, newKeys(await R()));

  /* fix round 1 (I3): the cycle knob keeps the keyboard focus across its re-render - two ArrowDowns step 64 -> 62 */
  const key = async (k, code, vk) => { for (const type of ["keyDown", "keyUp"]) await s.send("Input.dispatchKeyEvent", { type, key: k, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk }); await sleep(300); };
  await ev(`document.querySelector('#rp-body .knob[data-fk="len:low"]').focus(), 0`);
  await key("ArrowDown", "ArrowDown", 40); await key("ArrowDown", "ArrowDown", 40);
  const kb = [((await R()).voices.low || {}).len, await ev("(function(){ var a = document.activeElement; return a && a.classList.contains('knob') ? a.dataset.fk : a ? a.tagName : null; })()")];
  check("keyboard: two ArrowDowns on low's cycle knob step it to 62, the focus stays on its knob", kb[0] === 62 && kb[1] === "len:low", kb);
  await put(card("low") + " input[data-k=len]", 64); await sleep(300);

  /* every new control writes its key, off its default; back at its default the key is gone */
  const vk = (r, sl, k) => r.voices && r.voices[sl] ? r.voices[sl][k] : undefined;
  for (const sl of SLOTS) {
    await put(card(sl) + " input[data-k=len]", 12); await sleep(250);
    let r = await R();
    check(`${sl}: cycle 12 writes voices.${sl}.len 12 (and the form, with a seed)`, vk(r, sl, "len") === 12 && !!r.form && typeof r.form.seed === "number", [vk(r, sl, "len"), r.form]);
    check(`${sl}: repeats disabled while ratchet is 0`, await ev(`[].every.call(document.querySelectorAll(${JSON.stringify(card(sl) + " .hitrn button")}), function (b) { return b.disabled; })`), null);
    check(`${sl}: a disabled repeats button writes nothing`, !(await click(card(sl) + " .hitrn button", 1)) && vk(await R(), sl, "rN") === undefined, vk(await R(), sl, "rN"));
    await put(card(sl) + " input[data-k=ratchet]", 0.3); await sleep(250);
    await click(card(sl) + " .hitrn button", 1); await sleep(400);
    r = await R();
    check(`${sl}: ratchet 30 % and repeats x3 write ratchet 0.3, rN 3`, vk(r, sl, "ratchet") === 0.3 && vk(r, sl, "rN") === 3, [vk(r, sl, "ratchet"), vk(r, sl, "rN")]);
    await click(card(sl) + " .hitrn button", 0); await sleep(400);
    await put(card(sl) + " input[data-k=ratchet]", 0); await sleep(250);
    await put(card(sl) + " input[data-k=len]", 64); await sleep(250);
    r = await R();
    check(`${sl}: back to cycle 64 (the steps), ratchet 0, x2: its keys gone`, vk(r, sl, "len") === undefined && vk(r, sl, "ratchet") === undefined && vk(r, sl, "rN") === undefined, r.voices[sl]);
  }
  check("amount and timing disabled while the groove is straight", await ev("document.querySelector('#rp-body input[data-k=grooveAmt]').disabled && document.querySelector('#rp-body .rhysketch').closest('.pprow').classList.contains('off')"), null);
  for (const g of GROOVES.slice(1)) {
    await put("#rp-body select[data-k=groove]", g); await sleep(300);
    check(`groove ${g} writes groove.t`, ((await R()).groove || {}).t === g, (await R()).groove);
  }
  await put("#rp-body input[data-k=grooveAmt]", 0.6); await sleep(250);
  check("groove amount 60 % writes groove.amt 0.6", ((await R()).groove || {}).amt === 0.6, (await R()).groove);
  await put("#rp-body select[data-k=groove]", "straight"); await sleep(300);
  check("straight again: groove gone, its amount disabled", !("groove" in (await R())) && await ev("document.querySelector('#rp-body input[data-k=grooveAmt]').disabled"), (await R()).groove);
  check("accent pulses, rotate and lift disabled while its cycle is 0", await ev("['accPulses', 'accRot', 'accDb'].every(function (k) { return document.querySelector('#rp-body input[data-k=' + k + ']').disabled; })"), null);
  check("a disabled accent control writes nothing", !(await put("#rp-body input[data-k=accPulses]", 2)) && !("accent" in (await R())), (await R()).accent);
  await put("#rp-body input[data-k=accLen]", 6); await sleep(300);
  await put("#rp-body input[data-k=accPulses]", 2); await sleep(250);
  await put("#rp-body input[data-k=accRot]", 1); await sleep(250);
  await put("#rp-body input[data-k=accDb]", 4); await sleep(300);
  let ra = await R();
  check("accent cycle 6, pulses 2, rotate 1, lift 4 dB write accent {len 6, pulses 2, rot 1, db 4}", JSON.stringify(ra.accent) === JSON.stringify({ len: 6, pulses: 2, rot: 1, db: 4 }), ra.accent);
  check("the accent's cells in its heading: 6, 2 lit", await ev("document.querySelectorAll('#rp-body .rhyacc i').length === 6 && document.querySelectorAll('#rp-body .rhyacc i.on').length === 2"), null);
  await put("#rp-body input[data-k=accLen]", 0); await sleep(300);
  check("accent cycle back to 0 (pulses, rotate, lift still set): the key gone, their rows read 0", !("accent" in (await R())) &&
    await ev("['accPulses', 'accRot', 'accDb'].every(function (k) { return +document.querySelector('#rp-body input[data-k=' + k + ']').value === 0; })"), (await R()).accent);
  await put("#rp-body input[data-k=mutate]", 0.25); await sleep(250);
  await put("#rp-body input[data-k=build]", 1); await sleep(250);
  ra = await R();
  check("mutate 25 % and build 1 bar write mutate 0.25, build 1", ra.mutate === 0.25 && ra.build === 1, [ra.mutate, ra.build]);
  await put("#rp-body input[data-k=mutate]", 0); await put("#rp-body input[data-k=build]", 0); await sleep(300);
  ra = await R();
  check("back to 0: mutate and build gone, no new key left (the form with only its seed goes too)", newKeys(ra).length === 0, newKeys(ra));

  /* the strip's density: a preset, chip B, its density */
  await ev("(function(){ var s = document.querySelector('#rp-body .seq-presets'); var i = [].map.call(s.options, function (o) { return o.textContent; }).indexOf('ABAC'); s.value = s.options[i].value; s.dispatchEvent(new Event('change', { bubbles: true })); return 0; })()"); await sleep(600);
  check("each chip carries its density bar", await ev("document.querySelectorAll('#rp-body .seq-chip:not(.add) .dens').length === 4"), null);
  await click("#rp-body .seq-chip", 1); await sleep(500);
  check("chip B opens its section, density in it", await ev("!!document.querySelector('#rp-body .seq-pop input[data-k=secDensity]')"), null);
  await put("#rp-body .seq-pop input[data-k=secDensity]", 1.6); await sleep(400);
  ra = await R();
  check("the section's density writes sections.B.density 1.6", !!(ra.form && ra.form.sections && ra.form.sections.B && ra.form.sections.B.density === 1.6), ra.form);
  check("the popover says it in pulses per hit", /× 1\.6/.test(await ev("document.querySelector('#rp-body .seq-pop .seq-say').textContent")), await ev("document.querySelector('#rp-body .seq-pop .seq-say').textContent"));
  await s.send("Input.dispatchKeyEvent", { type: "keyDown", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await s.send("Input.dispatchKeyEvent", { type: "keyUp", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await sleep(300);
  check("its chip's bar shows ×1.6 (80 %)", await ev("Math.abs(parseFloat(getComputedStyle(document.querySelectorAll('#rp-body .seq-chip')[1].querySelector('.dens')).getPropertyValue('--d')) - 1.6) < 1e-6"), null);
  /* fix round 1 (I2): reopened, the section shows what was stored; an edit reaches every chip of its letter */
  await click("#rp-body .seq-chip", 1); await sleep(500);
  const re = JSON.parse(await ev("JSON.stringify([+document.querySelector('#rp-body .seq-pop input[data-k=secDensity]').value, document.querySelector('#rp-body .seq-pop .seq-say').textContent])"));
  check("B reopened: its density 1.6, said × 1.6", re[0] === 1.6 && /× 1\.6/.test(re[1]), re);
  await s.send("Input.dispatchKeyEvent", { type: "keyDown", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await s.send("Input.dispatchKeyEvent", { type: "keyUp", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await sleep(300);
  await click("#rp-body .seq-chip", 0); await sleep(500);
  await put("#rp-body .seq-pop input[data-k=secDensity]", 0.6); await sleep(400);
  const aa = JSON.parse(await ev("JSON.stringify([0, 2].map(function (i) { var c = document.querySelectorAll('#rp-body .seq-chip')[i]; return [parseFloat(c.querySelector('.dens').style.getPropertyValue('--d')), /×0.6 ·/.test(c.title)]; }))"));
  check("A at ×0.6: both A chips' bars and titles say so", aa.every((x) => Math.abs(x[0] - 0.6) < 1e-9 && x[1]), aa);
  await s.send("Input.dispatchKeyEvent", { type: "keyDown", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await s.send("Input.dispatchKeyEvent", { type: "keyUp", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await sleep(300);

  /* Generate a form: an arrangement with densities, a fill every 8 and a 1-bar build */
  await byText("#rp-body button", "Generate a form"); await sleep(500);
  ra = await R();
  check("Generate a form writes the form (on, fill 8) and build 1", !!ra.form && ra.form.on === true && ra.form.fill === 8 && ra.build === 1, [ra.form, ra.build]);

  /* sound off: no step lit, no ring (mock 4b) - mutate on, cycle 12 on low */
  await put(card("low") + " input[data-k=len]", 12); await put("#rp-body input[data-k=mutate]", 1); await sleep(500);
  check("sound off: no cell lit, none ringed; the meta line says so", await ev("!document.querySelector('#rp-body .rpat i.now, #rp-body .rpat i.col-now, #rp-body .rpat i.mut') && /sound off/.test(document.querySelector('#rp-body .rhymeta').textContent)"), null);
  check("low's drawing dims its cells past its 12-step cycle", await ev(`document.querySelectorAll(${JSON.stringify(card("low") + " .rpat i.past")}).length === 52`), await ev(`document.querySelectorAll(${JSON.stringify(card("low") + " .rpat i.past")}).length`));

  /* the sound: walked into, the cells follow the core (each hit's own step; mutated cells ringed) */
  await close();
  await ev("document.querySelector(\"#ls-tools [data-mode='select']\").click(), 0"); await sleep(300);
  await ev("fsListen.select(null), 0"); await sleep(300);
  await ev("__fa.walkTo(29.2, 41.2)"); await sleep(300);
  await ev("document.querySelector('#ls-sound').click()"); await sleep(2500);
  const Q = JSON.parse(await ev(`JSON.stringify(__fa.features().filter(function (f) { return f.properties.id === ${JSON.stringify(id)}; })[0].geometry.coordinates)`));
  let best = -120; for (let i = 0; i < 30 && best < -45; i++) { await ev(`__fa.walkTo(${Q[0] + i * 1e-7}, ${Q[1]})`); await sleep(400); best = Math.max(best, await ev("__fa.coreLevel ? __fa.coreLevel() : -120")); }
  check("walked into, the rhythm point sounds", best > -50, best);
  await open();
  const lv = [];
  for (let i = 0; i < 16; i++) {
    await sleep(500);
    lv.push(JSON.parse(await ev(`new Promise(function (ok) { requestAnimationFrame(function () { var h = __fa.coreHits; var out = { hits: h ? [].slice.call(h) : null, lit: [], mut: 0 };
      ['low', 'mid', 'high', 'rand'].forEach(function (sl) { var c = [].slice.call(document.querySelectorAll('#rp-body .hitcard[data-slot=' + sl + '] .rpat i')); out.lit.push(c.findIndex(function (x) { return x.classList.contains('now') || x.classList.contains('col-now'); })); out.mut += c.filter(function (x) { return x.classList.contains('mut'); }).length; });
      ok(JSON.stringify(out)); }); })`)));
  }
  const ok = lv.filter((x) => x.hits);
  console.log("live: samples with core.hits", ok.length, "lit vs core", JSON.stringify(ok.slice(0, 4).map((x) => [x.lit, [0, 1, 2, 3].map((s) => x.hits[s * 4])])));
  check("with sound on, core.hits arrives for the watched point", ok.length >= 12, lv.length);
  check("each card lights its hit's own step (core.hits), low inside its 12", ok.every((x) => [0, 1, 2, 3].every((s) => x.lit[s] === x.hits[s * 4])) && ok.every((x) => x.lit[0] < 12) && new Set(ok.map((x) => x.lit[0])).size > 2, ok.map((x) => x.lit));
  check("mutate 100 %: flipped cells ringed while it plays", ok.some((x) => x.mut > 0), ok.map((x) => x.mut));
  check("A-2: playing wrote nothing more", JSON.stringify(Object.keys(await R()).sort()) === JSON.stringify(Object.keys(ra).concat(["mutate"]).filter((k, i, a) => a.indexOf(k) === i).sort()), Object.keys(await R()));

  /* fit (V-2: not worse than main's 0/0/0 at 1440x900 and scroll 15 / spill 6.7 at 1024x700) and the screenshots */
  const fit = () => ev(`(function(){ var b = document.getElementById('rp-body'), br = b.getBoundingClientRect(), sp = 0, who = '', low = 0;
    [].forEach.call(b.querySelectorAll('*'), function (e) { var r = e.getBoundingClientRect(); if (!r.width && !r.height) return; if (e.closest('[hidden]')) return;
      var o = Math.max(r.right - br.right, r.bottom - br.bottom, br.left - r.left); if (o > sp + 0.5) { sp = o; who = e.className || e.tagName; } low = Math.max(low, r.bottom); });
    return JSON.stringify({ page: document.documentElement.scrollHeight - innerHeight, scroll: b.scrollHeight - b.clientHeight, spill: Math.round(sp * 10) / 10, who: String(who), free: Math.round(br.bottom - low) }); })()`);
  /* every hit's card a different spill: a column or a card overflowing its own box */
  const inner = () => ev(`(function(){ var worst = 0, who = ''; [].forEach.call(document.querySelectorAll('#rp-body .ppcol, #rp-body .hitcard, #rp-body .seq-strip'), function (p) { var pr = p.getBoundingClientRect();
      [].forEach.call(p.querySelectorAll('*'), function (e) { var r = e.getBoundingClientRect(); if (!r.width || e.closest('[hidden]') || e.closest('.seq-pop')) return; var o = Math.max(r.right - pr.right - 0.5, pr.left - r.left - 0.5); if (o > worst) { worst = o; who = (e.className || e.tagName) + ' in ' + p.className; } }); });
    return JSON.stringify({ worst: Math.round(worst * 10) / 10, who: who }); })()`);
  for (const [w, h] of [[1440, 900], [1024, 700]]) {
    await s.send("Emulation.setDeviceMetricsOverride", { width: w, height: h, deviceScaleFactor: 1, mobile: false }); await sleep(900);
    await open(); await sleep(600);
    const a = JSON.parse(await fit()), c = JSON.parse(await inner());
    await click("#rp-body .seq-chip", 1); await sleep(500);
    const b = JSON.parse(await fit());
    console.log("fit " + w + "x" + h, JSON.stringify(a), "inner", JSON.stringify(c), "popover", JSON.stringify(b));
    const lim = w === 1440 ? [0, 0] : [15, 6.7];
    /* fix round 1 (I1): the card one height both ways at this size too */
    const hp = await cardH("low"); await click(card("low") + " .hithead .seq-seg button", 1); await sleep(400);
    const hf = await cardH("low"); await click(card("low") + " .hithead .seq-seg button", 0); await sleep(400);
    console.log("card " + w + "x" + h + ": pattern", hp, "effects", hf);
    check(`card ${w}x${h}: one height both ways (within 2 px), no taller than today's`, Math.abs(hp - hf) <= 2 && Math.max(hp, hf) <= CARD_TODAY + 2, [hp, hf]);
    check(`fit ${w}x${h}: page 0, #rp-body scroll <= ${lim[0]}, spill <= ${lim[1]} (popover open too); nothing spills a column, card or the strip`,
      a.page === 0 && a.scroll <= lim[0] && a.spill <= lim[1] && b.page === 0 && b.scroll <= lim[0] && b.spill <= lim[1] && c.worst === 0, [a, b, c]);
    await s.send("Input.dispatchKeyEvent", { type: "keyDown", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await s.send("Input.dispatchKeyEvent", { type: "keyUp", key: "Escape", code: "Escape", windowsVirtualKeyCode: 27 }); await sleep(300);
    writeFileSync(w === 1440 ? "build/32-rhythm-form.png" : "build/32-rhythm-form-1024.png", Buffer.from((await s.send("Page.captureScreenshot", { format: "png" })).data, "base64"));
    if (w === 1440) {
      await click(card("low") + " .hithead .seq-seg button", 1); await sleep(400);
      writeFileSync("build/32-rhythm-effects.png", Buffer.from((await s.send("Page.captureScreenshot", { format: "png" })).data, "base64"));
      await click(card("low") + " .hithead .seq-seg button", 0); await sleep(400);
    }
  }
  /* contrast (C-7): every enabled text in the strip, the Phrase and Generate columns and the cards */
  const con = JSON.parse(await ev(`(function(){ var cv = document.createElement('canvas'); cv.width = cv.height = 1; var x = cv.getContext('2d', { willReadFrequently: true });
    function rgb(c) { x.clearRect(0, 0, 1, 1); x.fillStyle = '#000'; x.fillStyle = c; x.fillRect(0, 0, 1, 1); var d = x.getImageData(0, 0, 1, 1).data; return [d[0], d[1], d[2], d[3] / 255]; }
    function lum(c) { return c.slice(0, 3).map(function (v) { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }).reduce(function (s, v, i) { return s + v * [0.2126, 0.7152, 0.0722][i]; }, 0); }
    function under(e) { var st = []; for (; e; e = e.parentElement) { var c = rgb(getComputedStyle(e).backgroundColor); if (c[3] > 0) { st.push(c); if (c[3] >= 1) break; } } var o = [16, 20, 18];
      for (var i = st.length - 1; i >= 0; i--) { var a = st[i][3]; o = [0, 1, 2].map(function (k) { return st[i][k] * a + o[k] * (1 - a); }); } return o; }
    var worst = 99, who = '';
    [].forEach.call(document.querySelectorAll('#rp-body .seq-strip *, #rp-body .ppcol *, #rp-body .hitcard *, #rp-body .pphead *'), function (e) {
      if (![].some.call(e.childNodes, function (n) { return n.nodeType === 3 && n.textContent.trim(); })) return;
      if (e.closest(':disabled, [aria-disabled=true], .off')) return;
      var cs = getComputedStyle(e), fg = rgb(cs.color), bg = under(e), op = 1; for (var q = e; q; q = q.parentElement) op *= +getComputedStyle(q).opacity;
      fg = [0, 1, 2].map(function (k) { return fg[k] * fg[3] * op + bg[k] * (1 - fg[3] * op); });
      var L1 = lum(fg), L2 = lum(bg), r = (Math.max(L1, L2) + 0.05) / (Math.min(L1, L2) + 0.05); if (r < worst) { worst = r; who = (e.className || e.tagName) + ' "' + e.textContent.trim().slice(0, 20) + '"'; } });
    return JSON.stringify({ worst: Math.round(worst * 100) / 100, who: who }); })()`));
  console.log("contrast", JSON.stringify(con));
  check("contrast: enabled text >= 4.5:1", con.worst >= 4.5, con);
  await close();
  /* tabbed (900x700): the new controls stay desk-only; the drawing still dims past low's cycle; each tab fits */
  for (const [w, h, mob] of [[900, 700, false], [390, 844, true]]) {
    await s.send("Emulation.setDeviceMetricsOverride", { width: w, height: h, deviceScaleFactor: mob ? 2 : 1, mobile: mob }); await sleep(1200);
    await open();
    const tb = JSON.parse(await ev(`(function(){ var out = { tabs: [], newCtl: document.querySelectorAll('#rp-body [data-k=len], #rp-body [data-k=ratchet], #rp-body [data-k=groove], #rp-body [data-k=accLen], #rp-body [data-k=mutate], #rp-body .seq-strip').length };
      [].forEach.call(document.querySelectorAll('#rp-body .pptabs button'), function (b) { b.click();
        var over = [].map.call(document.querySelectorAll('#rp-body *'), function (e) { return e.scrollHeight - e.clientHeight > 1 && getComputedStyle(e).overflowY !== 'visible' ? (e.className || e.tagName) + ':' + (e.scrollHeight - e.clientHeight) : null; }).filter(Boolean);
        out.tabs.push({ t: b.textContent, over: over, page: document.documentElement.scrollHeight - innerHeight }); });
      var low = [].filter.call(document.querySelectorAll('#rp-body .pptabs button'), function (b) { return b.textContent === 'low'; })[0]; if (low) low.click();
      out.past = document.querySelectorAll('#rp-body .hitcard[data-slot=low] .rpat i.past').length; return JSON.stringify(out); })()`));
    console.log("tabbed " + w + "x" + h, JSON.stringify(tb));
    check(`tabbed ${w}x${h}: no new control, low's drawing dims past its cycle, every tab fits`, tb.newCtl === 0 && tb.past === 52 && tb.tabs.length === 6 && tb.tabs.every((x) => !x.over.length && x.page === 0), tb);
    if (!mob) writeFileSync("build/32-rhythm-tabbed.png", Buffer.from((await s.send("Page.captureScreenshot", { format: "png" })).data, "base64"));
    await close();
  }
} finally { ch.kill(); }
console.log(failed ? failed + " FAILED" : "all passed");
process.exit(failed ? 1 : 0);
