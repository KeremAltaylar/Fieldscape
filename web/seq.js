/* The sequencer form's page side (docs/superpowers/specs/2026-12-01-sequencer-form-design.md section E;
   design/seq/melody-mock.html, Kerem approved 2026-12-01): the form strip a sound panel shows between its recording and its
   columns, the step pager, and the small parts both use (a segmented toggle, a stepper, one popover at a time).
   Nothing is stored here: o.get() reads the point's rhythm.form and o.set(fn) hands a mutation to the panel, which makes the
   form (FsSeqModel.ensureForm) and stores it through FsSeqModel.clean (A-2). Tokens only (web/seq.css). */
(function () {
  var M = window.FsSeqModel, LET = "ABCFX", t0 = performance.now();   /* the preview clock: one for the page */

  function el(tag, cls, text) { var e = document.createElement(tag); if (cls) { e.className = cls; } if (text !== undefined) { e.textContent = text; } return e; }
  function btn(cls, text, label) { var b = el("button", cls, text); b.type = "button"; if (label) { b.setAttribute("aria-label", label); } return b; }

  /* a segmented toggle (C-8): items [value, label]; the one equal to cur pressed; o.dis(value) disables one; o.fk names its
     buttons so a panel re-render gives the focus back */
  function seg(items, cur, pick, o) {
    o = o || {};
    var g = el("div", "seq-seg" + (o.cls ? " " + o.cls : ""));
    g.setAttribute("role", "group"); if (o.label) { g.setAttribute("aria-label", o.label); }
    g.style.setProperty("--n", o.n || items.length);
    items.forEach(function (it) {
      var b = btn("", it[1]);
      b.setAttribute("aria-pressed", String(it[0] === cur));
      if (o.dis && o.dis(it[0])) { b.disabled = true; }
      if (o.fk) { b.dataset.fk = o.fk + ":" + it[0]; }
      b.addEventListener("click", function () { if (it[0] === cur && !o.toggle) { return; } pick(it[0]); });   /* the current one again: nothing to write (A-2) */
      g.appendChild(b);
    });
    return g;
  }
  /* − n +, n typed or stepped, clamped to lo..hi */
  function stepper(v, lo, hi, set, o) {
    o = o || {};
    var w = el("span", "seq-step" + (o.off ? " no" : "")), dn = btn("", "−", "less " + o.label), n = el("input"), up = btn("", "+", "more " + o.label);
    n.type = "number"; n.min = lo; n.max = hi; n.value = o.off ? "" : v; n.placeholder = "·"; n.setAttribute("aria-label", o.label);
    dn.disabled = !!o.off || v <= lo; up.disabled = !!o.off || v >= hi; n.disabled = !!o.off;
    if (o.fk) { dn.dataset.fk = o.fk + ":dn"; up.dataset.fk = o.fk + ":up"; n.dataset.fk = o.fk + ":n"; }
    dn.addEventListener("click", function () { set(v - 1); });
    up.addEventListener("click", function () { set(v + 1); });
    var put = function () { var x = Math.round(+n.value); if (n.value !== "" && isFinite(x) && x !== v) { set(Math.max(lo, Math.min(hi, x))); } };
    n.addEventListener("change", put);
    n.addEventListener("keydown", function (e) { if (e.key === "Enter") { e.preventDefault(); put(); } });
    w.appendChild(dn); w.appendChild(n); w.appendChild(up);
    return w;
  }
  /* the steps shown: 1-16 · 17-32 · 33-48 · 49-64, only the pages inside len enabled (C-8: a toggle, not a scroll) */
  function pager(len, page, onPage) {
    return seg([0, 1, 2, 3].map(function (i) { return [i, (i * 16 + 1) + "–" + (i * 16 + 16)]; }), page, onPage,
      { cls: "seq-pages", label: "steps shown", fk: "page", dis: function (i) { return i * 16 >= len; } });
  }

  /* one popover at a time, inside host (position: relative), under its anchor or over it when there is no room in #rp-body;
     closed by Escape (the anchor gets the focus back) or a press outside it. onClose: closed by the person, not by a re-render */
  var pop = null;
  function closePop(refocus) {
    if (!pop) { return; }
    var p = pop; pop = null; p.el.remove();
    if (p.onClose) { p.onClose(); }
    if (refocus && p.anchor.isConnected) { p.anchor.focus(); }
  }
  function openPop(anchor, host, build, onClose, cls) {
    if (pop) { pop.el.remove(); pop = null; }
    var p = el("div", "seq-pop" + (cls ? " " + cls : "")); p.setAttribute("role", "dialog");
    build(p); host.appendChild(p);
    var h = p.querySelector("h4"); p.setAttribute("aria-label", h ? h.textContent : "options");
    place(p, anchor, host);
    pop = { el: p, anchor: anchor, onClose: onClose };
    /* the focus goes into it (its first choice made, else its first control); Escape gives it back to the anchor */
    var to = p.querySelector('button[aria-pressed="true"]:not(:disabled)') || p.querySelector("button:not(:disabled), select, input:not(:disabled)");
    if (to) { to.focus(); }
    p.addEventListener("keydown", function (e) { e.stopPropagation(); });   /* the page's keys (Delete removes the point) are not the popover's */
    return p;
  }
  function place(p, anchor, host) {
    var hb = host.getBoundingClientRect(), a = anchor.getBoundingClientRect(), box = (host.closest("#rp-body") || document.body).getBoundingClientRect();
    var pw = p.offsetWidth, ph = p.offsetHeight, mid = a.left + a.width / 2;
    var left = Math.max(box.left + 8, Math.min(box.right - pw - 8, mid - pw / 2)), top = a.bottom + 8;
    if (top + ph > box.bottom - 8) { top = a.top - ph - 8; p.classList.add("up"); }   /* no room under it: it opens upward */
    p.style.left = (left - hb.left) + "px"; p.style.top = (top - hb.top) + "px";
    p.style.setProperty("--tip", (mid - left) + "px");
  }
  function live() { if (pop && !pop.el.isConnected) { pop = null; } return pop; }   /* a panel rebuilt or closed under it: gone */
  document.addEventListener("pointerdown", function (e) {
    if (live() && !pop.el.contains(e.target) && !pop.anchor.contains(e.target)) { closePop(false); }
  }, true);
  /* Escape closes it and gives its anchor the focus back, wherever the focus is; the page's Escape (deselect) does not run */
  document.addEventListener("keydown", function (e) {
    if (e.key === "Escape" && live()) { e.stopImmediatePropagation(); e.preventDefault(); closePop(true); }
  }, true);

  var OP_SAY = { repeat: "as written", seq: "moved by chord steps", invert: "upside down", retro: "backwards", augment: "at half speed",
    diminish: "at double speed", fragment: "its first steps only", rotate: "turned by steps" };
  function dens(d) { return String(+d.toFixed(2)); }   /* 1.3, not 1.30 */
  function opName(op, arg) {
    return op === "seq" || op === "rotate" ? op + " " + (arg > 0 ? "+" : arg < 0 ? "−" : "") + Math.abs(arg) : op === "fragment" ? op + " " + arg : op;
  }
  function opDefault(op) { return op === "seq" || op === "rotate" ? 1 : op === "fragment" ? 4 : 0; }
  function opRange(op) { var o = M.OPS.filter(function (x) { return x.id === op; })[0]; return o && o.max > o.min ? [o.min, o.max] : null; }
  var DEV_OPS = M.OPS.filter(function (o) { return o.id !== "cadence"; });   /* the cadence is a phrase rule, not a motion */

  /* The form strip. o: { kind: "melody"|"rhythm"|"grains", get, set(fn(form), quiet), live() -> [order index, bar in section,
     pass, step] | null, sound() -> bool, tempo() -> bpm, state: {} kept by the panel across its re-renders, offText,
     pulses() -> [[hit name, pulses, its cycle]] (rhythm: what a section's density makes of them) }.
     Returns { el, tick (the playhead; call it every frame), reopen (the section open before a re-render) }. */
  function formStrip(container, o) {
    var st = o.state || {}, form = o.get(), c = M.formOf(form), on = c.on;
    var root = el("div", "seq-strip"), chips = [], track = null, head = null, prev = null, last = null, lastT = 0, shown = null, anim = null;   /* shown: the position last drawn */
    var pw = btn("seq-power", "Form"); pw.dataset.fk = "form-power";
    pw.setAttribute("aria-pressed", String(on));
    pw.title = on ? "Form: the sections play in order. Off: one section, endless" : "Form off: one section, endless. On: the sections play in order";
    pw.addEventListener("click", function () { o.set(function (f) { f.on = !on; }); });
    root.appendChild(pw);
    var toks = M.parseOrder(form && form.order).slice(0, c.n);
    function chipTitle(before, name, sec) {
      return (before ? "Fill: plays the section before it" : name + ": " + sec.bars + " bars") + (o.kind === "rhythm" ? " · density ×" + dens(sec.density) : "") + " · Enter opens · Delete removes";
    }
    if (!on) {
      root.appendChild(el("div", "seq-offmsg", o.offText || "Form off — one section, endless"));
    } else {
      track = el("div", "seq-track"); track.setAttribute("role", "group"); track.setAttribute("aria-label", "The form: " + c.bars + " bars");
      var setOrder = function (t) { o.set(function (f) { f.order = M.fmtOrder(t.length ? t : ["A"]); }); };
      toks.forEach(function (t, i) {
        var s = LET.indexOf(t[0]), sec = c.sec[s], name = t[0] + (t.length > 1 ? "′" : ""), before = s === 3 && sec.pat === M.PAT_PREV;
        var b = btn("seq-chip" + (s === 3 ? " f" : s === 4 ? " x" : "") + (o.kind === "rhythm" ? " dn" : ""));
        b.dataset.i = i; b.dataset.fk = "chip:" + i; b.style.setProperty("--bars", sec.bars);
        b.setAttribute("aria-label", name + ", " + sec.bars + (sec.bars === 1 ? " bar" : " bars") + (before ? ", plays the section before it" : ""));
        b.title = chipTitle(before, name, sec);
        var l = el("span", "l"); l.appendChild(el("b", "", name)); l.appendChild(el("em", "", before ? "↺ before" : String(sec.bars)));
        var ticks = el("span", "bars"); for (var k = 0; k < sec.bars; k++) { ticks.appendChild(el("i")); }
        b.appendChild(l); b.appendChild(ticks);
        if (o.kind === "rhythm") { var dn = el("span", "dens"); dn.style.setProperty("--d", sec.density); b.appendChild(dn); }   /* its density: full = x2, the notch x1 */
        b.addEventListener("click", function () {
          if (pop && pop.anchor === b) { closePop(false); return; }
          st.open = i; secPop(b, i);
        });
        b.addEventListener("keydown", function (e) {
          var all = [].slice.call(track.querySelectorAll(".seq-chip")), at = all.indexOf(b);
          if (e.key === "ArrowRight" || e.key === "ArrowLeft") { e.preventDefault(); var n = all[at + (e.key === "ArrowRight" ? 1 : -1)]; if (n) { n.focus(); } }
          else if (e.key === "Delete" || e.key === "Backspace") { e.preventDefault(); e.stopPropagation(); setOrder(toks.filter(function (x, j) { return j !== i; })); }
        });
        chips.push(b); track.appendChild(b);
      });
      if (toks.length < M.LIMITS.order) {
        var add = btn("seq-chip add", "+", "Add a section at the end"); add.dataset.fk = "chip:add"; add.title = "Add a section at the end";
        add.addEventListener("click", function () { setOrder(toks.concat(["A"])); });
        add.addEventListener("keydown", function (e) { if (e.key === "ArrowLeft" && chips.length) { e.preventDefault(); chips[chips.length - 1].focus(); } });
        track.appendChild(add);
      }
      head = el("span", "seq-head"); track.appendChild(head);
      if (window.ResizeObserver) { new ResizeObserver(function () { shown = null; }).observe(track); }   /* seq 1b review: a resize re-reads the chips */
      root.appendChild(track);
      prev = el("span", "seq-preview"); prev.hidden = true; root.appendChild(prev);
    }
    /* presets, fill, vary */
    var ps = el("select", "seq-presets"); ps.setAttribute("aria-label", "Load an arrangement"); ps.title = "Load an arrangement"; ps.dataset.fk = "presets";
    var p0 = el("option", "", "presets"); p0.value = ""; p0.disabled = p0.selected = true; ps.appendChild(p0);
    M.PRESETS.forEach(function (p, i) { var op = el("option", "", p.label); op.value = String(i); ps.appendChild(op); });
    ps.addEventListener("change", function () { var p = M.PRESETS[+ps.value]; if (p) { o.set(function (f) { f.order = p.order; f.on = true; }); } });
    root.appendChild(ps);
    var fl = el("span", "seq-ctl"); fl.title = "The last bar of every 4 or 8 is a fill"; fl.appendChild(el("span", "", "fill"));
    fl.appendChild(seg([[0, "off"], [4, "4"], [8, "8"]], c.fill, function (v) { o.set(function (f) { f.fill = v; }); }, { cls: "seq-fill", label: "fill", fk: "fill" }));
    root.appendChild(fl);
    var vr = el("label", "pprow seq-vary" + (on ? "" : " off")); vr.title = on ? "How far a prime (A′) moves from its section" : "Vary moves the primes: the form is off";
    var vi = el("input"), vv = el("i", "", Math.round(c.vary * 100) + " %");
    vi.type = "range"; vi.min = 0; vi.max = 1; vi.step = 0.05; vi.value = c.vary; vi.dataset.def = 0.5; vi.dataset.k = "formvary"; vi.disabled = !on;
    if (!on) { vr.setAttribute("aria-disabled", "true"); }
    vi.addEventListener("input", function () { var v = +vi.value; vv.textContent = Math.round(v * 100) + " %"; o.set(function (f) { f.vary = v; }, true); });
    vr.appendChild(el("span", "", "vary")); vr.appendChild(vi); vr.appendChild(vv);
    root.appendChild(vr);
    container.appendChild(root);

    function sect(f, L) {
      if (!f.sections || typeof f.sections !== "object" || Array.isArray(f.sections)) { f.sections = {}; }
      if (!f.sections[L] || typeof f.sections[L] !== "object") { f.sections[L] = {}; }
      return f.sections[L];
    }
    function secPop(anchor, i) {
      c.sec[LET.indexOf(toks[i][0])] = M.formOf(o.get()).sec[LET.indexOf(toks[i][0])];   /* fix round 1: as stored now (a quiet density write rebuilds nothing) */
      var t = toks[i], s = LET.indexOf(t[0]), L = t[0], sec = c.sec[s], prime = t.length > 1, name = L + (prime ? "′" : ""), start = 0;
      for (var j = 0; j < i; j++) { start += c.sec[LET.indexOf(toks[j][0])].bars; }
      openPop(anchor, root, function (p) {
        var row = function (label, node) { var d = el("div", "seq-pl"); d.appendChild(el("span", "", label)); d.appendChild(node); p.appendChild(d); };
        p.appendChild(el("h4", "", "Section " + name + " · bar " + (start + 1) + (sec.bars > 1 ? "–" + (start + sec.bars) : "")));
        var here = el("div", "seq-duo");
        here.appendChild(seg(LET.split("").map(function (x) { return [x, x]; }), L, function (x) {
          var nt = toks.slice(); nt[i] = x + (prime && LET.indexOf(x) < 3 ? "'" : ""); o.set(function (f) { f.order = M.fmtOrder(nt); });
        }, { label: "here plays", fk: "sec-let" }));
        here.appendChild(seg([[true, "′"]], prime, function () {
          var nt = toks.slice(); nt[i] = L + (prime ? "" : "'"); o.set(function (f) { f.order = M.fmtOrder(nt); });
        }, { cls: "seq-prime", label: "prime", fk: "sec-prime", toggle: true, dis: function () { return s > 2; } }));
        row("here plays", here);
        row("bars", stepper(sec.bars, 1, 16, function (v) { o.set(function (f) { sect(f, L).bars = v; }); }, { label: "bars", fk: "sec-bars" }));
        if (o.kind === "melody") {
          var pats = (s === 3 ? [[M.PAT_PREV, "↺ before"]] : []).concat([[-1, "rest"], [0, "A"], [1, "B"], [2, "C"]]);
          row("pattern", seg(pats, sec.pat, function (v) {
            o.set(function (f) { var q = sect(f, L); if (v === M.PAT_PREV) { delete q.pat; } else { q.pat = v; } });   /* the section before: the key absent */
          }, { label: "pattern", fk: "sec-pat" }));
          if (s < 3) {
            var dv = el("div", "seq-duo"), sel = el("select", "seq-dev"), cur = sec.devAuto ? "auto" : M.OPS[sec.devOp].id;
            sel.setAttribute("aria-label", L + "′ moves"); sel.dataset.fk = "sec-dev";
            ["auto"].concat(DEV_OPS.map(function (x) { return x.id; })).forEach(function (id) { var op = el("option", "", id === "auto" ? "auto" : M.OPS.filter(function (x) { return x.id === id; })[0].label); op.value = id; sel.appendChild(op); });
            sel.value = cur;
            sel.addEventListener("change", function () { var v = sel.value; o.set(function (f) { sect(f, L).dev = v === "auto" ? "auto" : [v, opDefault(v)]; }); });
            var rg = sec.devAuto ? null : opRange(cur);
            dv.appendChild(sel);
            dv.appendChild(stepper(sec.devArg, rg ? rg[0] : 0, rg ? rg[1] : 0, function (v) { o.set(function (f) { sect(f, L).dev = [cur, v]; }); }, { label: "by", off: !rg, fk: "sec-arg" }));
            row(L + "′ moves", dv);
          }
        }
        var say = el("p", "seq-say");
        if (o.kind === "rhythm") {   /* the section's density, said in pulses per hit */
          var dk = el("span", "seq-kv"), di = el("input"), dvv = el("i", "", "×" + sec.density.toFixed(2));
          di.type = "range"; di.min = 0; di.max = 2; di.step = 0.05; di.value = sec.density; di.dataset.k = "secDensity"; di.dataset.fk = "sec-dens";
          di.dataset.def = M.SECTIONS[s].density; di.setAttribute("aria-label", "density");
          var sayD = function (d) {
            var ps = o.pulses ? o.pulses() : [];
            say.textContent = "Every " + name + " plays each hit's pulses × " + dens(d) + (ps.length ? ", rounded: " + ps.map(function (x) {
              return x[0] + " " + x[1] + " → " + Math.max(0, Math.min(x[2] || 64, Math.round(x[1] * d))); }).join(", ") : "") + ".";
          };
          di.addEventListener("input", function () {
            var d = +di.value; dvv.textContent = "×" + d.toFixed(2); sayD(d); sec.density = d;
            chips.forEach(function (ch, j) {   /* every chip of this letter: its bar and its title */
              if (toks[j][0] !== L) { return; }
              ch.querySelector(".dens").style.setProperty("--d", d);
              ch.title = chipTitle(LET.indexOf(L) === 3 && sec.pat === M.PAT_PREV, toks[j][0] + (toks[j].length > 1 ? "′" : ""), sec);
            });
            o.set(function (f) { sect(f, L).density = d; }, true);
          });
          dk.appendChild(di); dk.appendChild(dvv); row("density", dk); p.appendChild(say); sayD(sec.density);
        } else {
          say.textContent = s < 3 ? "Every " + L + " plays these. A " + L + "′ is " + L + " moved by this: auto picks sequence, invert, retrograde or rotate from the seed."
            : s === 3 ? "A fill: it plays the section before it, unless a pattern is set here." : "A break: it rests, unless a pattern is set here.";
          p.appendChild(say);
        }
        var rm = btn("seq-rest", "Remove from the form"); rm.disabled = toks.length < 2; rm.dataset.fk = "sec-rm";
        rm.addEventListener("click", function () { st.open = -1; setOrder(toks.filter(function (x, j) { return j !== i; })); });
        p.appendChild(rm);
      }, function () { st.open = -1; }, "seq-secpop");
    }

    function tick() {
      if (!track || !root.isConnected) { return; }
      var now = performance.now(), lv = o.live ? o.live() : null, barMs = 240000 / ((o.tempo && o.tempo()) || 72), idx, barIn, frac;
      if (lv) {
        if (!last || last[0] !== lv[0] || last[1] !== lv[1]) { last = [lv[0], lv[1]]; lastT = now; }
        idx = lv[0]; barIn = lv[1]; frac = Math.min(0.95, (now - lastT) / barMs);
      } else {
        var b = (now - t0) / barMs, p = M.formAt(form, Math.floor(b));
        idx = p.idx; barIn = p.bar_in; frac = b - Math.floor(b); last = null;
      }
      /* seq 1b (Kerem heard clicks on a 2017 MacBook Air, Safari): the DOM is touched only when the bar or the clock changes -
         every frame did a querySelectorAll per chip and moved the head by `left` (a layout a frame). The head glides through
         its bar as a Web Animation of transform, which the compositor runs. */
      var key = idx + ":" + barIn + ":" + !lv + ":" + !!(o.sound && o.sound()) + ":" + barMs;   /* a tempo change re-times the glide */
      if (key === shown) { return; }
      shown = key;
      var ch = chips[idx], n = ch ? +ch.style.getPropertyValue("--bars") || 1 : 1, x0 = ch ? ch.offsetLeft + 6 : 0, w = ch ? ch.offsetWidth - 12 : 0;   /* read before any write */
      chips.forEach(function (c, i) {
        if (c.classList.contains("play") !== (i === idx)) { c.classList.toggle("play", i === idx); }
        [].forEach.call(c.querySelectorAll(".bars i"), function (t, k) {
          var cl = i < idx || (i === idx && k < barIn) ? "done" : i === idx && k === barIn ? "now" : "";
          if (t.className !== cl) { t.className = cl; }
        });
      });
      if (ch) {
        var at = function (q) { return "translateX(" + (x0 + w * Math.min(1, q / n)) + "px)"; };
        if (anim) { anim.cancel(); }
        head.style.transform = at(barIn + frac);
        var still = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;   /* reduced motion: the head steps bar by bar */
        if (head.animate && !still) {
          anim = head.animate([{ transform: at(barIn + frac) }, { transform: at(lv ? barIn + 0.95 : barIn + 1) }], { duration: Math.max(1, barMs * ((lv ? 0.95 : 1) - frac)), easing: "linear", fill: "forwards" });
        }
      }
      if (head.classList.contains("preview") !== !lv) { head.classList.toggle("preview", !lv); }
      if (prev.hidden !== !!lv) { prev.hidden = !!lv; }
      var say = o.sound && o.sound() ? "preview — out of hearing" : "preview — press Sound";
      if (prev.textContent !== say) { prev.textContent = say; prev.title = "The strip runs on a preview clock at the route's tempo until the point is heard"; }
    }
    function reopen() { if (on && st.open >= 0 && chips[st.open]) { secPop(chips[st.open], st.open); } }
    return { el: root, tick: tick, reopen: reopen };
  }

  window.FsSeq = { formStrip: formStrip, pager: pager, seg: seg, stepper: stepper, openPop: openPop, closePop: closePop,
    isOpen: function () { return !!live(); }, opName: opName, opDefault: opDefault, opRange: opRange, OP_SAY: OP_SAY, DEV_OPS: DEV_OPS };
})();
