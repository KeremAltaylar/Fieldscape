# Sequencer form — ledger (tracked)
2026-12-01 Kerem: "start building it" → the spec's defaults stand: walk-in joins the bar grid; Rhythm's pattern cycle runs beside the form; 3 melody patterns, 4 grain scenes; sequencer before FX Parts 2-4.

2026-12-01 Part 1 Task 7 (cost, seq-1): `node build/stretch-tests/core_test.js seq` x3, wasm -O1, four grid melody points (64-step A,B,C, chain 8, prob on half, conditions, cadence auto, 16-token form) + fm/fm/am arpeggio route, 60 s, base interleaved block by block.
 earlier loaded PC (before the LOAD rule): run1 p999 0.892 over15 1 mean 0.3118 vs base 0.3120 ok; run2 p999 1.090 over15 10 vs base 1.095/6 (LOAD); run3 p999 0.996 over15 3 vs base 1.061/3 (LOAD). Added mean ~0.000 ms every run.
 final, quieter PC: p999 0.508/0.552/0.498, max 0.635/0.812/0.663, over15 0/0/0, mean 0.2118/0.2146/0.2127 vs base 0.2140/0.2167/0.2140 (added -0.002 ms), read 0.280/0.286/0.302 ms. All ok.

2026-12-01 Part 1 Task 9 — V-2 baseline on main `39bcc43` (worktree, removed after), headless Chrome, draft points with a page-made 2 s WAV (no Supabase), the panel opened from the card. Measured: page = scrollHeight − innerHeight; #rp-body scroll = its scrollHeight − clientHeight; spill = worst descendant past #rp-body's right/bottom/left; free = #rp-body bottom − lowest visible content.
 Melody  1440x900: page 0, body scroll 0, spill 0, content ends 577 (free 323) | 1024x700: page 0, scroll 0, spill 0, ends 542 (free 158)
 Rhythm (4 hits attached) 1440x900: page 0, scroll 0, spill 0, ends 707 (free 193) | 1024x700: page 0, **#rp-body scrolls 15 px, spill 6.7 px (section.hitcard)**, ends 707 (free −7) — pre-existing; Part 2's "not worse" is ≤ 15 / ≤ 6.7
 Grains  1440x900: page 0, scroll 0, spill 0, ends 610 (free 290) | 1024x700: page 0, scroll 0, spill 0, ends 610 (free 90)
 Mock (design/seq/melody-mock.html, 9 frames x 2 sizes): every frame scroll 0, spill 0 (columns, strip, chips, popovers, header), nothing past the screen; free 1440x900 ≥ 229 (popover open) / 291, 1024x700 ≥ 29 (step popover open) / 69 (Line column). Contrast: all enabled text ≥ 4.75:1 (lowest: '·' rest marks), disabled pages / dev stepper 3.27–3.94:1.

2026-12-01 Part 1 Task 9 — Kerem approved the Melody mock: "yes" (to the 5 questions with the defaults: chip "A 4" enough; hatching/dot step marks, no extra row; Generate in the header beside the strip; strip shown dimmed with no recording; chain wraps at 1024). Kerem also restored Supabase.
