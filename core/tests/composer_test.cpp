/* Composition step 1 (docs/superpowers/plans/2026-10-17-composition-1-foundation.md): the composer's core checks.
     python core/tests/run.py      (row C) */
#include "../composer.hpp"
#include "../form.hpp"
#include "../fieldscape.h"
#include "../tone.hpp"
#include "../levels.hpp"
#include "comp_fp.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

static void test_parse() {
    comp::Cfg c;
    comp::comp_of(nullptr, c);
    assert(!c.on);
    Json j = Json::parse(R"({"seed":7,"voice":{"style":"arpeggio","rate":"16n","lo":60,"hi":84,"grid":[0,1,2,-1]},
        "sect":{"style":"pedal","pedal":"fifth"},"bass":{"mode":"off"},
        "over":{"chord":{"3":{"voice":{"style":"strum"}},"70":{"voice":{"style":"swells"}}},
                "section":{"2":{"v3":{"role":"off"}}},
                "zone":{"p-1":{"when":"enter","blend":2,"sect":{"variation":0.5}}}}})");
    comp::comp_of(&j, c);
    assert(c.on && c.seed == 7);
    assert(c.v[0].style == comp::ARPEGGIO && c.v[0].rate == 1 && c.v[0].lo == 60 && c.v[0].grid[3] == -1 && c.v[0].grid[4] == -1);
    assert(c.v[0].mask == comp::F_ALL && c.v[2].style == comp::FREE);
    assert(c.v[1].style == comp::PEDAL && c.v[1].pedal == 1 && c.bass.mode == comp::BASS_OFF);
    assert(c.chord[3].used && c.chord[3].v[0].mask == comp::F_STYLE && c.chord[3].v[0].style == comp::STRUM);
    assert(c.section[2].used && c.section[2].v[2].role == comp::OFF);
    assert(c.nzone == 1 && c.zone[0].zone == comp::id_hash("p-1") && c.zone[0].when == comp::ENTER && c.zone[0].blend == 2);
    for (int i = 0; i < comp::NCHORD; i++) if (i != 3) assert(!c.chord[i].used);   /* "70": out of range, ignored */
    assert(c.bass.mask == comp::B_ALL);
    Json k = Json::parse(R"({"over":{"section":{"1":{"voice":{"rot":3},"bass":{"pedal":"fifth"}}}}})");
    comp::Cfg d; comp::comp_of(&k, d);
    assert(d.section[1].v[0].mask == comp::F_ROT && d.section[1].v[0].rot == 3 && d.section[1].bass.mask == comp::B_PEDAL && d.section[1].bass.pedal == 1);
    assert(comp::rand01(0, 0, 0, 0) != 0 && comp::rand01(1, 2, 3, 4) == comp::rand01(1, 2, 3, 4));
    std::printf("C parse: route, chord, section and zone layers read; out-of-range chord 40 ignored\n");
}

static void test_resolve() {
    Json j = Json::parse(R"({"voice":{"style":"arpeggio","rate":"8n"},
        "over":{"section":{"1":{"voice":{"style":"pedal","lo":40}}},
                "chord":{"5":{"voice":{"style":"strum"}}},
                "zone":{"z":{"voice":{"style":"swells"}},"e":{"when":"enter","voice":{"rate":"4n"}}}}})");
    comp::Cfg c; comp::comp_of(&j, c);
    comp::Resolved r;
    const uint64_t z = comp::id_hash("z"), e = comp::id_hash("e");
    comp::resolve(c, 0, 16, -1, 7, nullptr, 0, nullptr, 0, r);  assert(r.v[0].style == comp::ARPEGGIO && r.v[0].lo == 48);
    comp::resolve(c, 0, 16, 1, 7, nullptr, 0, nullptr, 0, r);   assert(r.v[0].style == comp::PEDAL && r.v[0].lo == 40);
    comp::resolve(c, 5, 16, 1, 7, nullptr, 0, nullptr, 0, r);   assert(r.v[0].style == comp::STRUM && r.v[0].lo == 40);   /* chord over section; section's lo kept */
    comp::resolve(c, 5, 16, 1, 7, &z, 1, nullptr, 0, r);        assert(r.v[0].style == comp::SWELLS);                     /* zone over chord */
    comp::resolve(c, 0, 16, -1, 7, &e, 1, nullptr, 0, r);       assert(r.v[0].rate == 2);                                 /* an "enter" zone does nothing while merely inside */
    comp::resolve(c, 0, 16, -1, 7, nullptr, 0, &e, 1, r);       assert(r.v[0].rate == 4);                                 /* ... it acts for the phrase after entering */
    { Json k = Json::parse(R"({"voice":{"style":"arpeggio"},"over":{"chord":{"15":{"voice":{"style":"pedal"}}}}})");
      comp::Cfg d; comp::comp_of(&k, d);
      comp::resolve(d, 15, 12, -1, 7, nullptr, 0, nullptr, 0, r); assert(r.v[0].style == comp::ARPEGGIO); }   /* 12 chords: no chord 16 */
    { Json k = Json::parse(R"({"voice":{"style":"arpeggio","len":0.2},"over":{"section":{"9":{"voice":{"style":"pedal"}}},"chord":{"0":{"blend":4,"voice":{"len":1.0}}}}})");
      comp::Cfg d; comp::comp_of(&k, d);
      comp::resolve(d, 0, 16, 9, 7, nullptr, 0, nullptr, 0, r); assert(r.v[0].style == comp::ARPEGGIO && r.blend == 4);   /* 7 sections: no section 10 */
      comp::Voice cur = d.v[0];
      comp::glide(cur, r.v[0], r.blend); assert(std::fabs(cur.len - 0.4f) < 1e-4f);     /* a quarter of the way per bar */
      for (int b = 0; b < 40; b++) comp::glide(cur, r.v[0], r.blend);
      assert(cur.len == 1.0f); }
    { Json k = Json::parse(R"({"voice":{"pulses":6,"steps":12},"over":{"chord":{"0":{"voice":{"rot":3}}}}})");
      comp::Cfg d; comp::comp_of(&k, d);
      comp::resolve(d, 0, 16, -1, 7, nullptr, 0, nullptr, 0, r); assert(r.v[0].pulses == 6 && r.v[0].steps == 12 && r.v[0].rot == 3); }   /* one bit per key */
    std::printf("C resolve: zone > chord > section > route, field by field; an enter-zone acts only after entering\n");
}

struct Log { std::vector<double> f, t, d, v; std::vector<int> role; };
static void lg(void *p, int role, double f, double dur, double t, double vel) { Log *l = (Log *)p; l->f.push_back(f); l->t.push_back(t); l->d.push_back(dur); l->v.push_back(vel); l->role.push_back(role); }
static double draw(void *p) { unsigned *s = (unsigned *)p; *s = *s * 1664525u + 1013904223u; return (*s >> 8) / 16777216.0; }
static const char *ROUTE = R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],
    "voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"},"zones":{"on":false},"bed":{"on":false}%s})";
/* the notes a route plays in `secs`, walked from 0 to 1 along it */
static Log render(const std::string &comp, double secs, const char *zones_in = nullptr, const char *zone_entered = nullptr, double zone_at = 0.5, double zone_leave = -1) {
    char buf[8192]; std::snprintf(buf, sizeof buf, ROUTE, comp.c_str());
    unsigned seed = 11; Log l;
    fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, lg, &l);
    const int r = fs_piece_add_route(pc, buf);
    const int blocks = (int)(secs * 48000 / 128);
    for (int b = 0; b < blocks; b++) {
        fs_piece_walk(pc, r, (double)b / blocks, 0);
        if (zones_in && b == (int)(blocks * zone_at)) fs_piece_zones(pc, zones_in, zone_entered ? zone_entered : "");
        if (zone_leave >= 0 && b == (int)(blocks * zone_leave)) fs_piece_zones(pc, "", "");
        fs_process(pc, 128);
    }
    fs_destroy(pc); return l;
}
static bool same(const Log &a, const Log &b) { return a.f == b.f && a.t == b.t && a.d == b.d && a.role == b.role; }
static const char *DEFAULTS = R"(,"comp":{"seed":1,"voice":{"style":"free","role":"accomp"},"sect":{"style":"free","role":"accomp"},"v3":{"style":"free","role":"accomp"},"bass":{"mode":"hold"},"over":{"chord":{},"section":{},"zone":{}}})";
static void test_kept() {
    const Log none = render("", 40), defaults = render(DEFAULTS, 40);
    std::printf("C kept: %zu notes without comp, %zu with today's defaults written out; identical %d\n", none.f.size(), defaults.f.size(), (int)same(none, defaults));
    assert(none.f.size() > 50 && same(none, defaults));
}
static void test_off() {
    const Log off = render(R"(,"comp":{"sect":{"role":"off"}})", 40);
    int sect = 0, others = 0; for (int r : off.role) { if (r == 2) sect++; else others++; }
    std::printf("C off: Second voice off - %d notes from it, %d from the others\n", sect, others);
    assert(sect == 0 && others > 20);
    /* two routes, the second composed: walking the first, its notes are the plain route's (Review Focus 1) */
    char a[8192], b[8192]; std::snprintf(a, sizeof a, ROUTE, ""); std::snprintf(b, sizeof b, ROUTE, R"(,"comp":{"voice":{"role":"off"}})");
    unsigned s1 = 11, s2 = 11; Log l1, l2;
    fs_device *p1 = fs_create("piece"); fs_prepare(p1, 48000, 128); fs_piece_test_hooks(p1, draw, &s1, lg, &l1); int r1 = fs_piece_add_route(p1, a);
    fs_device *p2 = fs_create("piece"); fs_prepare(p2, 48000, 128); fs_piece_test_hooks(p2, draw, &s2, lg, &l2); int r2 = fs_piece_add_route(p2, a); fs_piece_add_route(p2, b);
    for (int k = 0; k < (int)(30 * 48000 / 128); k++) { fs_piece_walk(p1, r1, k / 11250.0, 0); fs_piece_walk(p2, r2, k / 11250.0, 0); fs_process(p1, 128); fs_process(p2, 128); }
    fs_destroy(p1); fs_destroy(p2);
    assert(same(l1, l2));
}

static double midi(double f) { return 69 + 12 * std::log2(f / 440); }
/* the notes of `role` within one bar starting at bar `b` (seconds per bar at 96 bpm = 2.5) */
static std::vector<int> bar_notes(const Log &l, int role, int b) {
    std::vector<int> o; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == role && l.t[i] >= b * 2.5 - 1e-6 && l.t[i] < (b + 1) * 2.5 - 1e-6) o.push_back((int)std::lround(midi(l.f[i])));
    return o;
}
static void test_arpeggio() {
    /* D minor 7 (D F A C, key 50): up 1-3-5-7 in sixteenths, from D3 (50) */
    const Log l = render(R"(,"comp":{"voice":{"style":"arpeggio","rate":"16n","lo":50,"hi":74,"grid":[0,1,2,3,0,1,2,3,0,1,2,3,0,1,2,3]}})", 6);
    const std::vector<int> n = bar_notes(l, 1, 0);
    std::printf("C arpeggio: bar 0 (chord 1) top notes"); for (int m : n) std::printf(" %d", m); std::printf("\n");
    assert(n.size() == 16 && n[0] == 50 && n[1] == 53 && n[2] == 57 && n[3] == 60 && n[4] == 50);
}

static void test_styles() {
    /* Pedal: the fifth of the first chord, every quarter, held across chord changes when follow is off */
    const Log p = render(R"(,"comp":{"sect":{"style":"pedal","rate":"4n","pedal":"fifth","follow":false,"lo":55,"hi":80}})", 24);
    int bad = 0, n = 0; for (size_t i = 0; i < p.f.size(); i++) if (p.role[i] == 2) { n++; if ((int)std::lround(midi(p.f[i])) != 57) bad++; }
    std::printf("C pedal: %d notes, %d not A3 (57)\n", n, bad);
    assert(n >= 30 && bad == 0);
    /* Strum: root, 3rd, 5th rolled up 40 ms apart, every half note */
    const Log s = render(R"(,"comp":{"v3":{"style":"strum","rate":"2n","tones":[0,1,2],"spread":40,"lo":50,"hi":74}})", 6);
    std::vector<double> ts; std::vector<int> ms; for (size_t i = 0; i < s.f.size(); i++) if (s.role[i] == 3) { ts.push_back(s.t[i]); ms.push_back((int)std::lround(midi(s.f[i]))); }
    assert(ts.size() >= 6 && ms[0] == 50 && ms[1] == 53 && ms[2] == 57 && std::fabs((ts[1] - ts[0]) - 0.04) < 1e-6 && std::fabs((ts[2] - ts[1]) - 0.04) < 1e-6);
    std::printf("C strum: D F A rolled 40 ms apart\n");
    /* Euclidean: E(3, 8) in eighths, 3 notes a bar */
    const Log e = render(R"(,"comp":{"voice":{"style":"euclid","rate":"8n","pulses":3,"steps":8,"grid":[0,2,1]}})", 6);
    const std::vector<int> en = bar_notes(e, 1, 1);
    std::printf("C euclid: %zu top notes in bar 2\n", en.size());
    assert(en.size() == 3);
    /* Swells: one long chord a bar, each note as long as the bar x len */
    const Log w = render(R"(,"comp":{"sect":{"style":"swells","rate":"1n","len":1,"tones":[0,1,2,3]}})", 6);
    int sw = 0; double dmin = 1e9; for (size_t i = 0; i < w.f.size(); i++) if (w.role[i] == 2) { sw++; dmin = std::fmin(dmin, w.d[i]); }
    std::printf("C swells: %d notes, shortest %.2f s\n", sw, dmin);
    assert(sw >= 8 && std::fabs(dmin - 2.5) < 1e-6);
    const std::string vr = R"(,"comp":{"seed":5,"voice":{"style":"arpeggio","rate":"16n","variation":0.8}})", vr2 = R"(,"comp":{"seed":6,"voice":{"style":"arpeggio","rate":"16n","variation":0.8}})";
    assert(same(render(vr, 6), render(vr, 6)));
    assert(!same(render(vr, 6), render(vr2, 6)));
    std::printf("C variation: the same seed repeats exactly; another seed differs\n");
    /* Swells on chord 1 only, then Arpeggio: the arpeggio's notes play with the voice's own envelope again. Checked through the
       piece's own hook: a held swell envelope would make its note-ons start at a 0.5 s+ attack; we read the voice's level 30 ms in */
    { char buf[8192]; std::snprintf(buf, sizeof buf, ROUTE, R"(,"comp":{"sect":{"style":"arpeggio","rate":"8n"},"over":{"chord":{"0":{"sect":{"style":"swells","rate":"1n","len":1}}}}})");
      unsigned sd = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &sd, nullptr, nullptr);
      const int r = fs_piece_add_route(pc, buf);
      float rl[2 + 6 * 3]; double late = -1;
      for (int b = 0; b < (int)(20 * 48000 / 128); b++) { fs_piece_walk(pc, r, b / 3750.0 > 1 ? 1 : b / 3750.0, 0); fs_process(pc, 128);
          if (b == (int)(16 * 48000 / 128)) { fs_piece_roles(pc, rl, 6); late = rl[8]; } }   /* the Second voice's level at 16 s (chord 4) */
      fs_destroy(pc);
      std::printf("C swells release: the Second voice at chord 4 %.1f dB (its own envelope)\n", late);
      assert(late > -40); }
}

static void test_bass() {
    const Log off = render(R"(,"comp":{"bass":{"mode":"off"}})", 20), ped = render(R"(,"comp":{"bass":{"mode":"pedal","pedal":"root"}})", 20);
    int b0 = 0; for (int r : off.role) b0 += r == 0;
    std::vector<int> pm; for (size_t i = 0; i < ped.f.size(); i++) if (ped.role[i] == 0) pm.push_back((int)std::lround(midi(ped.f[i])));
    std::printf("C bass: off %d notes; pedal %zu notes, first %d\n", b0, pm.size(), pm.empty() ? -1 : pm[0]);
    assert(b0 == 0 && pm.size() == 1 && pm[0] % 12 == 50 % 12);   /* one held D, never re-struck across the 4 chords */
}

/* a chord's pedal, then hold: from chord 2 on the bass is chord 2's root, struck at the bar line, not the pedal hanging on */
static void test_bass_switch() {
    const Log l = render(R"(,"comp":{"bass":{"mode":"hold"},"over":{"chord":{"0":{"bass":{"mode":"pedal","pedal":"fifth"}}}}})", 20);
    std::vector<int> c1, c2; std::vector<double> t2;
    for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 0) {
        const int m = (int)std::lround(midi(l.f[i]));
        if (l.t[i] < 5 - 1e-6) c1.push_back(m); else if (l.t[i] < 10 - 1e-6) { c2.push_back(m); t2.push_back(l.t[i]); } }
    std::printf("C bass switch: chord 1 bass"); for (int m : c1) std::printf(" %d", m); std::printf("; chord 2 bass"); for (int m : c2) std::printf(" %d", m);
    std::printf(" from %.2f s\n", t2.empty() ? -1.0 : t2[0]);
    assert(!c1.empty() && c1[0] % 12 == (50 + 7) % 12);                       /* the pedal: A, the key's fifth */
    assert(!c2.empty() && t2[0] < 5 + 2.5 + 1e-6);                             /* struck by chord 2's first or second bar line */
    for (int m : c2) assert(m % 12 == (50 + 5) % 12);                          /* and only G, chord 2's root */
    /* mid-chord: the route's pedal (D), a zone that holds the root entered at 12 s, inside chord 3 (A, 10-15 s): at the next
       bar line (12.5 s) the pedal is let go and A struck, not left hanging to chord 4 */
    const Log z = render(R"(,"comp":{"bass":{"mode":"pedal","pedal":"root"},"over":{"zone":{"z":{"when":"inside","blend":0,"bass":{"mode":"hold"}}}}})", 21, "z", nullptr, 0.66);
    std::vector<int> mid; for (size_t i = 0; i < z.f.size(); i++) if (z.role[i] == 0 && z.t[i] > 13.8 && z.t[i] < 15.75 - 1e-6) mid.push_back((int)std::lround(midi(z.f[i])));
    std::printf("C bass switch: a zone's hold mid-chord 3 strikes"); for (int m : mid) std::printf(" %d", m); std::printf("\n");
    assert(mid.size() == 1 && mid[0] % 12 == (50 + 7) % 12);
}

/* Strum and Swells are chords on a one-voice synth too (final review C1): each chord tone's level in the output - D F A of
   D minor 7, the third voice alone - by Goertzel over a window past the attack, against the same tone struck alone. The
   voice's own chain sits D ~15 dB under A (alone, too), so the check is each tone within 3 dB of itself alone (a strum's
   first note is accented +0.12, ~2 dB); one voice gave D 30+ dB under itself */
static double tone_db(const std::vector<float> &x, double f) {
    double w = 2 * 3.141592653589793 * f / 48000, c = 2 * std::cos(w), s1 = 0, s2 = 0;
    for (float v : x) { double s0 = v + c * s1 - s2; s2 = s1; s1 = s0; }
    return 10 * std::log10((s1 * s1 + s2 * s2 - c * s1 * s2) / ((double)x.size() * x.size()) + 1e-30);
}
static void chord_db(const char *syn, bool swells, const char *tones, double d[4]) {
    char comp[512], buf[8192];
    std::snprintf(comp, sizeof comp, R"(,"comp":{"voice":{"role":"off"},"sect":{"role":"off"},"bass":{"mode":"off"},"v3":{"style":"%s","rate":"1n","tones":%s,"lo":50,"hi":74}})", swells ? "swells" : "strum", tones);
    std::snprintf(buf, sizeof buf, ROUTE, comp);
    std::string b(buf); const std::string was = R"("v3":{"on":true,"synth":"am"})"; b.replace(b.find(was), was.size(), std::string(R"("v3":{"on":true,"synth":")") + syn + "\"}");
    unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, nullptr, nullptr);
    const int r = fs_piece_add_route(pc, b.c_str());
    std::vector<float> x; const double from = swells ? 1.0 : 0.6, to = swells ? 2.2 : 1.8;
    for (int k = 0; k < (int)(2.4 * 48000 / 128); k++) { fs_piece_walk(pc, r, 0, 0); fs_process(pc, 128);
        if (k * 128 >= from * 48000 && k * 128 < to * 48000) { const float *o = fs_out(pc, 0); x.insert(x.end(), o, o + 128); } }
    fs_destroy(pc);
    const int m[3] = { 50, 53, 57 };
    for (int i = 0; i < 3; i++) d[i] = tone_db(x, 440 * std::pow(2, (m[i] - 69) / 12.0));
    double e = 0; for (float v : x) e += (double)v * v; d[3] = 10 * std::log10(e / x.size() + 1e-30);   /* the whole output */
}
static void test_chord_out() {
    /* 2026-10-19 (level match): a chord's tones share one note's power, and a style sits at Free's level whatever it plays - so
       each of 3 tones is its own level alone less 10 log10 3 (4.8 dB), and the chord as loud as one tone alone */
    const double share = 10 * std::log10(3.0);
    std::printf("C chord tones (in the chord / alone, less a third's share):");
    double worst = 0, mworst = 0;
    for (const char *syn : { "fm", "am" }) for (int sw = 0; sw < 2; sw++) {
        double c[4], one[3], t[4]; static const char *const SOLO[3] = { "[0]", "[1]", "[2]" };
        chord_db(syn, sw, "[0,1,2]", c);
        for (int i = 0; i < 3; i++) { chord_db(syn, sw, SOLO[i], t); one[i] = t[i]; worst = std::fmax(worst, std::fabs(c[i] - (one[i] - share))); }
        std::printf(" %s %s D %.0f/%.0f F %.0f/%.0f A %.0f/%.0f dB;", syn, sw ? "swells" : "strum", c[0], one[0] - share, c[1], one[1] - share, c[2], one[2] - share);
    }
    /* metal: 1 + 2 voices, so a 3-tone chord is still whole. Its inharmonic partials leave nothing at the notes themselves, so
       the check is the whole output: the chord's energy is its tones' alone, on average (one voice would be ~5 dB under) */
    for (int sw = 0; sw < 2; sw++) {
        double c[4], t[4], sum = 0; static const char *const SOLO[3] = { "[0]", "[1]", "[2]" };
        chord_db("metal", sw, "[0,1,2]", c);
        for (int i = 0; i < 3; i++) { chord_db("metal", sw, SOLO[i], t); sum += std::pow(10, t[3] / 10); }
        const double alone = 10 * std::log10(sum / 3); mworst = std::fmax(mworst, alone - c[3]);   /* under: tones lost (it sits over: metal's chords are brighter than its notes) */
        std::printf(" metal %s whole %.1f / a tone alone %.1f dB;", sw ? "swells" : "strum", c[3], alone);
    }
    std::printf(" furthest from alone %.1f dB (metal %.1f dB)\n", worst, mworst);
    assert(worst < 3 && mworst < 2);
}

/* final review M4: a zone "on entering", entered mid-bar (11 s, inside bar 4), plays a phrase - bars 5 and 6, from the next
   bar line - not one bar */
static void test_enter_phrase() {
    const Log l = render(R"(,"comp":{"voice":{"role":"off"},"over":{"zone":{"z":{"when":"enter","voice":{"role":"accomp","style":"arpeggio","rate":"4n"}}}}})", 20, "z", "z", 0.55);
    int n[8] = {}; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1) { const int b = (int)(l.t[i] / 2.5 + 1e-9); if (b < 8) n[b]++; }
    std::printf("C enter: top notes by bar"); for (int c : n) std::printf(" %d", c); std::printf("\n");
    assert(n[4] == 0 && n[5] == 4 && n[6] == 4 && n[7] == 0);
}
/* final review M8: voice 1's bass row "off" ends the held bass in the roles readout too (it named it until the next note) */
static void test_bass_off_heard() {
    char buf[8192]; std::snprintf(buf, sizeof buf, ROUTE, R"(,"comp":{"bass":{"mode":"hold"},"over":{"chord":{"1":{"bass":{"mode":"off"}}}}})");
    unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, nullptr, nullptr);
    const int r = fs_piece_add_route(pc, buf);
    float rl[2 + 6 * 3]; float before = 0, after = 0;
    auto low = [&]() { float f = 0; for (int i = 0; i < (int)rl[1]; i++) if (rl[2 + i] < 100) f = rl[2 + i]; return f; };   /* the bass: under 100 Hz */
    for (int b = 0; b < (int)(10 * 48000 / 128); b++) { fs_piece_walk(pc, r, b / 7500.0, 0); fs_process(pc, 128);   /* chord 2 from 5 s */
        if (b == (int)(4 * 48000 / 128)) { fs_piece_roles(pc, rl, 6); before = low(); }
        if (b == (int)(9 * 48000 / 128)) { fs_piece_roles(pc, rl, 6); after = low(); } }
    fs_destroy(pc);
    std::printf("C bass off: the roles readout's bass note %.1f Hz in chord 1, %.1f Hz after the row turns off\n", before, after);
    assert(before > 20 && after == 0);
}

/* final review I2, core against the page: for each style chosen in the dock's model (web/compose-model.js, run here in node),
   at the route and at a chord, the pattern or tones its inspector shows are what comp_of + resolve play from the JSON it writes */
/* composition 4, task 4: the walking bass */
static void test_walk_roots();
static void test_walk() {
    for (int ap = 0; ap < 3; ap++) {
        const char *name[3] = { "chromatic", "scale", "fifth" };
        char c[256]; std::snprintf(c, sizeof c, R"(,"comp":{"bass":{"mode":"walk","approach":"%s","before":1,"wrate":"4n"}})", name[ap]);
        const Log l = render(c, 20);
        std::vector<std::vector<int>> bars; for (int b = 0; b < 8; b++) bars.push_back(bar_notes(l, 0, b));
        int changes = 0, bad = 0, out = 0, run = 1, maxrun = 1;
        for (int b = 0; b < 8; b++) assert(bars[b].size() == 4);                         /* a note every quarter: never stops */
        for (int b = 0; b < 8; b++) for (int m : bars[b]) out += m < 50 - 24 || m > 50 - 5;
        for (int b = 1; b < 8; b++) {
            const int last = bars[b - 1][3], first = bars[b][0];
            if (first % 12 == bars[b - 1][0] % 12) continue;                             /* same chord: no change */
            changes++;
            const int d = std::abs(last - first), pcd = ((last - first) % 12 + 12) % 12;
            if (ap == 0 ? d != 1 : ap == 1 ? (d < 1 || d > 2) : pcd != 7) bad++;
        }
        std::vector<int> all; for (auto &v : bars) for (int m : v) all.push_back(m);
        for (size_t i = 1; i < all.size(); i++) { run = all[i] == all[i - 1] ? run + 1 : 1; maxrun = std::max(maxrun, run); }
        std::printf("C walk %s: 8 bars x 4 notes, %d chord changes, %d approaches off, %d notes outside the register, longest run %d\n", name[ap], changes, bad, out, maxrun);
        assert(changes >= 1 && bad == 0 && out == 0 && maxrun <= 2);
    }
    /* standing still: next is the following chord; walks round the root, never a third of one pitch, never stops */
    {   char buf[8192]; std::snprintf(buf, sizeof buf, ROUTE, R"(,"comp":{"bass":{"mode":"walk","wrate":"4n"}})");
        unsigned sd = 11; Log l; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &sd, lg, &l);
        const int r = fs_piece_add_route(pc, buf);
        for (int b = 0; b < (int)(20 * 48000 / 128); b++) { fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, 128); }
        fs_destroy(pc);
        std::vector<int> all; for (int b = 0; b < 8; b++) { auto v = bar_notes(l, 0, b); assert(v.size() == 4); for (int m : v) { all.push_back(m); assert(m >= 26 && m <= 45); } }
        int run = 1, mx = 1; for (size_t i = 1; i < all.size(); i++) { run = all[i] == all[i - 1] ? run + 1 : 1; mx = std::max(mx, run); }
        int first_root = 0; for (int b = 0; b < 8; b++) first_root += bar_notes(l, 0, b)[0] % 12 == 55 % 12;
        std::printf("C walk still: 32 notes, longest run %d, %d bars start on the chord's root (G)\n", mx, first_root);
        assert(mx <= 2 && first_root == 8);
        (void)sd;
    }
    /* a chord's walk, then hold: from the bar line the bass is struck and held, no walk note after it and no walk note hanging */
    {   const Log l = render(R"(,"comp":{"bass":{"mode":"walk"},"over":{"chord":{"1":{"bass":{"mode":"hold"}}}}})", 20);
        int walk_after = 0, held = 0, hang = 0;
        for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 0) {
            if (l.d[i] < 0) { held++; if (l.t[i] < 5) hang++; }
            else if (l.t[i] > 7.5 && l.t[i] < 12.5) walk_after++;
        }
        std::printf("C walk to hold: %d held strikes (none before the change: %d), %d walk notes in the held bars\n", held, hang, walk_after);
        assert(held >= 1 && hang == 0 && walk_after == 0);
    }
    test_walk_roots();
}
/* final review C2: at each chord change the walk's first note is the chord's root, on the bar line where hold strikes it (it played the last chord's) */
static void test_walk_roots() {
    const Log h = render(R"(,"comp":{"bass":{"mode":"hold"}})", 20), w = render(R"(,"comp":{"bass":{"mode":"walk","wrate":"4n"}})", 20); int n = 0;
    for (size_t i = 0; i < h.f.size(); i++) if (h.role[i] == 0 && h.d[i] < 0) {
        bool found = false;
        for (size_t j = 0; j < w.f.size(); j++) if (w.role[j] == 0 && std::fabs(w.t[j] - h.t[i]) < 1e-6) { found = true; assert((int)std::lround(69 + 12 * std::log2(w.f[j] / 440)) % 12 == (int)std::lround(69 + 12 * std::log2(h.f[i] / 440)) % 12); }
        assert(found); n++;
    }
    assert(n >= 4);
    std::printf("C walk roots: the walk's note on each of %d hold strikes (the changes) is the held root's pitch class\n", n);
}
static void test_model_defaults() {
#ifdef __EMSCRIPTEN__
    const char *out = emscripten_run_script_string(R"JS((function () {
        var q = require(process.cwd() + "/web/compose-model.js"), M = q && q.defaults ? q : globalThis.FsCompose, o = [];   /* the repo is "type": "module": it sets FsCompose */
        ["arpeggio", "euclid", "strum", "swells"].forEach(function (st) { [{ kind: "route" }, { kind: "chord", i: 2 }].forEach(function (sc) {
            var c = M.defaults(); M.setValue(c, sc, "sect", "style", st);
            var e = M.effective(c, sc, "sect").values; o.push({ style: st, chord: sc.kind === "chord", comp: c, grid: e.grid || null, tones: e.tones || null }); }); });
        return JSON.stringify(o); })())JS");
    const Json all = Json::parse(out);
    int n = 0;
    for (size_t i = 0; i < all.size(); i++) {
        const Json &x = *all.at(i);
        comp::Cfg c; comp::comp_of(x.get("comp"), c); comp::Resolved r;
        comp::resolve(c, x.flag("chord", false) ? 2 : 0, 16, -1, 7, nullptr, 0, nullptr, 0, r);
        const comp::Voice &v = r.v[1];
        assert(v.style == (x.s("style", "") == "arpeggio" ? comp::ARPEGGIO : x.s("style", "") == "euclid" ? comp::EUCLID : x.s("style", "") == "strum" ? comp::STRUM : comp::SWELLS));
        if (const Json *g = x.get("grid")) if (g->kind == Json::ARR) for (int k = 0; k < comp::MAX_COLS; k++) { assert(v.grid[k] == (int)g->at(k)->num); }
        if (const Json *t = x.get("tones")) if (t->kind == Json::ARR) { unsigned b = 0; for (size_t k = 0; k < t->size(); k++) b |= 1u << (int)t->at(k)->num; assert(v.tones == b); }
        n++;
    }
    std::printf("C model: %d style choices (route and chord) - the pattern or tones the inspector shows are what plays\n", n);
    assert(n == 8);
#else
    std::printf("C model: skipped (needs node: the em++ build)\n");
#endif
}

/* worst block and p99.9 over 30 s, 128 frames, of a route with this comp and these synths (voice, sect, v3) */
static void cost_of(const char *comp, const char *syn[3], double &worst, double &p999, int *over = nullptr) {
    char buf[8192]; std::snprintf(buf, sizeof buf, ROUTE, comp);
    std::string b(buf); const char *was[3] = { R"("voice":{"on":true,"synth":"fm"})", R"("sect":{"on":true,"synth":"fm"})", R"("v3":{"on":true,"synth":"am"})" };
    const char *key[3] = { "voice", "sect", "v3" };
    for (int i = 0; i < 3; i++) { const std::string w = was[i]; b.replace(b.find(w), w.size(), std::string("\"") + key[i] + R"(":{"on":true,"synth":")" + syn[i] + "\"}"); }
    unsigned seed = 3; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, nullptr, nullptr);
    const int r = fs_piece_add_route(pc, b.c_str()); std::vector<double> ms;
    for (int k = 0; k < (int)(30 * 48000 / 128); k++) { fs_piece_walk(pc, r, k / 11250.0, 0);
        auto t0 = std::chrono::steady_clock::now(); fs_process(pc, 128); if (k > 375) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()); }
    fs_destroy(pc);
    if (over) { *over = 0; for (double m : ms) *over += m > 1.5; }
    std::sort(ms.begin(), ms.end()); worst = ms.back(); p999 = ms[(size_t)(ms.size() * 0.999)];
}
/* fix round 1 (review C1): a style's level was worked out on the audio thread, again whenever the walk moved the onsets or
   the chord changed - 4.5-9 ms blocks. Now comp_gains does it when the patch is read; the audio thread only reads a gain.
   Every block of 30 s of a walk, morphs on and the onset mix moving every 40 blocks (as the walk between recordings does),
   strum-strum-swells on all three voices, 5 tones */
static void walk_cost(const char *syn, double &worst, int &over, double &read_ms) {
    char buf[8192]; std::snprintf(buf, sizeof buf, ROUTE, R"(,"comp":{"voice":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})");
    std::string b(buf); const char *was[3] = { R"("voice":{"on":true,"synth":"fm"})", R"("sect":{"on":true,"synth":"fm"})", R"("v3":{"on":true,"synth":"am"})" };
    const char *key[3] = { "voice", "sect", "v3" };
    for (int i = 0; i < 3; i++) { const std::string w = was[i]; b.replace(b.find(w), w.size(), std::string("\"") + key[i] + R"(":{"on":true,"synth":")" + syn + "\"}"); }
    unsigned seed = 3; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, nullptr, nullptr);
    auto r0 = std::chrono::steady_clock::now();
    const int r = fs_piece_add_route(pc, b.c_str());
    read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - r0).count();   /* the calling thread's share */
    worst = 0; over = 0;
    for (int k = 0; k < (int)(30 * 48000 / 128); k++) {
        fs_piece_walk(pc, r, k / 11250.0, 0);
        if (k % 40 == 0) { double d[2] = { 10 + 5 * std::sin(k / 300.0), 20 }, rad[2] = { 50, 50 }, c[2] = { 2000, 2000 }, o[2] = { 0.5, 2.0 }; fs_piece_character(pc, 2, d, rad, c, o); }
        auto t0 = std::chrono::steady_clock::now(); fs_process(pc, 128);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (k > 375) { worst = std::max(worst, ms); over += ms > 1.5; }
    }
    fs_destroy(pc);
}
static void test_cost() {
    const char *fm[3] = { "fm", "fm", "am" }, *metal[3] = { "metal", "metal", "metal" };
    double w1, p1, w2, p2;
    cost_of(R"(,"comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})", fm, w1, p1);
    /* final re-review: the heaviest synth (12 oscillators, a sustain-0 decay) on every role, every chord voice busy */
    cost_of(R"(,"comp":{"voice":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})", metal, w2, p2);
    std::printf("C cost: fm/fm/am arpeggio-strum-swells p99.9 %.3f ms worst %.3f ms; metal x3 strum-strum-swells p99.9 %.3f ms worst %.3f ms (every voice busy)\n", p1, w1, p2, w2);
    assert(p1 < 1.0 && p2 < 1.0 && w1 < 1.33);   /* the worst block alone for fm/fm/am: OS spikes reach any block (the old build too) */
    /* composition 3 (task 5): all seven relations at once - one of each across the three voices, every voice busy */
    double w3, p3; int o3;
    cost_of(R"(,"comp":{"seed":1,"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20,"lo":45,"hi":75},"v3":{"style":"arpeggio","rate":"16n","lo":55,"hi":70},"bass":{"mode":"off"},
        "motif":{"basis":"chord","bars":2,"notes":[{"deg":0,"start":0,"len":4},{"deg":2,"start":4,"len":4},{"deg":1,"start":8,"len":4},{"deg":4,"start":12,"len":4}]},
        "relations":[{"type":"canon","a":0,"b":2,"delay":8,"trans":4},{"type":"hetero","a":2,"b":1,"offset":30,"ornament":0.4},{"type":"hocket","a":2,"b":1,"c":0,"split":"alt"},
        {"type":"call","a":0,"b":2,"gap":2},{"type":"motion","a":0,"b":2,"motion":"contrary"},{"type":"unison","a":0,"b":1,"meet":"change"},{"type":"density","cap":8,"weight":[2,1,1]}]})", fm, w3, p3, &o3);
    std::printf("C cost: all seven relations at once (fm/fm/am) p99.9 %.3f ms worst %.3f ms, %d blocks over 1.5 ms\n", p3, w3, o3);
    assert(p3 < 1.0 && o3 <= 2);
    /* composition 4 (task 6): a 6-voice chorale on voice 2, glides on a trilled 16n melody (voice 1) and on an arpeggio, the walking bass */
    double w4, p4; int o4;
    cost_of(R"(,"comp":{"seed":1,"voice":{"role":"melody","lo":50,"hi":81,"orn":"trill","orn_every":2,"orn_speed":2,"glide":60},"sect":{"style":"chorale","restrike":"4n","voices":6,"voicing":"open","lo":40,"hi":84},
        "v3":{"style":"arpeggio","rate":"16n","lo":55,"hi":70,"glide":40,"orn":"grace","orn_prob":0.5},"bass":{"mode":"walk"},
        "motif":{"basis":"chord","bars":1,"notes":[{"deg":0,"start":0,"len":1},{"deg":2,"start":1,"len":1},{"deg":1,"start":2,"len":1},{"deg":4,"start":3,"len":1},{"deg":0,"start":4,"len":4},{"deg":2,"start":8,"len":2},{"deg":1,"start":10,"len":2},{"deg":3,"start":12,"len":4}]}})", fm, w4, p4, &o4);
    std::printf("C cost: a 6-voice chorale + glides + a trilled melody + a walking bass (fm/fm/am) p99.9 %.3f ms worst %.3f ms, %d blocks over 1.5 ms\n", p4, w4, o4);
    assert(p4 < 1.0 && o4 <= 2);
    int all = 0;
    for (const char *syn : { "fm", "formant", "metal" }) {
        double w, rd; int over; walk_cost(syn, w, over, rd); all += over;
        std::printf("C cost: %s x3 strum-strum-swells, morphs on, onsets moving - slowest block %.3f ms, %d over 1.5 ms; the patch read %.1f ms\n", syn, w, over, rd);
    }
    /* a block is 2.67 ms; 1.5 ms leaves the device its slack. Two blocks in 3 x 11250 for the OS (a spike lands anywhere) */
    assert(all <= 2);
}
/* a pool voice stops rendering only once its envelope is under -80 dB for good (Envelope::quiet): never while audible */
static void test_quiet() {
    struct C { double a, d, s, r, rel_at; } cs[4] = { { 0.004, 1.8, 0, 2.6, 0.3 }, { 0.004, 1.8, 0, 2.6, 5 }, { 0.5, 1.2, 0.6, 3.2, 1.0 }, { 0.012, 0.35, 0.18, 1.1, 0.1 } };
    double last = -300;
    for (const C &c : cs) {
        tone::Envelope e; e.init(48000); e.set(c.a, c.d, c.s, c.r, false, true);
        e.triggerAttack(0, 0.8); e.triggerRelease(c.rel_at);
        double from = -1;
        for (int k = 0; k < 12 * 375 && from < 0; k++) { const double t0 = k * 128 / 48000.0; if (e.quiet(t0, t0 + 128 / 48000.0)) from = t0; }
        assert(from > 0);
        double top = 0; for (double t = from; t < 12; t += 1 / 48000.0) top = std::fmax(top, std::fabs(e.sig.value(t)));
        assert(top <= 1e-4);
        last = std::fmax(last, 20 * std::log10(top + 1e-30));
    }
    std::printf("C quiet: a pool voice stops only under -80 dB (loudest after it stops %.0f dB)\n", last);
}

static void test_engine_zone() {
    /* a route with a zone override on point "z1": inside it, voice 1 is off */
    char route[8192]; std::snprintf(route, sizeof route, R"({"type":"Feature","geometry":{"type":"LineString","coordinates":[[29.0,41.0],[29.004,41.0]]},
        "properties":{"id":"r1","kind":"route","name":"R","patch":%s}})",
        R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"}],"bed":{"on":false},"zones":{"on":false},"voice":{"on":true,"synth":"fm"},"sect":{"on":false},"v3":{"on":false},"comp":{"voice":{"style":"arpeggio","rate":"16n"},"bass":{"mode":"off"},"over":{"zone":{"z1":{"voice":{"role":"off"}}}}}})");
    const char *pt = R"({"type":"Feature","geometry":{"type":"Point","coordinates":[29.003,41.0]},"properties":{"id":"z1","kind":"point","name":"Z","sound":{"zoneR":40}}})";
    auto level = [&](double lon) {
        fs_engine *e = fs_engine_create(48000, 128); fs_engine_upsert(e, route); fs_engine_upsert(e, pt);
        double ms = 0; long long n = 0;
        for (int b = 0; b < (int)(12 * 48000 / 128); b++) { if (b % 40 == 0) fs_engine_step(e, lon, 41.0); fs_engine_process(e, 128);
            if (b > 4 * 48000 / 128) { const float *l = fs_engine_out(e, 0); for (int i = 0; i < 128; i++) { ms += l[i] * l[i]; n++; } } }
        fs_engine_destroy(e); return 10 * std::log10(ms / n + 1e-30); };
    const double out = level(29.001), in = level(29.003);
    std::printf("C zone: outside the zone %.1f dB, inside (voice 1 off) %.1f dB\n", out, in);
    assert(out > -60 && in < out - 20);
}

/* Kerem 2026-10-19 (clicks and crackle in Pedal and Strum: the limiter working): each style as loud as Free, through the
   whole engine (route gain, mix, the -1 dBFS limiter), one voice sounding (voice 2), each synth at the page's defaults for
   its two controls. Chord notes share a note's power (1/sqrt n) and every style's velocities are scaled to Free's power
   (piece.cpp, "level match"). The route's echo and room are dry and its morphs off here: a held or repeated pitch rings
   the room's and the echo's combs (a pedal sat -5 to +5 dB by its pitch alone) and a note struck on every bar line meets a
   morph at one phase - colour the level match does not try to follow. Pluck's bursts are a few ms of pink noise, so each
   note's energy is a draw: it is measured over longer */
static double hd(const char *sy, int w) {     /* index.html SYNTH_PARAMS: picking a synth sets its two controls to these */
    static const struct { const char *n; double h, i; } D[] = { { "fm", 1, 4 }, { "am", 1.5, 3 }, { "duo", 1.5, 0.2 }, { "mono", 2, 3 }, { "simple", 0, 1.6 },
        { "pluck", 3200, 0.92 }, { "metal", 4.1, 1.2 }, { "membrane", 0.12, 3.2 }, { "wavetable", 0.35, 0.5 }, { "comb", 0.4, 0.5 }, { "formant", 0.5, 0.5 } };
    for (auto &d : D) if (!std::strcmp(d.n, sy)) return w ? d.i : d.h;
    return 0;
}
static const char *MOT = R"("motif":{"basis":"chord","notes":[{"deg":0,"start":0,"len":4},{"deg":2,"start":4,"len":4},{"deg":1,"start":8,"len":4},{"deg":4,"start":12,"len":4}]})";
/* the engine's output rms (dBFS) from 1 s, walking the route in `secs` with voice 2 alone on synth `sy`, style `style` ("": Free).
   Composition 4, Task 6: `v0` - voice 0 too, on the same synth with this comp (nullptr: off); `bass`: the bass's comp ("off");
   style == nullptr: voice 2 off */
static double level_patch(const char *sy, const char *style, double secs, double from_s = 1, const char *v0 = nullptr, const char *bass = R"({"mode":"off"})") {
    char patch[4096], route[8192];
    std::snprintf(patch, sizeof patch, R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"bed":{"on":false},"zones":{"on":false},
        "fx":{"delayWet":0,"revWet":0},"fx2":{"delayWet":0,"revWet":0},"fx3":{"delayWet":0,"revWet":0},"morph":{"on":false},
        "voice":{"on":%s,"synth":"%s","harm":%g,"index":%g},"sect":{"on":%s,"synth":"%s","harm":%g,"index":%g},"v3":{"on":false},"comp":{"bass":%s%s%s%s%s}})",
        v0 ? "true" : "false", sy, hd(sy, 0), hd(sy, 1), style ? "true" : "false", sy, hd(sy, 0), hd(sy, 1), bass,
        v0 ? R"(,"voice":)" : "", v0 ? v0 : "", style && *style ? R"(,"sect":)" : "", style && *style ? style : "");
    std::snprintf(route, sizeof route, R"({"type":"Feature","geometry":{"type":"LineString","coordinates":[[29.0,41.0],[29.004,41.0]]},"properties":{"id":"r1","kind":"route","name":"R","patch":%s}})", patch);
    fs_engine *e = fs_engine_create(48000, 128); fs_engine_upsert(e, route);
    const int blocks = (int)(secs * 48000 / 128); double s = 0; long long n = 0;
    for (int b = 0; b < blocks; b++) {
        if (b % 40 == 0) fs_engine_step(e, 29.0 + 0.004 * b / blocks, 41.0);
        fs_engine_process(e, 128);
        if (b >= (int)(from_s * 375)) { const float *l = fs_engine_out(e, 0); for (int i = 0; i < 128; i++) { s += (double)l[i] * l[i]; n++; } }
    }
    fs_engine_destroy(e); return 10 * std::log10(s / std::max(1LL, n) + 1e-30);
}
static double level_db(const char *sy, const char *style, double secs, double from_s = 1) { return level_patch(sy, style ? style : "", secs, from_s); }
/* tintinnabuli (voice 2) answering voice 0 (`lead`: its comp): its own power, the two voices' over voice 0's alone, as Free's level */
static double level_tin(const char *sy, const char *tin, const char *lead, double secs) {
    const double both = level_patch(sy, tin, secs, 1, lead), alone = level_patch(sy, nullptr, secs, 1, lead);
    return 10 * std::log10(std::max(1e-12, std::pow(10, both / 10) - std::pow(10, alone / 10)));
}
/* the dock's default rate (1/8) for each style, then the templates' (web/compose-model.js), their registers too */
static const char *const LEVEL_ST[][2] = {
        { "arp 8n", R"({"style":"arpeggio"})" }, { "pedal 8n", R"({"style":"pedal"})" }, { "strum 8n", R"({"style":"strum"})" },
        { "euclid 8n", R"({"style":"euclid"})" }, { "swells 8n", R"({"style":"swells"})" },
        { "arp 16n", R"({"style":"arpeggio","rate":"16n","lo":55,"hi":84})" },
        { "strum 2n", R"({"style":"strum","rate":"2n","tones":[0,1,2,3],"spread":50,"lo":50,"hi":74})" },
        { "pedal 1n", R"({"style":"pedal","rate":"1n","pedal":"fifth","lo":43,"hi":62})" },
        { "euclid 16n", R"({"style":"euclid","rate":"16n","pulses":3,"steps":8,"rot":2,"grid":[2,4],"lo":62,"hi":86})" },
        { "swells 1n", R"({"style":"swells","rate":"1n","len":1,"tones":[0,2,4]})" },
        { "swells 2n.", R"({"style":"swells","rate":"2n.","len":1,"tones":[1,3],"lo":60,"hi":84,"attack":0.6,"release":0.5})" } };
static const char *const LEVEL_SY[] = { "fm", "am", "duo", "mono", "simple", "pluck", "metal", "membrane", "wavetable", "comb", "formant" };
/* Composition 4, Task 6: the four new styles, each in the rate classes (16n, 8n, 4n, 2n+) it has - chorale's by its restrike;
   tintinnabuli and pointillist play no rate of their own (class 0 only) - as tools/levels.mjs measures them. `lead`: voice 0's
   comp when the style answers it (tintinnabuli) */
static const struct NewLevel { int st, c; const char *name, *j, *lead; } LEVEL_NEW[] = {
    { comp::OSTINATO, 0, "ostinato 16n", R"({"style":"ostinato","rate":"16n","grid":[0,2,4,2,0,2,4,2,0,2,4,2,0,2,4,2],"lo":55,"hi":84})", nullptr },
    { comp::OSTINATO, 1, "ostinato 8n", R"({"style":"ostinato"})", nullptr },
    { comp::OSTINATO, 2, "ostinato 4n transpose", R"({"style":"ostinato","rate":"4n","refit":"transpose"})", nullptr },
    { comp::OSTINATO, 3, "ostinato 2n", R"({"style":"ostinato","rate":"2n"})", nullptr },
    { comp::CHORALE, 0, "chorale 16n", R"({"style":"chorale","restrike":"16n","voices":3})", nullptr },
    { comp::CHORALE, 1, "chorale 8n", R"({"style":"chorale","restrike":"8n"})", nullptr },
    { comp::CHORALE, 2, "chorale 4n", R"({"style":"chorale","restrike":"4n","voicing":"open"})", nullptr },
    { comp::CHORALE, 3, "chorale 1n", R"({"style":"chorale"})", nullptr },
    { comp::CHORALE, 3, "chorale 2n 6 voices", R"({"style":"chorale","restrike":"2n","voices":6,"voicing":"drop2","lo":40,"hi":84})", nullptr },
    { comp::TINTINNABULI, 0, "tintinnabuli on Free", R"({"style":"tintinnabuli"})", "{}" },
    { comp::TINTINNABULI, 0, "tintinnabuli on arp", R"({"style":"tintinnabuli","tmode":"above"})", R"({"style":"arpeggio","rate":"8n"})" },
    { comp::POINTILLIST, 0, "pointillist", R"({"style":"pointillist"})", nullptr },
    { comp::POINTILLIST, 0, "pointillist dense", R"({"style":"pointillist","silence":[0.1,0.5],"plen":0.3,"lo":55,"hi":84})", nullptr } };
static double level_new(const char *sy, const NewLevel &c, double secs) {
    return c.lead ? level_tin(sy, c.j, c.lead, secs) : level_db(sy, c.j, secs);
}
static const char *const WALKS[3] = { R"({"mode":"walk"})", R"({"mode":"walk","wrate":"8n","approach":"scale"})", R"({"mode":"walk","wrate":"2n","approach":"fifth","before":2})" };
static void test_levels() {
    const auto &ST = LEVEL_ST; const auto &SY = LEVEL_SY;
    /* 2 dB on every synth. The gains are worked out from the envelope when the patch is read (a render of the synth, 50-350
       ms a style, would stall the web's audio thread); what the envelope misses - mono's filter envelope, comb's resonator,
       the formants' norm 120 ms behind the pitch, metal's highpass riding its envelope (up to 4.1 dB, measured 2026-10-19) -
       is measured offline into core/levels.hpp (Task 5: node tools/levels.mjs) */
    double worst = 0, over = -1; const char *ws = "", *wy = "";
    std::printf("C levels (style - Free, dB, voice 2):");
    for (const char *sy : SY) {
        const bool pl = !std::strcmp(sy, "pluck");
        const double fr = level_db(sy, "", pl ? 61 : 41), secs = pl ? 31 : 9;   /* Free's sparse line over its whole walk */
        std::printf("\n  %-9s free %5.1f dBFS", sy, fr);
        double mine = 0;
        for (auto &st : ST) {
            const double d = level_db(sy, st[1], secs) - fr; std::printf(" %+.1f", d);
            if (std::fabs(d) > std::fabs(worst)) { worst = d; ws = st[0]; wy = sy; }
            if (std::fabs(d) > std::fabs(mine)) mine = d;
            over = std::max(over, std::fabs(d) - 2.0);
        }
        for (auto &c : LEVEL_NEW) {   /* Task 6: the new styles */
            const double d = level_new(sy, c, secs) - fr; std::printf(" %s %+.1f", c.name, d);
            if (std::fabs(d) > std::fabs(worst)) { worst = d; ws = c.name; wy = sy; }
            if (std::fabs(d) > std::fabs(mine)) mine = d;
            over = std::max(over, std::fabs(d) - 2.0);
        }
        {   /* a melody voice too (Task 5: formant's sat +2.3 before the table) */
            const std::string mel = std::string(R"({"role":"melody","lo":50,"hi":81}, )") + MOT;
            const double d = level_db(sy, mel.c_str(), secs) - fr; std::printf(" mel %+.1f", d);
            if (std::fabs(d) > std::fabs(worst)) { worst = d; ws = "melody"; wy = sy; }
            if (std::fabs(d) > std::fabs(mine)) mine = d;
            over = std::max(over, std::fabs(d) - 2.0);
        }
        std::printf("  worst %+.1f", mine);
    }
    std::printf("\nC levels: the furthest from Free %+.1f dB (%s %s); every synth within 2 dB\n", worst, wy, ws);
    assert(over <= 0);
}
/* Task 6: the walking bass at the level of the held root (the voice's own synth, voice 0 silent, nothing else sounding), at the
   default wrate, 8n and 2n, each approach */
static void test_walk_level() {
    double worst = 0; const char *wy = "", *wm = "";
    std::printf("C walk level (walk - hold, dB):");
    for (const char *sy : LEVEL_SY) {
        const bool pl = !std::strcmp(sy, "pluck");
        const double secs = pl ? 31 : 12, hold = level_patch(sy, nullptr, secs, 1, R"({"role":"off"})", R"({"mode":"hold"})");
        std::printf("\n  %-9s hold %5.1f dBFS", sy, hold);
        for (const char *w : WALKS) {
            const double d = level_patch(sy, nullptr, secs, 1, R"({"role":"off"})", w) - hold; std::printf(" %+.1f", d);
            if (std::fabs(d) > std::fabs(worst)) { worst = d; wy = sy; wm = w; }
        }
    }
    std::printf("\nC walk level: the furthest from hold %+.1f dB (%s %s)\n", worst, wy, wm);
    assert(std::fabs(worst) <= 2);
}
/* Task 6: an ornamented voice as loud as the plain one - the extra notes (a grace, a trill's alternation, a mordent) are in the solve */
static void test_ornament_level() {
    double worst = 0, wtol = 2; const char *wy = "", *wo = "";
    std::printf("C ornament level (ornamented - plain, dB, voice 2):");
    for (const char *sy : LEVEL_SY) {
        const bool pl = !std::strcmp(sy, "pluck"); const double secs = pl ? 31 : 9;
        const std::string mel = std::string(R"({"role":"melody","lo":50,"hi":81)"), tail = std::string("}, ") + MOT;
        const double pm = level_db(sy, (mel + tail).c_str(), secs), pa = level_db(sy, R"({"style":"arpeggio","rate":"8n"})", secs);
        std::printf("\n  %-9s", sy);
        /* tol: orn_speed 2 (a trill of 39 ms notes, the style's fastest) is held to 4 dB: the envelope's power model reads such notes 2-4 dB off, signed by the synth */
        struct { const char *n, *o; bool m; double tol; } C[] = { { "melody grace", R"(,"orn":"grace","orn_every":1)", true, 2 }, { "melody trill", R"(,"orn":"trill","orn_every":1)", true, 2 },
            { "melody mordent", R"(,"orn":"mordent","orn_every":2)", true, 2 }, { "melody trill 16th", R"(,"orn":"trill","orn_every":1,"orn_speed":2)", true, 4 },
            { "arp trill", R"(,"orn":"trill","orn_every":2)", false, 2 }, { "arp grace", R"(,"orn":"grace","orn_prob":0.6)", false, 2 } };
        for (auto &c : C) {
            const std::string j = c.m ? mel + c.o + tail : std::string(R"({"style":"arpeggio","rate":"8n")") + c.o + "}";
            const double d = level_db(sy, j.c_str(), secs) - (c.m ? pm : pa); std::printf(" %+.1f", d);
            if (std::fabs(d) - c.tol > std::fabs(worst) - wtol) { worst = d; wy = sy; wo = c.n; wtol = c.tol; }
        }
    }
    std::printf("\nC ornament level: the furthest beyond its tolerance %+.1f dB (%s %s)\n", worst, wy, wo);
    assert(std::fabs(worst) <= wtol);
}

/* final review I1: a melody voice with no motif plays as Free (the dock says so), whatever style it holds - Generate's
   Arpeggio included: its notes are the same route's with the voice's style Free */
static void test_empty_motif() {
    const Log a = render(R"(,"comp":{"voice":{"role":"melody","style":"arpeggio","rate":"16n"}})", 20),
              f = render(R"(,"comp":{"voice":{"role":"melody","style":"free"}})", 20);
    Log a1, f1;
    for (size_t i = 0; i < a.f.size(); i++) if (a.role[i] == 1) { a1.f.push_back(a.f[i]); a1.t.push_back(a.t[i]); a1.d.push_back(a.d[i]); a1.role.push_back(1); }
    for (size_t i = 0; i < f.f.size(); i++) if (f.role[i] == 1) { f1.f.push_back(f.f[i]); f1.t.push_back(f.t[i]); f1.d.push_back(f.d[i]); f1.role.push_back(1); }
    std::printf("C empty motif: melody + arpeggio %zu notes, melody + free %zu; identical %d\n", a1.f.size(), f1.f.size(), (int)same(a1, f1));
    assert(f1.f.size() > 5 && same(a1, f1));
}
/* final review M2: the melody's gain is solved over the progression's chords, each with its own chain step - a fragment of
   one note on chord 0 left chords 1..3 (repeat, four notes) several dB loud */
static void test_melody_gain_chain() {
    for (const char *sy : { "fm", "am" }) {
        const double fr = level_db(sy, "", 41);
        const std::string mel = std::string(R"({"role":"melody","lo":50,"hi":81}, )") + MOT + R"(, "chain":[{"op":"fragment","arg":1,"from":0,"to":0}])";
        const double d = level_db(sy, mel.c_str(), 20, 8) - fr;   /* chord 1 on from bar 3 (7.5 s) of a 20 s walk */
        std::printf("C melody gain, fragment 1 on chord 0: %s chords 1..3 %+.1f dB from Free\n", sy, d);
        assert(std::fabs(d) <= 2);
    }
}

/* Kerem 2026-10-19 (clicks in Pedal and Strum): a retrigger must not click. Voice 2 alone, Pedal or Strum at 1/8 on fm, am
   and pluck, silent through chord 1 (an override), so chord 2's first strike is a clean attack - in silence, the same synth,
   pitch and velocity as what follows. For each strike after it in chord 2: the high band (x minus a 2-pole 2.5 kHz low-pass)
   as it starts, over what it was just before, against the clean attack's, per unit of velocity. A pedal re-strikes its
   ringing note on a one-voice synth; a strum's chord voices are taken again while they ring */
struct Onsets { std::vector<float> hf; std::vector<double> t, vel, f; };
static void onv(void *p, int role, double f, double, double t, double vel) { if (role == 2) { Onsets *o = (Onsets *)p; o->t.push_back(t); o->vel.push_back(vel); o->f.push_back(f); } }
static Onsets onset_run(const char *sy, const char *st) {
    char patch[4096];
    std::snprintf(patch, sizeof patch, R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"bed":{"on":false},"zones":{"on":false},
        "fx":{"delayWet":0,"revWet":0},"fx2":{"delayWet":0,"revWet":0},"fx3":{"delayWet":0,"revWet":0},"morph":{"on":false},
        "voice":{"on":false},"sect":{"on":true,"synth":"%s","harm":%g,"index":%g},"v3":{"on":false},
        "comp":{"bars":"repeat","bass":{"mode":"off"},"sect":%s,"over":{"chord":{"0":{"sect":{"role":"off"}}}}}})", sy, hd(sy, 0), hd(sy, 1), st);
    unsigned seed = 11; Onsets o; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, onv, &o);
    const int r = fs_piece_add_route(pc, patch); const int blocks = (int)(24 * 48000 / 128);
    std::vector<float> x; x.reserve(blocks * 128);
    for (int b = 0; b < blocks; b++) { fs_piece_walk(pc, r, (double)b / blocks, 0); fs_process(pc, 128); const float *out = fs_out(pc, 0); x.insert(x.end(), out, out + 128); }
    fs_destroy(pc);
    const double a = std::exp(-2 * 3.141592653589793 * 2500 / 48000.0); double y1 = 0, y2 = 0;
    o.hf.resize(x.size());
    for (size_t i = 0; i < x.size(); i++) { y1 = (1 - a) * x[i] + a * y1; y2 = (1 - a) * y1 + a * y2; o.hf[i] = (float)std::fabs(x[i] - y2); }
    return o;
}
/* the high band over note k's first 15 ms (a stolen voice's fade, up to 12 ms, then its attack; a pluck's comb speaks a
   period late, so its period too): its peak, and its rise over the 3 ms before (a ringing note's own highs are not a
   click). A fade shorter than the note's period cut it (a 3 ms one: x1.08-1.10 here, over a clean attack) */
static double onset_peak(const Onsets &o, size_t k, bool pluck, bool rise) {
    const long long i = (long long)std::llround(o.t[k] * 48000), W = 720 + (pluck ? (long long)(48000 / o.f[k]) : 0), n = (long long)o.hf.size();
    auto peak = [&](long long i0, long long i1) { float m = 0; for (long long j = std::max(0LL, i0); j < std::min(n, i1); j++) m = std::max(m, o.hf[j]); return (double)m; };
    return peak(i, i + W) - (rise ? peak(i - 144, i) : 0);
}
/* "bars":"repeat" here: the clean attacks are chord 2's first strum, an up strum with its accent (+0.12) on the lowest note; the
   develop mode's odd bars strum down, the accent on the highest, so the lowest struck unaccented reads x1.76 against an accented
   reference (velocity does not scale the highs linearly) - no retrigger, a reference of another accent. A down strum is measured
   here on its own, against its own first strum. */
static void test_onsets() {
    double worst = 0, plw = 0; const char *wsy = "", *wst = "";
    for (const char *sy : { "fm", "am", "pluck" }) for (const char *st : { R"({"style":"pedal"})", R"({"style":"strum"})", R"({"style":"strum","lo":36,"hi":60})", R"({"style":"strum","dir":"down"})" }) {
        const Onsets o = onset_run(sy, st);
        assert(!o.t.empty() && o.t[0] > 3.9);                   /* chord 1 silent */
        const bool pl = !std::strcmp(sy, "pluck");
        const double end = o.t[0] + 5;
        /* the clean attacks: chord 2's first strike, each of its tones on a voice silent until then - their highs per unit
           of velocity, a pitch each (a higher note of a bright synth is brighter, struck clean or not) */
        std::vector<double> cf, cl; size_t k = 0;
        for (; k < o.t.size() && o.t[k] < o.t[0] + 0.25; k++) { cf.push_back(o.f[k]); cl.push_back(onset_peak(o, k, pl, false) / o.vel[k]); assert(cl.back() > 0); }
        if (pl) {   /* a pluck's burst is a few ms of pink noise from a random point: one draw is no measure - its clean attack is
                       the brightest of a run of short notes, each rung out (a pedal a beat) */
            const Onsets a = onset_run(sy, R"({"style":"pedal","rate":"4n","len":0.05})"); double top = 0;
            for (size_t j = 0; j < a.t.size(); j++) top = std::max(top, onset_peak(a, j, true, true) / a.vel[j]);
            for (double &c : cl) c = std::max(c, top);
        }
        double most = 0; int n = 0;
        for (; k < o.t.size() && o.t[k] < end; k++) {
            size_t c = 0; while (c < cf.size() && cf[c] != o.f[k]) c++;
            if (c == cf.size()) break;                           /* a pitch chord 2 has not: chord 3 */
            most = std::max(most, onset_peak(o, k, pl, true) / o.vel[k] / cl[c]); n++;
        }
        std::printf("C onsets: %s %s - %d strikes after the clean ones, the largest rise in the highs x%.2f its pitch's clean attack\n", sy, st, n, most);
        assert(n >= 8);
        if (!pl && most > worst) { worst = most; wsy = sy; wst = st; }
        if (pl) plw = std::max(plw, most);
    }
    std::printf("C onsets: no retrigger past a clean attack (largest x%.2f, %s %s; pluck x%.2f)\n", worst, wsy, wst, plw);
    /* pluck is no envelope (nothing to fade): each strike is a fresh few ms of pink noise, its highs a draw - x1.6 */
    assert(worst <= 1.0 && plw <= 1.6);
}

static void test_motif_parse() {
    const char *J = R"({"comp":{"voice":{"role":"melody"},
      "motif":{"basis":"chord","bars":1,"notes":[{"deg":0,"start":0,"len":4},{"deg":2,"start":4,"len":4},{"deg":1,"oct":1,"start":8,"len":2,"acc":100},{"deg":4,"start":12,"len":8}]},
      "chain":[{"op":"repeat","from":0,"to":1},{"op":"seq","arg":2,"from":2,"to":3},{"op":"cadence","cad":"half","others":"stop","from":3,"to":3},
               {"op":"bogus","from":4,"to":5},{"op":"repeat","from":9,"to":2},{"op":"invert","from":70,"to":80}]}})";
    Json j = Json::parse(J); comp::Cfg c; comp::comp_of(j.get("comp"), c);
    assert(c.on && c.v[0].role == comp::MELODY && (c.v[0].mask & comp::F_ROLE));
    assert(c.motif.n == 4 && c.motif.basis == comp::CHORD_DEG && c.motif.bars == 1);
    assert(c.motif.note[2].deg == 1 && c.motif.note[2].oct == 1 && c.motif.note[2].acc == 100 && c.motif.note[2].len == 2);
    assert(c.motif.note[3].start == 12 && c.motif.note[3].len == 4);       /* clipped to the bar: 12 + 4 = 16 */
    assert(c.nchain == 3);                                                   /* bogus op, from > to, out of range: dropped */
    assert(c.chain[1].op == comp::OP_SEQ && c.chain[1].arg == 2 && c.chain[2].cad == comp::CAD_HALF && c.chain[2].others == comp::OTH_STOP);
    /* more than 8 notes: the first 8; a note starting past the motif: dropped */
    Json k = Json::parse(R"({"comp":{"motif":{"bars":1,"notes":[{"start":0},{"start":1},{"start":2},{"start":3},{"start":4},{"start":5},{"start":6},{"start":16},{"start":7},{"start":8}]}}})");
    comp::Cfg d; comp::comp_of(k.get("comp"), d);
    assert(d.motif.n == 8 && d.motif.note[7].start == 7);
    /* from/to rounded before they are checked: 63.6 -> 64 is past the chords, dropped */
    Json r = Json::parse(R"({"comp":{"chain":[{"op":"repeat","from":63.6,"to":63.7},{"op":"repeat","from":62.6,"to":62.7}]}})");
    comp::Cfg e; comp::comp_of(r.get("comp"), e);
    assert(e.nchain == 1 && e.chain[0].from == 63 && e.chain[0].to == 63);
    std::printf("C motif parse: 4 notes (one clipped to the bar), 3 of 6 chain steps kept, melody role\n");
}

static void test_relations_parse() {
    const char *J = R"({"comp":{"relations":[
      {"type":"canon","a":0,"b":2,"from":1,"to":5,"zone":"zA","delay":12,"trans":-3,"transform":"retro"},
      {"type":"call","a":2,"b":1,"source":"mirror","gap":4,"trigger":"enter"},
      {"type":"hocket","a":0,"b":1,"c":2,"split":"mask","every":9,"mask":"x..x.x..x......xx"},
      {"type":"hetero","a":1,"b":0,"offset":200,"ornament":0.4},
      {"type":"motion","a":0,"b":1,"motion":"par6","strength":0.5},
      {"type":"unison","a":0,"b":2,"meet":"never","octave":"octave"},
      {"type":"density","a":0,"b":1,"c":2,"cap":99,"weight":[4,0,9]},
      {"type":"canon","a":1,"b":1},
      {"type":"bogus","a":0,"b":1},
      {"type":"canon","a":0,"b":1,"from":9,"to":2},
      {"type":"canon","a":0,"b":1,"from":63.6,"to":63.7},
      {"type":"canon","a":0,"b":1,"from":62.6,"to":62.7,"delay":0}]}})";
    Json j = Json::parse(J); comp::Cfg c; comp::comp_of(j.get("comp"), c);
    assert(c.nrel == 8);                    /* a == b, unknown type, from > to, 63.6 -> 64 out of range: dropped */
    const comp::Relation &k = c.rel[0];
    assert(k.type == comp::R_CANON && k.a == 0 && k.b == 2 && k.c == 255 && k.from == 1 && k.to == 5 && k.zone == comp::id_hash("zA"));
    assert(k.delay16 == 12 && k.trans == -3 && k.transform == comp::T_RETRO);
    const comp::Relation &l = c.rel[1];
    assert(l.type == comp::R_CALL && l.source == comp::A_MIRROR && l.gap16 == 4 && l.on_enter == 1 && l.zone == 0 && l.from == 0 && l.to == comp::NCHORD - 1);
    const comp::Relation &h = c.rel[2];
    assert(h.type == comp::R_HOCKET && h.c == 2 && h.split == comp::S_MASK && h.every == 4 && h.mask == (1u | 8u | 32u | 256u | 0x8000u));
    const comp::Relation &e = c.rel[3];
    assert(e.type == comp::R_HETERO && e.a == 1 && e.b == 0 && e.offset_ms == 120 && std::fabs(e.ornament - 0.4f) < 1e-6f);
    const comp::Relation &m = c.rel[4];
    assert(m.type == comp::R_MOTION && m.motion == comp::M_PAR6 && m.strength == 0.5f);
    const comp::Relation &u = c.rel[5];
    assert(u.type == comp::R_UNISON && u.meet == comp::U_NEVER && u.octave == 1);
    const comp::Relation &d = c.rel[6];
    assert(d.type == comp::R_DENSITY && d.c == 2 && d.cap == 32 && d.weight[0] == 4 && d.weight[1] == 0 && d.weight[2] == 4);
    assert(c.rel[7].from == 63 && c.rel[7].to == 63 && c.rel[7].delay16 == 1);
    /* in force: span and zone */
    int out[comp::REL_MAX]; const uint64_t zA = comp::id_hash("zA"), zB = comp::id_hash("zB");
    int n = comp::relations_in_force(c, 3, nullptr, 0, out);
    assert(n == 6 && out[0] == 1 && out[1] == 2 && out[5] == 6);       /* not 0 (zone zA), not 7 (chord 63) */
    n = comp::relations_in_force(c, 3, &zB, 1, out); assert(n == 6);
    n = comp::relations_in_force(c, 3, &zA, 1, out); assert(n == 7 && out[0] == 0);
    n = comp::relations_in_force(c, 0, &zA, 1, out); assert(n == 6 && out[0] == 1);   /* chord 0: before rel 0's span */
    n = comp::relations_in_force(c, 63, nullptr, 0, out); assert(n == 7 && out[6] == 7);
    Json q = Json::parse(R"({"comp":{}})"); comp::Cfg z; comp::comp_of(q.get("comp"), z); assert(z.nrel == 0);
    { Json v = Json::parse(R"({"comp":{"relations":[{"type":"canon","a":5,"b":0},{"type":"canon","a":0,"b":-1},{"type":"hocket","a":0,"b":1,"c":1},{"type":"hocket","a":0,"b":1,"c":7}]}})");
      comp::Cfg y; comp::comp_of(v.get("comp"), y);
      assert(y.nrel == 2 && y.rel[0].c == 255 && y.rel[1].c == 255); }   /* a voice past 0..2 drops the relation; a bad or repeated c is ignored */
    std::string many = R"({"comp":{"relations":[)";
    for (int i = 0; i < 13; i++) many += std::string(i ? "," : "") + R"({"type":"unison","a":0,"b":1,"cap":)" + std::to_string(i + 1) + "}";
    Json mj = Json::parse((many + "]}}").c_str()); comp::Cfg w; comp::comp_of(mj.get("comp"), w);
    assert(w.nrel == comp::REL_MAX);                                    /* the 13th valid entry dropped */
    std::printf("C relations parse: 8 of 12 entries kept in order, fields clamped, span/zone filter, cap %d\n", comp::REL_MAX);
}

/* D minor 7 (key 50), the walk's first chord for >= 2 bars: a 4-note chord-degree motif root-5th-3rd-9th, each a quarter */
static std::string melody(const char *chain, const char *extra = "") {
    char b[2048]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"role":"melody","lo":50,"hi":81},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":%s,"bars":"repeat"%s})", MOT, chain, extra);
    return b;
}
static void test_melody() {
    /* repeat: D (50) A (57) F (53) and the 9th of a 4-tone chord = degree 4 -> root an octave up (62) on the quarters of bar 0 */
    const Log l = render(melody("[]"), 6);
    std::vector<int> n = bar_notes(l, 1, 0);
    std::printf("C melody repeat bar 0:"); for (int m : n) std::printf(" %d", m); std::printf("\n");
    assert(n.size() == 4 && n[0] == 50 && n[1] == 57 && n[2] == 53 && n[3] == 62);
    /* sequence +1 degree on chord 0: 3rd 7th 5th, root+octave+1 -> F C A (53 60 57) and degree 5 -> 3rd up an octave (65) */
    const Log s = render(melody(R"([{"op":"seq","arg":1,"from":0,"to":3}])"), 6);
    n = bar_notes(s, 1, 0); assert(n.size() == 4 && n[0] == 53 && n[1] == 60 && n[2] == 57 && n[3] == 65);
    /* retrograde: 9th, 3rd, 5th, root in time order */
    const Log r = render(melody(R"([{"op":"retro","from":0,"to":3}])"), 6);
    n = bar_notes(r, 1, 0); assert(n.size() == 4 && n[0] == 62 && n[1] == 53 && n[2] == 57 && n[3] == 50);
    /* fragment 2: the first two notes only */
    const Log f = render(melody(R"([{"op":"fragment","arg":2,"from":0,"to":3}])"), 6);
    n = bar_notes(f, 1, 0); assert(n.size() == 2 && n[0] == 50 && n[1] == 57);
    /* diminish: 8 notes in the bar (the halved motif twice) */
    const Log d = render(melody(R"([{"op":"diminish","from":0,"to":3}])"), 6);
    assert(bar_notes(d, 1, 0).size() == 8);
    /* augment: 2 notes in bar 0, the next 2 in bar 1 */
    const Log a = render(melody(R"([{"op":"augment","from":0,"to":3}])"), 12);
    assert(bar_notes(a, 1, 0).size() == 2 && bar_notes(a, 1, 1).size() == 2);
    /* a triad never silences the 9th (Review Focus 3): every motif note sounds on every bar of a 40 s walk */
    const Log t = render(melody("[]"), 40);
    int bars = 0, short_bars = 0; for (int b = 0; b < 15; b++) { bars++; if (bar_notes(t, 1, b).size() != 4) short_bars++; }
    assert(short_bars == 0);
    /* invert around the root: degrees 0 -2 -1 -4 -> A and C below, folded up into the register: D A C D */
    const Log iv = render(melody(R"([{"op":"invert","from":0,"to":3}])"), 6);
    n = bar_notes(iv, 1, 0); assert(n.size() == 4 && n[0] == 50 && n[1] == 57 && n[2] == 60 && n[3] == 50);
    /* one note per start (a mono voice's second would cut the first): diminishing starts 0 and 1 lands both on 0, the later kept */
    { Json j = Json::parse(R"({"motif":{"notes":[{"deg":0,"start":0,"len":4},{"deg":2,"start":1,"len":4}]},"chain":[{"op":"diminish","from":0,"to":0}]})");
      comp::Cfg c; comp::comp_of(&j, c); comp::Phrase ph; comp::motif_step(c, 0, ph);
      assert(ph.n == 2 && ph.note[0].start == 0 && ph.note[0].deg == 2 && ph.note[1].start == 8 && ph.note[1].deg == 2); }
    /* the phrase counts its bars from where its chain step starts (here chord 1, bar 3 of a 20 s walk), not the route's start:
       augmented, its first bar plays the motif's first two notes - G and D of G maj7 (55 62), then B and the root up (59 67) */
    const Log ao = render(melody(R"([{"op":"augment","from":1,"to":1}])"), 20);
    n = bar_notes(ao, 1, 3); std::vector<int> n4 = bar_notes(ao, 1, 4);
    std::printf("C melody augment from bar 3:"); for (int m : n) std::printf(" %d", m); std::printf(" |"); for (int m : n4) std::printf(" %d", m); std::printf("\n");
    assert(n.size() == 2 && n[0] == 55 && n[1] == 62 && n4.size() == 2 && n4[0] == 59 && n4[1] == 67);
    /* the scale basis: D minor (an m7 first chord: aeolian) degrees 0 1 2 6 -> D E F C */
    const Log sc = render(R"(,"comp":{"voice":{"role":"melody","lo":50,"hi":81},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"},"motif":{"basis":"scale","notes":[{"deg":0,"start":0},{"deg":1,"start":4},{"deg":2,"start":8},{"deg":6,"start":12}]},"chain":[]})", 6);
    n = bar_notes(sc, 1, 0); assert(n.size() == 4 && n[0] == 50 && n[1] == 52 && n[2] == 53 && n[3] == 60);
    std::printf("C melody: repeat / seq +1 / invert / retro / fragment 2 / diminish (one note a start) / augment from its step's first bar; the scale's degrees too\n");
}
static void test_cadence() {
    /* a one-chord-step cadence on chord 0, full: the last note is the key's tonic D (50 or 62 in range), held to the bar's end */
    const Log c = render(melody(R"([{"op":"cadence","cad":"full","from":0,"to":0}])"), 6);
    std::vector<int> n = bar_notes(c, 1, 0); assert(!n.empty() && (n.back() % 12) == (50 % 12));
    const Log h = render(melody(R"([{"op":"cadence","cad":"half","from":0,"to":0}])"), 6);
    n = bar_notes(h, 1, 0); assert(!n.empty() && (n.back() % 12) == (57 % 12));          /* A, the key's 5th */
    const Log dc = render(melody(R"([{"op":"cadence","cad":"deceptive","from":0,"to":0}])"), 6);
    n = bar_notes(dc, 1, 0); assert(!n.empty() && (n.back() % 12) == (58 % 12));           /* B flat, D minor's 6th */
    /* strength scales the cadence note's velocity by 0.5 + 0.5 x strength; the other notes as they were */
    { const Log s1 = render(melody(R"([{"op":"cadence","cad":"full","others":"hold","strength":1,"from":0,"to":0}])"), 6),
                s5 = render(melody(R"([{"op":"cadence","cad":"full","others":"hold","strength":0.5,"from":0,"to":0}])"), 6);
      std::vector<double> v1, v5; for (size_t i = 0; i < s1.f.size(); i++) if (s1.role[i] == 1 && s1.t[i] < 2.5 - 1e-6) v1.push_back(s1.v[i]);
      for (size_t i = 0; i < s5.f.size(); i++) if (s5.role[i] == 1 && s5.t[i] < 2.5 - 1e-6) v5.push_back(s5.v[i]);
      assert(v1.size() == 4 && v5.size() == 4 && v1[0] < 1 && std::fabs(v5[0] - v1[0]) < 1e-9 && std::fabs(v5[3] / v1[3] - 0.75) < 1e-9); }
    /* strength 0.5: the chance is drawn once a chord - a 3-bar last chord (bars 0-2 of a 20 s walk) stops voice 2 on all its
       bars or none, and some seed of eight goes each way */
    { int stopped = 0, played = 0;
      for (int sd = 1; sd <= 8; sd++) {
          char b[2048]; std::snprintf(b, sizeof b, R"(,"comp":{"seed":%d,"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"strum","rate":"4n"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":[{"op":"cadence","cad":"full","others":"stop","strength":0.5,"from":0,"to":0}]})", sd, MOT);
          const Log l = render(b, 20); const bool e0 = bar_notes(l, 2, 0).empty(), e1 = bar_notes(l, 2, 1).empty(), e2 = bar_notes(l, 2, 2).empty();
          assert(e0 == e1 && e1 == e2); (e0 ? stopped : played)++;
      }
      assert(stopped > 0 && played > 0); }
    /* others "stop": with voice 2 strumming, voice 2 is silent on the cadence chord's bars */
    char b[2048]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"strum","rate":"4n"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":[{"op":"cadence","cad":"full","others":"stop","from":0,"to":0}]})", MOT);
    const Log s = render(b, 6);
    assert(bar_notes(s, 2, 0).empty() && !bar_notes(s, 1, 0).empty());
    /* others "thin": voice 2 arpeggiating in sixteenths keeps only its first note of the cadence chord's bar */
    std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"arpeggio","rate":"16n"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":[{"op":"cadence","cad":"full","others":"thin","from":0,"to":0}]})", MOT);
    const Log th = render(b, 6);
    assert(bar_notes(th, 2, 0).size() == 1);
    std::printf("C cadence: full ends on the tonic, half on the 5th, deceptive on the 6th; strength 0.5 -> x0.75 velocity, drawn once a chord; others stop / thin\n");
}
static void test_melody_change_at_bar() {
    /* Review Focus 4: the motif replaced mid-bar via fs_piece_set_route takes effect at the next bar line, no note longer than its bar */
    Log l = render(melody("[]"), 6);
    for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1) assert(l.d[i] <= 2.5 + 1e-6);
    /* the chain changed 1 s into bar 0 (repeat -> seq +2): bar 0 keeps the old phrase, bar 1 (still chord 0) plays the new -
       D minor 7's 5th, 9th (root up), 7th, and degree 6 (the 5th up): 57 62 60 69 */
    char a[8192], b[8192]; std::snprintf(a, sizeof a, ROUTE, melody("[]").c_str()); std::snprintf(b, sizeof b, ROUTE, melody(R"([{"op":"seq","arg":2,"from":0,"to":3}])").c_str());
    unsigned sd = 11; Log m;
    fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &sd, lg, &m);
    const int r = fs_piece_add_route(pc, a); const int blocks = (int)(20 * 48000 / 128);
    for (int k = 0; k < blocks; k++) { fs_piece_walk(pc, r, (double)k / blocks, 0); if (k == 375) fs_piece_set_route(pc, r, b); fs_process(pc, 128); }
    fs_destroy(pc);
    std::vector<int> n0 = bar_notes(m, 1, 0), n1 = bar_notes(m, 1, 1);
    assert(n0.size() == 4 && n0[0] == 50 && n0[1] == 57 && n0[2] == 53 && n0[3] == 62);
    assert(n1.size() == 4 && n1[0] == 57 && n1[1] == 62 && n1[2] == 60 && n1[3] == 69);
    std::printf("C melody: no note outlasts its bar; a chain changed mid-bar plays from the next bar line\n");
}

static void test_swell_to_melody() {
    /* Swells at the route, the melody on chord 1 (bars 3-4 of a 20 s walk): the melody plays with the voice's own envelope - its
       level 100 ms into bar 4's note is the level of a voice that was the melody all along */
    /* one note a bar, its tail gone before the next: the meter (~0.1 s) reads the note's own rise */
    static const char *ONE = R"("motif":{"notes":[{"deg":0,"start":0,"len":4}]})";
    { double lv[2];
      for (int run = 0; run < 2; run++) {
          char cm[2048], buf[8192];
          std::snprintf(cm, sizeof cm, run ? R"(,"comp":{"voice":{"role":"off"},"sect":{"style":"swells","rate":"1n","lo":50,"hi":81},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"over":{"chord":{"1":{"sect":{"role":"melody"}}}}})"
                                           : R"(,"comp":{"voice":{"role":"off"},"sect":{"role":"melody","lo":50,"hi":81},"v3":{"role":"off"},"bass":{"mode":"off"},%s})", ONE);
          std::snprintf(buf, sizeof buf, ROUTE, cm);
          unsigned sd = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &sd, nullptr, nullptr);
          const int r = fs_piece_add_route(pc, buf); const int blocks = (int)(20 * 48000 / 128); float rl[3 * 8];
          for (int k = 0; k < blocks; k++) { fs_piece_walk(pc, r, (double)k / blocks, 0); fs_process(pc, 128);
              if (k == (int)(10.1 * 48000 / 128)) { fs_piece_roles(pc, rl, 6); lv[run] = rl[8]; } }
          fs_destroy(pc);
      }
      std::printf("C swells to melody: the Second voice 100 ms into a note %.1f dB, the melody all along %.1f dB\n", lv[1], lv[0]);
      assert(std::fabs(lv[1] - lv[0]) < 3); }
}
static void test_chord_past_16() {
    std::string prog = "["; for (int i = 0; i < 20; i++) prog += std::string(i ? "," : "") + (i % 2 ? R"({"r":5,"q":"maj7"})" : R"({"r":0,"q":"m7"})"); prog += "]";
    char route[4096]; std::snprintf(route, sizeof route, R"({"version":17,"tempo":96,"key":50,"prog":%s,"voice":{"on":true,"synth":"fm"},"sect":{"on":false},"v3":{"on":false},"zones":{"on":false},"bed":{"on":false},"comp":{"voice":{"style":"arpeggio","rate":"16n"},"bass":{"mode":"off"},"over":{"chord":{"18":{"voice":{"style":"pedal","rate":"4n","pedal":"root"}}}}}})", prog.c_str());
    unsigned seed = 11; Log l; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, lg, &l);
    const int r = fs_piece_add_route(pc, route); const double secs = 120; const int blocks = (int)(secs * 48000 / 128);
    for (int b = 0; b < blocks; b++) { fs_piece_walk(pc, r, (double)b / blocks, 0); fs_process(pc, 128); }
    fs_destroy(pc);
    const double c0 = secs * 18 / 20 + 3, c1 = secs * 19 / 20 - 1;     /* well inside chord 18's stretch */
    std::set<int> p; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && l.t[i] > c0 && l.t[i] < c1) p.insert((int)std::lround(midi(l.f[i])));
    assert(p.size() == 1);
    std::printf("C chord 19 of 20 obeys its own override (NCHORD %d)\n", comp::NCHORD);
}
/* Task 4: the patch read (comp_gains runs in it; the web reads it on the audio thread, between blocks) of a 64-chord route
   with every chord overridden, on fm / formant / metal: fs_piece_set_route's worst under 1 ms, and an edit of one chord's
   style (what a setter sends) too. A cold read (a new piece: nothing worked out yet) is reported */
static void test_patch_read_cost() {
    double worst = 0, edit = 0, cold = 0;
    auto ms = [](std::chrono::steady_clock::time_point t0) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    /* Task 6: the new styles among the overrides (chord 7 stays swells), every fourth chord's voice ornamented */
    static const char *const OV[10] = { "strum", "arpeggio", "pedal", "euclid", "ostinato", "chorale", "tintinnabuli", "swells", "pointillist", "arpeggio" };
    for (const char *sy : { "fm", "formant", "metal" }) {
        std::string prog = "[", over = "{"; for (int i = 0; i < 64; i++) { prog += std::string(i ? "," : "") + R"({"r":0,"q":"m7"})";
            over += std::string(i ? "," : "") + "\"" + std::to_string(i) + "\":{\"voice\":{\"style\":\"" + OV[i % 10] + (i % 4 == 0 ? R"(","orn":"trill","orn_every":2)" : "\"") + "}}"; }
        prog += "]"; over += "}";
        std::string r = std::string(R"({"version":17,"tempo":96,"key":50,"prog":)") + prog + R"(,"voice":{"on":true,"synth":")" + sy + R"("},"sect":{"on":true,"synth":")" + sy + R"("},"v3":{"on":true,"synth":")" + sy + R"("},"zones":{"on":false},"bed":{"on":false},"comp":{"voice":{"style":"arpeggio"},"sect":{"style":"strum"},"v3":{"style":"swells"},"over":{"chord":)" + over + "}}}";
        const double w0 = worst, e0 = edit, c0 = cold; worst = edit = cold = 0;
        fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128);
        auto t0 = std::chrono::steady_clock::now(); const int id = fs_piece_add_route(pc, r.c_str()); cold = std::max(cold, ms(t0));
        for (int rep = 0; rep < 5; rep++) { t0 = std::chrono::steady_clock::now(); fs_piece_set_route(pc, id, r.c_str()); worst = std::max(worst, ms(t0)); }
        for (const char *st : { "pedal", "euclid" }) {   /* chord 7 (was swells) to another style */
            std::string e = r; const size_t at = e.find(R"("7":{"voice":{"style":"swells")"); assert(at != std::string::npos);
            e.replace(at, 30, std::string(R"("7":{"voice":{"style":")") + st + "\"");
            t0 = std::chrono::steady_clock::now(); fs_piece_set_route(pc, id, e.c_str()); edit = std::max(edit, ms(t0)); }
        fs_destroy(pc);
        std::printf("C patch read %-7s: %.2f ms, a chord edited %.2f, cold %.2f\n", sy, worst, edit, cold);
        worst = std::max(worst, w0); edit = std::max(edit, e0); cold = std::max(cold, c0);
    }
    std::printf("C patch read: worst %.2f ms, a chord's style edited %.2f ms (64 chords overridden; fm, formant, metal); cold %.2f ms\n", worst, edit, cold);
    assert(worst < 1.0 && edit < 1.0);
}
/* Task 4: the coarser solve (10 ms steps) keeps every gain within 0.3 dB of the old one's (5 ms), on all 11 synths x the
   levels test's styles and a melody voice, on each voice, at five tempos (Task 5: 180 and 200 too) */
static void test_gain_lengths() {
    double worst = 0; const char *ws = "", *wy = ""; int wq = 0;
    std::vector<std::string> st; for (auto &e : LEVEL_ST) st.push_back(e[1]);
    for (auto &c : LEVEL_NEW) st.push_back(c.j);   /* Task 6 */
    st.push_back(std::string(R"({"role":"melody","lo":50,"hi":81}, )") + MOT);
    for (const char *sy : LEVEL_SY) for (size_t k = 0; k < st.size(); k++) {
        const bool mel = k + 1 == st.size();
      for (int tempo : { 60, 96, 140, 180, 200 }) {
        char p[4096]; std::snprintf(p, sizeof p, R"({"version":17,"tempo":%d,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"bed":{"on":false},"zones":{"on":false},
            "voice":{"on":true,"synth":"%s","harm":%g,"index":%g},"sect":{"on":true,"synth":"%s","harm":%g,"index":%g},"v3":{"on":true,"synth":"%s","harm":%g,"index":%g},
            "comp":{"bass":{"mode":"off"},"voice":%s,"sect":%s,"v3":%s}})", tempo, sy, hd(sy, 0), hd(sy, 1), sy, hd(sy, 0), hd(sy, 1), sy, hd(sy, 0), hd(sy, 1),
            st[k].c_str(), mel ? R"({"style":"strum"})" : st[k].c_str(), mel ? R"({"style":"swells"})" : st[k].c_str());
        float ref[3], now[3]; fs_piece_test_gains(p, 16, 6, 0.005, ref); fs_piece_test_gains(p, 0, 0, 0, now);
        for (int q = 0; q < 3; q++) { const double d = 20 * std::log10(now[q] / ref[q]); if (std::fabs(d) > std::fabs(worst)) { worst = d; ws = mel ? "melody" : k < sizeof LEVEL_ST / sizeof LEVEL_ST[0] ? LEVEL_ST[k][0] : LEVEL_NEW[k - sizeof LEVEL_ST / sizeof LEVEL_ST[0]].name; wy = sy; wq = q; } }
      }
    }
    std::printf("C gains at 10 ms steps: furthest %+.2f dB from the 5 ms solve's (%s %s, voice %d)\n", worst, wy, ws, wq + 1);
    assert(std::fabs(worst) <= 0.3);
}
/* Task 5: core/levels.hpp's measurements (node tools/levels.mjs runs this as "levels-table"). Each synth x style x rate class
   (16n, 8n, 4n, 2n+): the style's level over Free's as test_levels measures it, the levels test's styles in their classes
   (two in a class: their mean) and each style's defaults at the rate where the test has none; plus a melody voice. Prints
   what the table holds now plus that gap: the next table */
static void levels_table() {
    static const struct { int st, c; const char *j; } CELL[] = {
        { comp::ARPEGGIO, 0, LEVEL_ST[5][1] }, { comp::ARPEGGIO, 1, LEVEL_ST[0][1] }, { comp::ARPEGGIO, 2, R"({"style":"arpeggio","rate":"4n"})" }, { comp::ARPEGGIO, 3, R"({"style":"arpeggio","rate":"2n"})" },
        { comp::PEDAL, 0, R"({"style":"pedal","rate":"16n"})" }, { comp::PEDAL, 1, LEVEL_ST[1][1] }, { comp::PEDAL, 2, R"({"style":"pedal","rate":"4n"})" }, { comp::PEDAL, 3, LEVEL_ST[7][1] },
        { comp::STRUM, 0, R"({"style":"strum","rate":"16n"})" }, { comp::STRUM, 1, LEVEL_ST[2][1] }, { comp::STRUM, 2, R"({"style":"strum","rate":"4n"})" }, { comp::STRUM, 3, LEVEL_ST[6][1] },
        { comp::EUCLID, 0, LEVEL_ST[8][1] }, { comp::EUCLID, 1, LEVEL_ST[3][1] }, { comp::EUCLID, 2, R"({"style":"euclid","rate":"4n"})" }, { comp::EUCLID, 3, R"({"style":"euclid","rate":"2n"})" },
        { comp::SWELLS, 0, R"({"style":"swells","rate":"16n"})" }, { comp::SWELLS, 1, LEVEL_ST[4][1] }, { comp::SWELLS, 2, R"({"style":"swells","rate":"4n"})" }, { comp::SWELLS, 3, LEVEL_ST[9][1] }, { comp::SWELLS, 3, LEVEL_ST[10][1] } };
    const std::string mel = std::string(R"({"role":"melody","lo":50,"hi":81}, )") + MOT;
    for (int y = 0; y < 11; y++) {
        const char *sy = LEVEL_SY[y]; const bool pl = !std::strcmp(sy, "pluck");
        const double fr = level_db(sy, "", pl ? 61 : 41), secs = pl ? 31 : 9;
        double sum[comp::NSTYLE][4] = {}; int n[comp::NSTYLE][4] = {};
        for (auto &c : CELL) { sum[c.st][c.c] += level_db(sy, c.j, secs) - fr; n[c.st][c.c]++; }
        for (auto &c : LEVEL_NEW) { sum[c.st][c.c] += level_new(sy, c, secs) - fr; n[c.st][c.c]++; }   /* Task 6: tintinnabuli and pointillist have class 0 only */
        for (int s = 1; s < comp::NSTYLE; s++) for (int c = 0; c < 4; c++) if (n[s][c]) std::printf("LEVEL %d %d %d %.3f %.3f\n", y, s, c, sum[s][c] / n[s][c], LEVEL_FIX[y][s][c]);
        std::printf("MELODY %d %.3f %.3f\n", y, level_db(sy, mel.c_str(), secs) - fr, LEVEL_FIX_MELODY[y]);
        {   /* Task 6: the walking bass over the held root, the mean of three wrates */
            double d = 0; const double hold = level_patch(sy, nullptr, pl ? 31 : 12, 1, R"({"role":"off"})", R"({"mode":"hold"})");
            for (const char *w : WALKS) d += level_patch(sy, nullptr, pl ? 31 : 12, 1, R"({"role":"off"})", w) - hold;
            std::printf("BASS %d %.3f %.3f\n", y, d / 3, LEVEL_FIX_BASS[y]);
        }
        std::fflush(stdout);
    }
}

/* Task 5 (Task 4's review): a memoised gain is the gain. A patch read after another, through the public path with the memo
   warm, differing in one thing at a time, has the gains a fresh solve of it has */
static void test_gain_memo() {
    auto patch = [](const char *key, const char *prog, const char *mot, const char *dens, const char *env, const char *tempo, const char *harm) {
        char b[4096]; std::snprintf(b, sizeof b, R"({"version":17,"tempo":%s,"key":%s,"prog":%s,"bed":{"on":false},"zones":{"on":false},
            "voice":{"on":true,"synth":"fm","density":%s},"sect":{"on":true,"synth":"metal","harm":4.1,"index":1.2%s},"v3":{"on":true,"synth":"formant","harm":%s,"index":0.5},
            "comp":{"bass":{"mode":"off"},"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"arpeggio","rate":"16n"},"v3":{"style":"swells"},%s}})",
            tempo, key, prog, dens, env, harm, mot);
        return std::string(b);
    };
    const char *P0 = R"([{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}])", *P1 = R"([{"r":0,"q":"m7"},{"r":3,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}])";
    const char *M1 = R"("motif":{"basis":"chord","notes":[{"deg":0,"start":0,"len":4},{"deg":3,"start":4,"len":8},{"deg":1,"start":12,"len":4}]})";
    const char *E0 = R"(,"env":[0.05,0.3,0.6,1.5])";   /* metal's own envelope set, so the variant changes its numbers, not whether it has one */
    const std::string A = patch("50", P0, MOT, "0.5", E0, "96", "0.5");
    const std::string B[] = { patch("53", P0, MOT, "0.5", E0, "96", "0.5"), patch("50", P1, MOT, "0.5", E0, "96", "0.5"), patch("50", P0, M1, "0.5", E0, "96", "0.5"),
        patch("50", P0, MOT, "0.8", E0, "96", "0.5"), patch("50", P0, MOT, "0.5", R"(,"env":[0.2,0.3,0.6,1.5])", "96", "0.5"), patch("50", P0, MOT, "0.5", E0, "120", "0.5"),
        patch("50", P0, MOT, "0.5", E0, "96", "0.9") };
    const char *what[] = { "key", "progression", "motif", "density", "envelope", "tempo", "harm" };
    fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128);
    const int r = fs_piece_add_route(pc, A.c_str()); float a[3]; fs_piece_test_route_gains(pc, r, a);
    int moved = 0;
    for (int i = 0; i < 7; i++) {
        fs_piece_set_route(pc, r, A.c_str());   /* A's gains in the memo */
        fs_piece_set_route(pc, r, B[i].c_str());
        float got[3], fresh[3]; fs_piece_test_route_gains(pc, r, got); fs_piece_test_gains(B[i].c_str(), 0, 0, 0, fresh);
        for (int q = 0; q < 3; q++) { if (got[q] != fresh[q]) std::printf("C gain memo: %s voice %d %g, fresh %g\n", what[i], q + 1, got[q], fresh[q]); assert(got[q] == fresh[q]); }
        if (got[0] != a[0] || got[1] != a[1] || got[2] != a[2]) moved++; else std::printf("C gain memo: %s left the gains\n", what[i]);
    }
    fs_destroy(pc);
    std::printf("C gain memo: 7 patches read after another (key, progression, motif, density, envelope, tempo, formant harm) have a fresh solve's gains; %d of 7 moved them\n", moved);
    assert(moved == 7);
}

/* Task 6 (Kerem 2026-10-20: voice 3's D3 sat 15 dB under its A3, even alone): the cause was the Freeverb room, not the voice.
   Its eight combs are fixed, so a held pitch met them as one gain and phase - and at some pitches the room's tail cancelled the
   dry note (a 20 dB scatter, D3 -43 dB beside -30 around it, on every voice). The comb delays now move slowly (tone.hpp).
   Checks: (1) voice 3 alone holding each of MIDI 38-74 through fx3 with its echo off (the echo is a comb of its own, +-3 dB of the same kind), am and fm, the level
   averaged over 10 s (the combs now sweep) - the pitches within 6 dB (+-3); (2) the room against the old one (its code below, as it was) on noise bursts: the wet level and the tail's decay
   within 1 dB; (3) no discontinuity in the room's output (the highs, as the onset checks measure them); (4) the room's cost. */
static double held_db(const char *syn, int m, bool delay_off) {
    char p[4096];
    std::snprintf(p, sizeof p, R"({"version":17,"tempo":96,"key":%d,"prog":[{"r":0,"q":"m7"}],"bed":{"on":false},"zones":{"on":false},"morph":{"on":false},
        %s"voice":{"on":false},"sect":{"on":false},"v3":{"on":true,"synth":"%s"},
        "comp":{"bass":{"mode":"off"},"v3":{"style":"swells","rate":"1n","tones":[0],"lo":%d,"hi":%d}}})", m, delay_off ? R"("fx3":{"delayWet":0},)" : "", syn, m - 6, m + 5);
    unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, nullptr, nullptr);
    const int r = fs_piece_add_route(pc, p); double s = 0; long n = 0;
    const double secs = std::getenv("HELD_SECS") ? std::atof(std::getenv("HELD_SECS")) : 10;
    for (int k = 0; k < (int)(secs * 48000 / 128); k++) { fs_piece_walk(pc, r, 0, 0); fs_process(pc, 128);
        if (k * 128 >= 0.9 * 48000) { const float *o = fs_out(pc, 0); for (int i = 0; i < 128; i++) s += (double)o[i] * o[i]; n += 128; } }
    fs_destroy(pc); return 10 * std::log10(s / n + 1e-30);
}
/* the room as it was before: whole-sample combs at fixed delays */
struct OldRoom {
    tone::LowpassComb comb[8]; tone::Biquad ap[2][4]; tone::Ctl room, wet;
    void init(double sr, double room_size, double damp) {
        static const double tune[8] = { 1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116 }, apf[4] = { 225, 556, 441, 341 };
        for (int i = 0; i < 8; i++) comb[i].init(sr, tune[i] / 44100.0, room_size, damp);
        for (int q = 0; q < 2; q++) for (int k = 0; k < 4; k++) { ap[q][k].type = tone::ALLPASS; ap[q][k].design(apf[k], 1, sr); }
        room.init(room_size); wet.init(0);
    }
    void process(float *L, float *R, int n, double t_end) {
        room.block(t_end); wet.block(t_end); for (auto &c : comb) c.block(t_end);
        for (int i = 0; i < n; i++) {
            float l = L[i], r = R[i], sl = 0, sr_ = 0, fb = room.at(i, n);
            for (int k = 0; k < 4; k++) sl += comb[k].run(0, l, fb);
            for (int k = 4; k < 8; k++) sr_ += comb[k].run(1, r, fb);
            for (int k = 0; k < 4; k++) { sl = ap[0][k].run(0, sl); sr_ = ap[1][k].run(1, sr_); }
            float d, w; tone::xfade(wet.at(i, n), d, w);
            L[i] = l * d + sl * w; R[i] = r * d + sr_ * w;
        }
    }
};
template <class R> static std::vector<float> room_run(R &rv, const std::vector<float> &in, double wetv) {
    rv.wet.init(wetv);
    std::vector<float> out; float L[128], Rr[128];
    for (size_t b = 0; b + 128 <= in.size(); b += 128) {
        for (int i = 0; i < 128; i++) L[i] = Rr[i] = in[b + i];
        rv.process(L, Rr, 128, (double)(b + 128) / 48000); out.insert(out.end(), L, L + 128);
    }
    return out;
}
static double e_db(const std::vector<float> &x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b && i < x.size(); i++) s += (double)x[i] * x[i]; return 10 * std::log10(s / (double)(b - a) + 1e-30); }
static void test_room() {
    double hi = -1e9; const char *sy[2] = { "am", "fm" };
    const int step = std::getenv("ROOM_TABLE") ? 1 : 3;   /* every 3rd semitone (13 renders a synth); ROOM_TABLE=1: all 37, with the levels */
    if (!std::getenv("ROOM_FAST"))   /* (a dev knob: skip the long renders) */
    for (int q = 0; q < 2; q++) {
        double a = 1e9, b = -1e9, ea = 1e9, eb = -1e9;
        for (int m = 38; m <= 74; m += step) {
            const double d = held_db(sy[q], m, true), e = held_db(sy[q], m, false);   /* echo off, then fx3 as it comes */
            a = std::min(a, d); b = std::max(b, d); ea = std::min(ea, e); eb = std::max(eb, e);
            if (std::getenv("ROOM_TABLE")) std::printf("%d:%.1f/%.1f ", m, d, e);
        }
        std::printf("C room: voice 3 holding MIDI 38-74 on %s, fx3 with its echo off: %.1f .. %.1f dB (spread %.1f); default fx3, echo on: spread %.1f (not asserted: the echo is a comb of its own)\n", sy[q], a, b, b - a, eb - ea);
        hi = std::max(hi, b - a);
    }
    std::printf("C room: pitch spread %.1f dB at worst (was 19.6)\n", hi);
    assert(hi <= 6.0 || std::getenv("ROOM_FAST"));
    /* noise bursts: 0.4 s of seeded noise, then silence; wet 1 (the room alone) and the route's fx3 (0.26) */
    unsigned sd = 5; std::vector<float> in(48000 * 6, 0.0f); for (int i = 0; i < 48000 * 4 / 10; i++) in[i] = (float)(draw(&sd) * 2 - 1) * 0.5f;
    double dw = 0, dd = 0, hf = 0, hfold = 0;
    for (double decay : { 5.0, 1.8, 3.4 }) for (double wv : { 1.0, 0.26 }) {
        const double rs = std::min(0.95, std::max(0.0, 0.45 + decay * 0.062));
        OldRoom o; o.init(48000, rs, 3000); tone::Freeverb nw; nw.init(48000, rs, 3000);
        const std::vector<float> a = room_run(o, in, wv), b = room_run(nw, in, wv);
        const double wl = e_db(b, 0, 48000 * 2) - e_db(a, 0, 48000 * 2);
        const double tail = (e_db(b, 21600, 33600) - e_db(b, 33600, 45600)) - (e_db(a, 21600, 33600) - e_db(a, 33600, 45600));   /* the fall per 0.25 s, from 0.45 s in */
        dw = std::max(dw, std::fabs(wl)); dd = std::max(dd, std::fabs(tail));
        /* discontinuity: a 220 Hz sine through the room, against the old room */
        std::vector<float> sn(48000 * 3); for (size_t i = 0; i < sn.size(); i++) sn[i] = 0.3f * (float)std::sin(2 * 3.141592653589793 * 220 * i / 48000);
        OldRoom o2; o2.init(48000, rs, 3000); tone::Freeverb n2; n2.init(48000, rs, 3000);
        const std::vector<float> a2 = room_run(o2, sn, wv), b2 = room_run(n2, sn, wv);
        /* the largest second difference over the output's rms: a click is a spike of it, a smooth tone a steady ~(2 pi f / sr)^2 */
        auto high = [&](const std::vector<float> &x) { double m = 0, e = 0; for (size_t i = 48001; i < x.size(); i++) { m = std::max(m, (double)std::fabs(x[i] - 2 * x[i - 1] + x[i - 2])); e += (double)x[i] * x[i]; } return m / std::sqrt(e / (x.size() - 48001) + 1e-30); };
        hf = std::max(hf, high(b2)); hfold = std::max(hfold, high(a2));
        std::printf("C room: decay %.1f wet %.2f - level %+.2f dB, tail fall %+.2f dB per 0.25 s against the old room\n", decay, wv, wl, tail);
    }
    std::printf("C room: wet level within %.2f dB, tail decay within %.2f dB per 0.25 s; largest second difference over rms %.5f (old %.5f)\n", dw, dd, hf, hfold);
    assert(dw <= 1.0 && dd <= 1.0 && hf <= hfold * 3);
    /* cost: 128-frame blocks, 7500 of them, the best of 3 */
    auto cost = [&](auto &rv) { double best = 1e9; float L[128], R[128];
        for (int rep = 0; rep < 3; rep++) {
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < 7500; b++) { for (int i = 0; i < 128; i++) L[i] = R[i] = 0.2f * (float)std::sin(i * 0.3); rv.process(L, R, 128, (b + 1) * 128.0 / 48000); }
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 7500); }
        return best; };
    OldRoom oc; oc.init(48000, 0.76, 3000); oc.wet.init(0.26); tone::Freeverb nc; nc.init(48000, 0.76, 3000); nc.wet.init(0.26);
    const double co = cost(oc), cn = cost(nc);
    std::printf("C room: cost per 128-frame block, old %.4f ms, new %.4f ms (x%.2f)\n", co, cn, cn / co);
    assert(cn < 0.05);   /* a block is 2.67 ms; three rooms run per block */
}


/* composition 2, "bars": every voice's bar-0 pattern repeating (today's sound) is "repeat", bit for bit: a hash of every note's
   (role, pitch, time, length, velocity) over two routes of 30 s that run all the styles and a melody with a cadence */
static unsigned long long log_hash(const Log &l) {
    unsigned long long h = 1469598103934665603ull;
    auto mix = [&](double x) { unsigned long long b; std::memcpy(&b, &x, 8); for (int i = 0; i < 8; i++) { h ^= (b >> (8 * i)) & 255; h *= 1099511628211ull; } };
    for (size_t i = 0; i < l.f.size(); i++) { mix(l.role[i]); mix(l.f[i]); mix(l.t[i]); mix(l.d[i]); mix(l.v[i]); }
    return h;
}
static unsigned long long repeat_hash(const char *bars, size_t *nn) {
    char a[2048], b[2048];
    std::snprintf(a, sizeof a, R"(,"comp":{"seed":3,"voice":{"style":"arpeggio","rate":"16n","lo":50,"hi":74,"variation":0.4,"grid":[0,1,2,3,0,1,2,3,0,1,2,3,0,1,2,3]},"sect":{"style":"strum","rate":"2n","tones":[0,1,2,3],"spread":40,"dir":"alt","lo":50,"hi":74},"v3":{"style":"euclid","rate":"16n","pulses":5,"steps":8,"rot":1,"grid":[2,4,1],"lo":55,"hi":80}%s})", bars);
    std::snprintf(b, sizeof b, R"(,"comp":{"seed":5,"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"swells","rate":"1n","tones":[0,2,4],"len":1},"v3":{"style":"pedal","rate":"4n"},%s,"chain":[{"op":"seq","arg":1,"from":0,"to":0},{"op":"retro","from":1,"to":1},{"op":"cadence","cad":"full","from":2,"to":3}]%s})", MOT, bars);
    const Log x = render(a, 30), y = render(b, 30);
    *nn = x.f.size() + y.f.size();
    return log_hash(x) * 31 + log_hash(y);
}
/* composition 4, task 1: the four new styles, the walking bass, ornaments, glides and microtones in the data */
static void test_styles4_parse() {
    using namespace comp;
    auto parse = [](const char *s, Cfg &c) { Json j = Json::parse(s); comp_of(&j, c); };
    static Cfg c;
    parse(R"({"voice":{"style":"ostinato","rate":"16n","refit":"transpose","grid":[0,2,1,2]},
        "sect":{"style":"chorale","voicing":"drop2","voices":6,"restrike":"2n","strict":0.4},
        "v3":{"style":"tintinnabuli","answers":2,"tmode":"alt"},
        "bass":{"mode":"walk","approach":"fifth","before":3,"wrate":"8n"}})", c);
    assert(c.v[0].style == OSTINATO && c.v[0].refit == RF_TRANSPOSE && c.v[0].rate == 1 && c.v[0].grid[1] == 2);
    assert(c.v[1].style == CHORALE && c.v[1].voicing == VO_DROP2 && c.v[1].nvoices == 6 && c.v[1].restrike == 8 && c.v[1].strict == 0.4f);
    assert(c.v[2].style == TINTINNABULI && c.v[2].tvoice == 2 && c.v[2].tmode == TT_ALT);
    assert(c.bass.mode == BASS_WALK && c.bass.approach == AP_FIFTH && c.bass.before == 3 && c.bass.wrate == 2);
    assert(c.v[0].mask == F_ALL && c.bass.mask == B_ALL);
    /* defaults */
    Voice d; Bass bd;
    assert(d.refit == RF_DEGREE && d.voicing == VO_CLOSE && d.nvoices == 4 && d.restrike == 16 && d.strict == 1 && d.tvoice == 0 && d.tmode == TT_BELOW);
    assert(d.sil_min == 0.25f && d.sil_max == 1.5f && d.plen == 0.15f && d.orn == ORN_NONE && d.orn_every == 0 && d.orn_prob == 0.3f && d.orn_speed == 1);
    assert(d.glide_ms == 0 && d.glide_iv == 0); for (int i = 0; i < 5; i++) assert(d.micro[i] == 0);
    assert(bd.approach == AP_CHROMATIC && bd.before == 1 && bd.wrate == 4);
    /* pointillist, ornaments, glides */
    parse(R"({"voice":{"style":"pointillist","silence":[0.5,2],"plen":0.4,"orn":"mordent","orn_every":3,"orn_prob":0.6,"orn_speed":1.5,
        "glide":120,"glide_iv":"leaps","micro":[-10,5,0,20,-30]}})", c);
    const Voice &p = c.v[0];
    assert(p.style == POINTILLIST && p.sil_min == 0.5f && p.sil_max == 2 && p.plen == 0.4f);
    assert(p.orn == ORN_MORDENT && p.orn_every == 3 && p.orn_prob == 0.6f && p.orn_speed == 1.5f);
    assert(p.glide_ms == 120 && p.glide_iv == 2 && p.micro[0] == -10 && p.micro[1] == 5 && p.micro[3] == 20 && p.micro[4] == -30);
    /* clamps */
    parse(R"({"voice":{"voices":9,"strict":3,"answers":7,"silence":[9,-1],"plen":0.001,"orn_every":99,"orn_prob":-1,"orn_speed":9,"glide":900,"micro":[99,-99],
        "orn":"trill","glide_iv":"steps","refit":"nope","voicing":"nope","tmode":"nope"},"bass":{"before":0,"wrate":"1n","approach":"scale"}})", c);
    const Voice &q = c.v[0];
    assert(q.nvoices == 6 && q.strict == 1 && q.tvoice == 2 && q.sil_min == 0 && q.sil_max == 8 && q.plen == 0.03f && q.orn_every == 8 && q.orn_prob == 0 && q.orn_speed == 2);
    assert(q.glide_ms == 400 && q.micro[0] == 50 && q.micro[1] == -50 && q.micro[2] == 0 && q.orn == ORN_TRILL && q.glide_iv == 1);
    assert(q.refit == RF_DEGREE && q.voicing == VO_CLOSE && q.tmode == TT_BELOW);
    assert(c.bass.before == 1 && c.bass.wrate == 16 && c.bass.approach == AP_SCALE);
    parse(R"({"voice":{"voices":1,"silence":[2,1],"orn_speed":0.1}})", c);
    assert(c.v[0].nvoices == 2 && c.v[0].sil_min == 1 && c.v[0].sil_max == 2 && c.v[0].orn_speed == 0.5f);   /* swapped: min <= max */
    parse(R"({"voice":{"style":"bogus"}, "bass":{"before":9}})", c);
    assert(c.v[0].style == FREE && c.bass.before == 4);
    /* a layer setting only orn keeps every other field inherited: one bit per key */
    parse(R"({"voice":{"style":"arpeggio","rate":"8n","glide":50,"micro":[1,2,3,4,5]},"over":{"chord":{"1":{"voice":{"orn":"grace"}},"2":{"voice":{"micro":[7]}},
        "3":{"voice":{"silence":[1,2]}},"4":{"bass":{"approach":"scale"}}}}})", c);
    assert(c.chord[1].v[0].mask == F_ORN && c.chord[2].v[0].mask == F_MICRO && c.chord[3].v[0].mask == F_SILENCE && c.chord[4].bass.mask == B_APPROACH);
    static Resolved r;
    resolve(c, 1, 8, -1, 1, nullptr, 0, nullptr, 0, r);
    assert(r.v[0].orn == ORN_GRACE && r.v[0].style == ARPEGGIO && r.v[0].rate == 2 && r.v[0].glide_ms == 50 && r.v[0].micro[4] == 5);
    resolve(c, 2, 8, -1, 1, nullptr, 0, nullptr, 0, r);
    assert(r.v[0].micro[0] == 7 && r.v[0].micro[1] == 0 && r.v[0].orn == ORN_NONE && r.v[0].glide_ms == 50);   /* a short micro array: the rest 0 */
    resolve(c, 3, 8, -1, 1, nullptr, 0, nullptr, 0, r);
    assert(r.v[0].sil_min == 1 && r.v[0].sil_max == 2);
    resolve(c, 4, 8, -1, 1, nullptr, 0, nullptr, 0, r);
    assert(r.bass.approach == AP_SCALE && r.bass.mode == HOLD);
    /* glide: the continuous new fields a 1/blend step closer, the discrete at once */
    Voice a, b; a.strict = 1; a.sil_min = 0.2f; a.sil_max = 1; a.plen = 0.1f; a.orn_prob = 0; a.glide_ms = 0; a.micro[1] = 0;
    b.strict = 0; b.sil_min = 1.2f; b.sil_max = 3; b.plen = 0.5f; b.orn_prob = 1; b.glide_ms = 200; b.micro[1] = 40; b.orn = ORN_TRILL; b.nvoices = 6;
    glide(a, b, 4);
    assert(std::fabs(a.strict - 0.75f) < 1e-6 && std::fabs(a.sil_min - 0.45f) < 1e-6 && std::fabs(a.sil_max - 1.5f) < 1e-6 && std::fabs(a.plen - 0.2f) < 1e-6);
    assert(std::fabs(a.orn_prob - 0.25f) < 1e-6 && std::fabs(a.glide_ms - 50) < 1e-4 && a.micro[1] == 10 && a.orn == ORN_TRILL && a.nvoices == 6);
    for (int i = 0; i < 3; i++) glide(a, b, 1); assert(a.micro[1] == 40 && a.glide_ms == 200);
    /* the old routes do not move: the parsed fields that existed before (Cfg's size changed), recorded on the build before this task */
    parse(fp::ROUTE3, c);
    const unsigned long long h = fp::of(c);
    std::printf("C styles4 parse: new styles, walk bass, ornaments, glides, micro read and clamped; step-3 route hash %llu\n", h);
    assert(h == 12275640855702609546ull);
    assert(NSTYLE == 10 && FREE == 0 && SWELLS == 5 && OSTINATO == 6);
}

static void test_repeat_hash() {
    size_t n; const unsigned long long h = repeat_hash(R"(,"bars":"repeat")", &n);
    std::printf("C bars repeat: %zu notes, hash %llu\n", n, h);
    assert(h == 7233712993534382426ull);   /* recorded on the build before "bars" existed */
}

/* composition 2, "bars": develop (the default) - a chord that lasts bars does not play its one bar again and again */
typedef std::vector<std::pair<int, int>> Seq;   /* a bar's notes as (sixteenth in the bar, pitch) */
static Seq bar_seq(const Log &l, int role, int b) {
    Seq o; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == role && l.t[i] >= b * 2.5 - 1e-6 && l.t[i] < (b + 1) * 2.5 - 1e-6)
        o.push_back({ (int)std::lround((l.t[i] - b * 2.5) / 0.15625), (int)std::lround(midi(l.f[i])) });
    return o;
}
static void test_develop() {
    /* 40 s over 4 chords: chord 0 lasts 4 bars (0..3). Melody: four distinct bars, every one with a note */
    char b[2048];
    std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"role":"melody","lo":50,"hi":81},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":[]})", MOT);
    const Log m = render(b, 40);
    int distinct = 0; Seq mb[4];
    for (int i = 0; i < 4; i++) { mb[i] = bar_seq(m, 1, i); assert(!mb[i].empty()); }
    for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) { assert(mb[i] != mb[j]); distinct++; }
    { const Log r = render(melody("[]"), 40); assert(bar_seq(r, 1, 0) == bar_seq(r, 1, 1) && bar_seq(r, 1, 1) == bar_seq(r, 1, 3)); }   /* repeat: as it was */
    /* arpeggio: odd bars reversed, bar 2 rotated by 2 columns */
    const Log a = render(R"(,"comp":{"voice":{"style":"arpeggio","rate":"16n","lo":50,"hi":74,"grid":[0,1,2,3,0,1,2,3,0,1,2,3,0,1,2,3]},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"}})", 40);
    const Seq a0 = bar_seq(a, 1, 0), a1 = bar_seq(a, 1, 1), a2 = bar_seq(a, 1, 2);
    assert(a0.size() == 16 && a1.size() == 16 && a0 != a1 && a2 != a0 && a2 != a1);
    for (int i = 0; i < 16; i++) assert(a1[i].second == a0[15 - i].second && a2[i].second == a0[(i + 2) % 16].second);
    /* euclid: the rotation advances a step a bar */
    const Log e = render(R"(,"comp":{"voice":{"style":"euclid","rate":"8n","pulses":3,"steps":8,"rot":0,"grid":[0],"lo":50,"hi":74},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"}})", 40);
    Seq e0 = bar_seq(e, 1, 0), e1 = bar_seq(e, 1, 1);
    assert(e0.size() == 3 && e1.size() == 3 && e0 != e1);
    /* strum: the direction alternates a bar, and a 4-tone chord drops its top tone on odd bars */
    const Log s = render(R"(,"comp":{"voice":{"role":"off"},"sect":{"role":"off"},"v3":{"style":"strum","rate":"1n","tones":[0,1,2,3],"dir":"up","spread":40,"lo":50,"hi":74},"bass":{"mode":"off"}})", 40);
    const Seq s0 = bar_seq(s, 3, 0), s1 = bar_seq(s, 3, 1), s2 = bar_seq(s, 3, 2);
    assert(s0.size() == 4 && s1.size() == 3 && s2.size() == 4 && s0[0].second < s0[1].second && s1[0].second > s1[1].second && s2[0].second < s2[1].second);
    /* swells: the voicing rotates, a tone fewer in turn */
    const Log w = render(R"(,"comp":{"voice":{"role":"off"},"sect":{"style":"swells","rate":"1n","tones":[0,2,4],"len":1},"v3":{"role":"off"},"bass":{"mode":"off"}})", 40);
    const Seq w0 = bar_seq(w, 2, 0), w1 = bar_seq(w, 2, 1), w2 = bar_seq(w, 2, 2);
    assert(w0.size() == 3 && w1.size() == 2 && w2.size() == 2 && w0 != w1 && w1 != w2);
    std::printf("C develop: melody bars 0-3 pairwise distinct (%d pairs), arpeggio bar 1 reversed and bar 2 rotated, euclid rotates, strum flips (4 -> 3 -> 4 tones), swells rotate\n", distinct);
    /* the draw is the seed's: same seed, same notes; another seed, another variant somewhere */
    auto mel_seed = [&](int sd) { char c[2048]; std::snprintf(c, sizeof c, R"(,"comp":{"seed":%d,"voice":{"role":"melody","lo":50,"hi":81},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":[]})", sd, MOT); return render(c, 40); };
    const Log m1 = mel_seed(1); int differs = 0; assert(same(m1, mel_seed(1)));
    for (int sd = 2; sd <= 7; sd++) if (!same(m1, mel_seed(sd))) differs++;
    assert(differs > 0);
    /* a cadence lands on its chord's first bar as it did, and the chord's later bars do not restart the motif: they rest */
    std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"role":"melody","lo":50,"hi":81},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"},%s,"chain":[{"op":"cadence","cad":"full","from":0,"to":0}]})", MOT);
    const Log cd = render(b, 40), cr = render(melody(R"([{"op":"cadence","cad":"full","from":0,"to":0}])"), 40);
    assert(bar_seq(cd, 1, 0) == bar_seq(cr, 1, 0) && !bar_seq(cd, 1, 0).empty());
    for (int i = 1; i < 4; i++) assert(bar_seq(cd, 1, i).empty());
    std::printf("C develop: %d of 6 other seeds change the melody; the cadence lands on bar 0 and its chord's later bars rest\n", differs);
}

/* composition 3: canon and heterophony replay a voice's own notes */
static const char *MELV = R"({"role":"melody","lo":50,"hi":81})";
static const char *ARPV3 = R"({"style":"arpeggio","rate":"16n","lo":55,"hi":70,"grid":[0,1,2,3,0,1,2,3,0,1,2,3,0,1,2,3]})";
static std::string rel_comp(const char *voice, const char *v3, const char *motif, const char *rels, const char *sect = R"({"role":"off"})") {
    char b[4096]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":%s,"sect":%s,"v3":%s,"bass":{"mode":"off"},%s,"chain":[],"bars":"repeat","relations":%s})", voice, sect, v3, motif, rels);
    return b;
}
static std::string rel_route(const char *rels, const char *v3 = ARPV3) { return rel_comp(MELV, v3, MOT, rels); }
static int tick_of(double t) { return (int)std::lround(t / 0.15625); }
/* chord 0's length in sixteenths on the 40 s walk, measured: an arpeggio on the chord's root changes pitch class with the chord */
static int span_ticks() {
    static int span = 0; if (span) return span;
    const Log p = render(R"(,"comp":{"voice":{"style":"arpeggio","rate":"16n","lo":50,"hi":74,"grid":[0]},"sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"}})", 40);
    const int pc = (int)std::lround(midi(p.f[0])) % 12;
    for (size_t i = 0; i < p.f.size(); i++) if ((int)std::lround(midi(p.f[i])) % 12 != pc) { span = tick_of(p.t[i]); return span; }
    assert(false); return 0;
}
static int dm(int d, int lo, int hi) {   /* chord 0 (D m7: 50 53 57 60) degree d fitted to [lo, hi] */
    static const int T[4] = { 50, 53, 57, 60 }; int m = T[((d % 4) + 4) % 4] + 12 * (int)std::floor(d / 4.0);
    while (m < lo) m += 12; while (m > hi && m - 12 >= lo) m -= 12; return m;
}
static int chord0_deg(int m) { static const int T[4] = { 50, 53, 57, 60 }; for (int d = 0; d < 4; d++) if ((m - T[d]) % 12 == 0) return d + 4 * ((m - T[d]) / 12); assert(false); return 0; }
static int pitch(const Log &l, size_t i) { return (int)std::lround(midi(l.f[i])); }
/* the role-`r` notes of l at tick `k` (+-0 ticks) */
static bool has_note(const Log &l, int role, int k, int m = -1) {
    for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == role && tick_of(l.t[j]) == k && (m < 0 || pitch(l, j) == m)) return true;
    return false;
}
static void test_canon() {
    const int SPAN = span_ticks();
    /* chord 0 (D m7: 50 53 57 60) is the span; the leader plays root-5th-3rd-9th (50 57 53 62) = degrees 0 2 1 4 */
    const Log l = render(rel_route(R"([{"type":"canon","a":0,"b":2,"delay":8,"trans":2,"from":0,"to":0}])"), 40);
    int lead = 0, fol_in = 0, fol_after = 0;
    for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && tick_of(l.t[i]) < SPAN) {
        const int k = tick_of(l.t[i]), d = chord0_deg(pitch(l, i));
        if (k + 8 < SPAN) assert(has_note(l, 3, k + 8, dm(d + 2, 55, 70)));          /* two chord degrees up, exactly */
        else {                                                                      /* the tail sounds on the chord now playing (G maj7: G B D F#) */
            bool ok = false; for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == 3 && tick_of(l.t[j]) == k + 8) { const int pc = pitch(l, j) % 12; ok = pc == 7 || pc == 11 || pc == 2 || pc == 6; }
            assert(ok);
        }
        lead++;
    }
    for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == 3) {
        const int k = tick_of(l.t[j]);
        if (k < SPAN + 8) { fol_in++; bool from_lead = false;   /* every note in the span (and its delay's tail) is a replay of a leader note */
            for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && tick_of(l.t[i]) == k - 8 && tick_of(l.t[i]) < SPAN) from_lead = true;
            assert(from_lead); }
        else fol_after++;
    }
    assert(lead >= 12 && fol_in == lead && fol_after > 30);   /* outside the span the arpeggio plays again */
    /* the follower's level is its own style's: replays and the arpeggio within 2 dB */
    { double a = 0, b = 0; int na = 0, nb = 0;
      for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == 3) { const int k = tick_of(l.t[j]); if (k < SPAN) { a += std::log10(l.v[j]); na++; } else if (k > SPAN + 8) { b += std::log10(l.v[j]); nb++; } }
      const double db = 20 * (a / na - b / nb); std::printf("C canon level: replays %.2f dB from the follower's own arpeggio\n", db); assert(std::fabs(db) < 2); }
    /* invert: about the leader's first note of the bar (degree 0): degrees 0 -2 -1 -4 -> 62 57 60 62 in 55..70 */
    { const Log x = render(rel_route(R"([{"type":"canon","a":0,"b":2,"delay":8,"transform":"invert","from":0,"to":0}])"), 40);
      const int want[4] = { 62, 57, 60, 62 }; int n = 0;
      for (size_t j = 0; j < x.f.size(); j++) if (x.role[j] == 3 && tick_of(x.t[j]) < SPAN) { const int u = tick_of(x.t[j]) - 8; assert(u >= 0 && u % 4 == 0 && pitch(x, j) == want[(u % 16) / 4]); n++; }
      assert(n >= 8); }
    /* retro: the previous bar backwards, 8 sixteenths late: the leader's notes 50 57 53 62 fitted to 55..70 are 62 57 65 62, start s -> 12 - s */
    { const Log x = render(rel_route(R"([{"type":"canon","a":0,"b":2,"delay":8,"transform":"retro","from":0,"to":0}])"), 40);
      const int want[4] = { 62, 57, 65, 62 }; int n = 0;
      for (size_t j = 0; j < x.f.size(); j++) if (x.role[j] == 3 && tick_of(x.t[j]) < SPAN) {
          const int u = tick_of(x.t[j]) - 8; assert(u >= 16 && u % 4 == 0 && pitch(x, j) == want[(12 - u % 16) / 4]); n++; }
      assert(n >= 8);
      /* nothing from the leader's bars outside the span: a canon over chord 1 only plays nothing in its first bar */
      const Log y = render(rel_route(R"([{"type":"canon","a":0,"b":2,"delay":8,"transform":"retro","from":1,"to":1}])"), 40);
      for (size_t j = 0; j < y.f.size(); j++) if (y.role[j] == 3 && tick_of(y.t[j]) >= SPAN && tick_of(y.t[j]) < SPAN + 24) assert(false); }
    /* a ninth and an octave leap keep their contour: trans 4 on a 4-tone chord is an octave, so the follower is the leader + 12 */
    { const char *mot = R"("motif":{"basis":"chord","notes":[{"deg":0,"start":0,"len":4},{"deg":4,"start":4,"len":4},{"deg":7,"start":8,"len":4},{"deg":2,"start":12,"len":4}]})";
      const Log x = render(rel_comp(MELV, R"({"role":"off","lo":40,"hi":100})", mot, R"([{"type":"canon","a":0,"b":2,"delay":8,"trans":4,"from":0,"to":0}])"), 40); int n = 0;
      for (size_t i = 0; i < x.f.size(); i++) if (x.role[i] == 1 && tick_of(x.t[i]) + 8 < SPAN) { assert(has_note(x, 3, tick_of(x.t[i]) + 8, pitch(x, i) + 12)); n++; }
      assert(n >= 12); }
    /* a zone-limited canon is silent outside its zone: never inside, the route is the route without it; inside from 20 s, the first 20 s are unchanged */
    { const char *rz = R"([{"type":"canon","a":0,"b":2,"delay":8,"zone":"zA"}])";
      const Log none = render(rel_route("[]"), 40);
      assert(same(render(rel_route(rz), 40), none));
      const Log in = render(rel_route(rz), 40, "zA", nullptr, 0.5);
      std::vector<std::pair<double, int>> p1, p2; for (size_t i = 0; i < in.f.size(); i++) if (in.t[i] < 19.9) p1.push_back({ in.t[i], in.role[i] * 1000 + pitch(in, i) });
      for (size_t i = 0; i < none.f.size(); i++) if (none.t[i] < 19.9) p2.push_back({ none.t[i], none.role[i] * 1000 + pitch(none, i) });
      assert(p1 == p2 && !same(in, none)); }
    std::printf("C canon: %d leader notes in span %d, %d follower notes = each +8 sixteenths and two degrees up exactly (tail on the new chord); invert, retro and a ninth with an octave leap exact; zone-limited; %d arpeggio notes after\n", lead, SPAN, fol_in, fol_after);
}
static void test_canon_no_feedback() {
    const int SPAN = span_ticks();
    const Log l = render(rel_route(R"([{"type":"canon","a":0,"b":2,"delay":8,"from":0,"to":0},{"type":"canon","a":2,"b":0,"delay":8,"from":0,"to":0}])"), 40);
    std::map<std::pair<int, int>, int> cnt; int v3 = 0;
    for (size_t i = 0; i < l.f.size(); i++) if (tick_of(l.t[i]) < SPAN) { cnt[{ tick_of(l.t[i]), pitch(l, i) }]++; if (l.role[i] == 3) v3++; }
    int worst = 0; for (auto &c : cnt) worst = std::max(worst, c.second);
    assert(v3 > 0 && worst == 1);
    /* a chain a -> b, b -> c: c follows b as b plays it, a quarter later again (both register 50..81, no transposition) */
    const Log ch = render(rel_comp(MELV, R"({"role":"off","lo":50,"hi":81})", MOT, R"([{"type":"canon","a":0,"b":1,"delay":4,"from":0,"to":0},{"type":"canon","a":1,"b":2,"delay":4,"from":0,"to":0}])", R"({"role":"off","lo":50,"hi":81})"), 40);
    int n = 0; for (size_t i = 0; i < ch.f.size(); i++) if (ch.role[i] == 1 && tick_of(ch.t[i]) + 8 < SPAN) {
        assert(has_note(ch, 2, tick_of(ch.t[i]) + 4, pitch(ch, i)) && has_note(ch, 3, tick_of(ch.t[i]) + 8, pitch(ch, i))); n++; }
    assert(n >= 12);
    std::printf("C canon no feedback: a->b and b->a, %d follower notes, no (tick, pitch) more than %d time; a chain a->b->c reaches c, %d notes\n", v3, worst, n);
}
/* a strum's notes keep their roll through a canon, on a follower that is one voice; 33 sixteenths of a 4-tone strum fit the ring */
static void test_canon_strum() {
    const int SPAN = span_ticks();
    for (int delay : { 8, 32 }) {
        char r[256]; std::snprintf(r, sizeof r, R"([{"type":"canon","a":0,"b":2,"delay":%d,"from":0,"to":0}])", delay);
        const char *sv = delay == 8 ? R"({"style":"strum","rate":"1n","tones":[0,1,2,3],"dir":"up","spread":40,"lo":50,"hi":74})" : R"({"style":"strum","rate":"16n","tones":[0,1,2,3],"dir":"up","spread":5,"lo":50,"hi":74})";
        const Log l = render(rel_comp(sv, R"({"role":"off","lo":50,"hi":74})", MOT, r), 40); int n = 0;
        for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && tick_of(l.t[i]) + delay < SPAN) {
            bool found = false; for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == 3 && std::fabs(l.t[j] - (l.t[i] + delay * 0.15625)) < 1e-6 && pitch(l, j) == pitch(l, i)) found = true;
            assert(found); n++; }
        assert(n >= 12);
        std::printf("C canon strum: delay %d, %d strum notes each replayed at its roll offset\n", delay, n);
    }
}
static void test_hetero() {
    const int SPAN = span_ticks();
    const char *v3 = R"({"role":"off"})";
    const Log l0 = render(rel_route(R"([{"type":"hetero","a":0,"b":2,"offset":30,"ornament":0,"from":0,"to":0}])", v3), 40);
    int na = 0, nb = 0;
    for (size_t i = 0; i < l0.f.size(); i++) if (l0.role[i] == 1 && tick_of(l0.t[i]) < SPAN) {
        na++; bool found = false;
        for (size_t j = 0; j < l0.f.size(); j++) if (l0.role[j] == 3 && std::fabs(l0.t[j] - (l0.t[i] + 0.03)) <= 1.0 / 48000 + 1e-9 && l0.f[j] == l0.f[i]) found = true;
        assert(found);
    }
    for (size_t j = 0; j < l0.f.size(); j++) if (l0.role[j] == 3) nb++;
    assert(na >= 12 && nb == na);                         /* ornament 0: no grace notes */
    const std::string o1 = rel_route(R"([{"type":"hetero","a":0,"b":2,"offset":30,"ornament":1,"from":0,"to":0}])", v3);
    const Log l1 = render(o1, 40);
    int nb1 = 0, graces = 0; for (int r : l1.role) if (r == 3) nb1++;
    assert(nb1 == 2 * na);                                /* one grace per a-note */
    assert(same(l1, render(o1, 40)));
    /* the grace ends where its double starts, so a one-voice synth is not cut; the double has moved to t + grace (an offset of 30 ms is shorter) */
    for (size_t j = 0; j < l1.f.size(); j++) if (l1.role[j] == 3 && l1.d[j] < 0.1) {
        graces++; bool found = false;
        for (size_t u = 0; u < l1.f.size(); u++) if (l1.role[u] == 3 && l1.d[u] >= 0.1 && std::fabs(l1.t[u] - (l1.t[j] + l1.d[j])) < 1e-9) found = true;
        assert(found && std::fabs(l1.d[j] - 0.078125) < 1e-9);
    }
    assert(graces == na);
    const Log l5 = render(rel_route(R"([{"type":"hetero","a":0,"b":2,"offset":30,"ornament":0.5,"from":0,"to":0}])", v3), 40);
    int nb5 = 0; for (int r : l5.role) if (r == 3) nb5++;
    assert(nb5 > na && nb5 < 2 * na);
    std::printf("C hetero: %d notes doubled at +30 ms; ornament 0 -> %d, 1 -> %d (%d graces, each ending where its double starts), 0.5 -> %d notes on b\n", na, nb, nb1, graces, nb5);
}
/* a route swap clears the ring and the spans: the second route's follower replays nothing of the first's leader */
static void test_canon_swap() {
    char a[8192], b[8192];
    std::snprintf(a, sizeof a, ROUTE, rel_route(R"([{"type":"canon","a":0,"b":2,"delay":8}])").c_str());
    std::snprintf(b, sizeof b, ROUTE, rel_comp(R"({"role":"off"})", ARPV3, MOT, R"([{"type":"canon","a":0,"b":2,"delay":8}])").c_str());
    unsigned s = 11; Log l;
    fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &s, lg, &l);
    const int r1 = fs_piece_add_route(pc, a), r2 = fs_piece_add_route(pc, b);
    for (int k = 0; k < (int)(24 * 48000 / 128); k++) { fs_piece_walk(pc, k < 10 * 48000 / 128 ? r1 : r2, 0.02 + k / 90000.0, 0); fs_process(pc, 128); }
    fs_destroy(pc);
    double last_lead = 0, last_fol = 0; std::set<std::pair<double, int>> seen;
    for (size_t i = 0; i < l.f.size(); i++) { if (l.role[i] == 1) last_lead = std::max(last_lead, l.t[i]); if (l.role[i] == 3) { last_fol = std::max(last_fol, l.t[i]); assert(seen.insert({ l.t[i], pitch(l, i) }).second); } }
    std::printf("C canon swap: last leader note %.2f s, last follower note %.2f s\n", last_lead, last_fol);
    assert(last_lead > 1 && last_fol <= last_lead + 8 * 0.15625 + 1e-6);
}

/* composition 3: hocket and call & response gate a line between voices */
static const char *ARPV1 = R"({"style":"arpeggio","rate":"16n","lo":50,"hi":74,"grid":[0,1,2,3,0,1,2,3,0,1,2,3,0,1,2,3]})";
typedef std::pair<int, int> TP;   /* (tick, pitch) */
static std::vector<TP> notes_of(const Log &l, int role, int to) { std::vector<TP> o; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == role && tick_of(l.t[i]) < to) o.push_back({ tick_of(l.t[i]), pitch(l, i) }); return o; }
static std::string hk_route(const char *rels) { return rel_comp(ARPV1, R"({"role":"off"})", MOT, rels); }
static void test_hocket() {
    const int SPAN = span_ticks();
    const std::vector<TP> line = notes_of(render(hk_route("[]"), 40), 1, SPAN);
    const Log l = render(hk_route(R"([{"type":"hocket","a":0,"b":2,"split":"alt","from":0,"to":0}])"), 40);
    const std::vector<TP> a = notes_of(l, 1, SPAN), b = notes_of(l, 3, SPAN);
    assert(line.size() >= 40 && a.size() + b.size() == line.size());
    std::vector<TP> u = a; u.insert(u.end(), b.begin(), b.end()); std::sort(u.begin(), u.end());
    assert(u == line);                                                       /* the union is the line, no note on both */
    for (size_t i = 0; i < line.size(); i++) {                               /* in turn: even notes on a, odd on b */
        const std::vector<TP> &who = i % 2 ? b : a; assert(std::find(who.begin(), who.end(), line[i]) != who.end()); }
    /* Review Focus 3: no bar of the line that had notes goes silent, whatever the split */
    const char *splits[] = { R"("split":"alt")", R"("split":"every","every":3)", R"("split":"mask","mask":"................")", R"("split":"mask","mask":"xxxxxxxxxxxxxxxx")" };
    int bars = 0;
    for (const char *sp : splits) {
        char r[256]; std::snprintf(r, sizeof r, R"([{"type":"hocket","a":0,"b":2,%s,"from":0,"to":0}])", sp);
        const Log x = render(hk_route(r), 40);
        for (int bar = 0; bar < SPAN / 16; bar++) { int nl = 0, nx = 0;
            for (const TP &t : line) if (t.first / 16 == bar) nl++;
            for (int role : { 1, 2, 3 }) for (const TP &t : notes_of(x, role, SPAN)) if (t.first / 16 == bar) nx++;
            assert(nl > 0 && nx == nl); bars++; }
    }
    std::printf("C hocket: alt over %zu line notes, %zu on a and %zu on b in turn, union = the line; %d bars x 4 splits never silent\n", line.size(), a.size(), b.size(), bars);
}
static void test_hocket_mask() {
    const int SPAN = span_ticks();
    const std::vector<TP> line = notes_of(render(hk_route("[]"), 40), 1, SPAN);
    const Log l = render(hk_route(R"([{"type":"hocket","a":0,"b":2,"split":"mask","mask":"x..x.xx.x...xx..","from":0,"to":0}])"), 40);
    const char *m = "x..x.xx.x...xx.."; int na = 0, nb = 0;
    for (const TP &t : line) { const bool on_a = m[t.first % 16] == 'x';
        assert(has_note(l, on_a ? 1 : 3, t.first, t.second) && !has_note(l, on_a ? 3 : 1, t.first)); on_a ? na++ : nb++; }
    /* every 2 over three members: a a b b c c; the third voice (sect) is silent of its own */
    const Log e = render(rel_comp(ARPV1, R"({"role":"off"})", MOT, R"([{"type":"hocket","a":0,"b":2,"c":1,"split":"every","every":2,"from":0,"to":0}])"), 40);
    for (size_t i = 0; i < line.size(); i++) { const int role = ((int)(i / 2) % 3) == 0 ? 1 : ((int)(i / 2) % 3) == 1 ? 3 : 2; assert(has_note(e, role, line[i].first, line[i].second)); }
    std::printf("C hocket mask: x..x.xx.x...xx.. puts %d notes on a and %d on b exactly; every 2 over three voices cycles a a b b c c\n", na, nb);
}
/* hetero doubles what a keeps of a hocket, and no double of a note the density cap dropped */
static void test_hetero_with() {
    const int SPAN = span_ticks();
    const char *v3 = R"({"role":"off"})";
    const Log l = render(rel_comp(ARPV1, v3, MOT, R"([{"type":"hocket","a":0,"b":2,"split":"alt","from":0,"to":0},{"type":"hetero","a":0,"b":1,"offset":30,"ornament":0,"from":0,"to":0}])", R"({"role":"off","lo":50,"hi":74})"), 40);
    int na = 0, nd = 0;
    for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && tick_of(l.t[i]) < SPAN) { na++; bool found = false;
        for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == 2 && std::fabs(l.t[j] - (l.t[i] + 0.03)) < 1e-3 && l.f[j] == l.f[i]) found = true;
        assert(found); nd++; }
    assert(na >= 12 && nd == na);
    /* density: every double on b has its leader note sounding 30 ms before it */
    const Log d = render(rel_comp(ARPV1, v3, MOT, R"([{"type":"hetero","a":0,"b":2,"offset":30,"ornament":0,"from":0,"to":0},{"type":"density","cap":4,"weight":[1,1,3]}])"), 40);
    int nb = 0;
    for (size_t j = 0; j < d.f.size(); j++) if (d.role[j] == 3) { nb++; bool found = false;
        for (size_t i = 0; i < d.f.size(); i++) if (d.role[i] == 1 && std::fabs(d.t[i] + 0.03 - d.t[j]) < 1e-3) found = true;
        assert(found); }
    assert(nb > 0);
    std::printf("C hetero with hocket/density: a's hocket-kept notes are doubled (%d of %d); %d doubles under a density cap, each with its leader note sounding\n", nd, na, nb);
}
static const char *MOT2 = R"("motif":{"basis":"chord","bars":2,"notes":[{"deg":0,"start":0,"len":4},{"deg":2,"start":4,"len":4},{"deg":1,"start":8,"len":4},{"deg":4,"start":12,"len":4},{"deg":4,"start":24,"len":4},{"deg":3,"start":28,"len":2}]})";
static const char *MOT1 = R"("motif":{"basis":"chord","bars":2,"notes":[{"deg":0,"start":0,"len":4},{"deg":2,"start":4,"len":4},{"deg":1,"start":8,"len":4},{"deg":4,"start":12,"len":4}]})";
static void test_call() {
    const int SPAN = span_ticks();
    /* own: a plays bar 1 of a 2-bar phrase; b's arpeggio fills the empty bar 2 (ticks 18..31: 2 sixteenths after a's last note ends), never over a */
    const Log l = render(rel_comp(MELV, ARPV3, MOT1, R"([{"type":"call","a":0,"b":2,"gap":2,"from":0,"to":0}])"), 40);
    int nb = 0;
    for (size_t j = 0; j < l.f.size(); j++) if (l.role[j] == 3 && tick_of(l.t[j]) < SPAN) {
        nb++; const int k = tick_of(l.t[j]); assert(k % 32 >= 18);
        for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1) assert(l.t[j] + l.d[j] <= l.t[i] + 1e-9 || l.t[i] + l.d[i] <= l.t[j] + 1e-9); }
    for (int k = 18; k < 32; k++) assert(has_note(l, 3, k));
    assert(nb == (SPAN / 32) * 14 && !notes_of(l, 1, 40).empty());
    /* half: b plays the motif's second half (degrees 4 and 3, fitted to its register), starting where the answer does (tick 18) */
    const Log h = render(rel_comp(MELV, ARPV3, MOT2, R"([{"type":"call","a":0,"b":2,"source":"half","gap":2,"from":0,"to":0}])"), 40);
    const std::vector<TP> hb = notes_of(h, 3, SPAN);
    for (int c = 0; c < 2; c++) { assert(has_note(h, 3, 32 * c + 18, dm(4, 55, 70)) && has_note(h, 3, 32 * c + 22, dm(3, 55, 70))); }
    assert((int)hb.size() == 2 * (SPAN / 32));
    /* mirror: a's phrase inverted about its first note: degrees 0 -2 -1 -4 */
    const Log m = render(rel_comp(MELV, ARPV3, MOT1, R"([{"type":"call","a":0,"b":2,"source":"mirror","gap":2,"from":0,"to":0}])"), 40);
    const int want[4] = { dm(0, 55, 70), dm(-2, 55, 70), dm(-1, 55, 70), dm(-4, 55, 70) };
    for (int c = 0; c < 2; c++) for (int i = 0; i < 4; i++) assert(has_note(m, 3, 32 * c + 18 + 4 * i, want[i]));
    assert((int)notes_of(m, 3, SPAN).size() == 4 * (SPAN / 32));
    /* trigger enter: nothing before the zone is entered (20 s = bar 8), the answer in the 2 bars after, nothing later */
    const Log z = render(rel_comp(MELV, R"({"role":"off"})", MOT2, R"([{"type":"call","a":0,"b":2,"source":"half","gap":2,"zone":"zA","trigger":"enter"}])"), 40, "zA", "zA", 0.5);
    const std::vector<TP> zb = notes_of(z, 3, 1000);
    assert(!zb.empty()); for (const TP &t : zb) assert(t.first >= 128 && t.first < 160);
    assert(has_note(z, 3, 146) && has_note(z, 3, 150));
    /* the walker leaves the zone at 21 s (bar 8) - the answer still plays out its 2 bars (carry from task 3's review) */
    const Log zl = render(rel_comp(MELV, R"({"role":"off"})", MOT2, R"([{"type":"call","a":0,"b":2,"source":"half","gap":2,"zone":"zA","trigger":"enter"}])"), 40, "zA", "zA", 0.5, 0.525);
    assert(has_note(zl, 3, 146) && has_note(zl, 3, 150)); for (const TP &t : notes_of(zl, 3, 1000)) assert(t.first >= 128 && t.first < 160);
    std::printf("C call: own fills bar 2 (%d notes, none over a), half plays degrees 4 3 at the answer's start, mirror inverts 0 -2 -1 -4, enter answers only in bars 8-9 (%zu notes)\n", nb, zb.size());
}

/* composition 3, task 4: pitch relations. a = voice 0 (arpeggio on every sixteenth, plays first), b = voice 3 (55..70) */
static std::string pr_route(const char *rels, const char *a = ARPV1) { return rel_comp(a, ARPV3, MOT, rels); }
static std::vector<int> by_tick(const Log &l, int role, int n) { std::vector<int> v(n, -1); for (const TP &t : notes_of(l, role, n)) v[t.first] = t.second; return v; }
static bool chord0_tone(int m) { const int c = ((m % 12) + 12) % 12; return c == 2 || c == 5 || c == 9 || c == 0; }
static void test_motion() {
    const int SPAN = span_ticks();
    const Log base = render(pr_route("[]"), 40);
    /* contrary, strength 1: b's move opposes a's last interval (0 when a's is 0 or b is at its register's edge); chord tones, in 55..70 */
    const Log c = render(pr_route(R"([{"type":"motion","a":0,"b":2,"motion":"contrary","strength":1,"from":0,"to":0}])"), 40);
    const std::vector<int> ca = by_tick(c, 1, SPAN), cb = by_tick(c, 3, SPAN); int strict = 0;
    for (int k = 0; k < SPAN; k++) { assert(ca[k] >= 0 && cb[k] >= 55 && cb[k] <= 70 && chord0_tone(cb[k])); }
    for (int k = 1; k < 32; k++) {
        const int da = ca[k] - ca[k - 1], db = cb[k] - cb[k - 1];
        if (da > 0) assert(db <= 0); else if (da < 0) assert(db >= 0); else assert(db == 0);
        if (da * db < 0) strict++;
    }
    assert(strict >= 8);
    /* a that repeats one pitch: b holds */
    const Log r = render(pr_route(R"([{"type":"motion","a":0,"b":2,"motion":"contrary","from":0,"to":0}])", R"({"style":"arpeggio","rate":"16n","lo":50,"hi":74,"grid":[0]})"), 40);
    const std::vector<int> rb = by_tick(r, 3, SPAN); for (int k = 1; k < SPAN; k++) assert(rb[k] == rb[0]);
    /* par3 / par6: a diatonic third (3 or 4 semitones) / sixth (8 or 9) below a, in b's register, on >= 90% of the shared onsets */
    for (int six = 0; six < 2; six++) {
        const Log p = render(pr_route(six ? R"([{"type":"motion","a":0,"b":2,"motion":"par6","from":0,"to":0}])" : R"([{"type":"motion","a":0,"b":2,"motion":"par3","from":0,"to":0}])"), 40);
        const std::vector<int> pa = by_tick(p, 1, SPAN), pb = by_tick(p, 3, SPAN); int ok = 0;
        for (int k = 0; k < SPAN; k++) { assert(pb[k] >= 55 && pb[k] <= 70); const int d = (((pa[k] - pb[k]) % 12) + 12) % 12; if (six ? (d == 8 || d == 9) : (d == 3 || d == 4)) ok++; }
        assert(ok >= SPAN * 9 / 10);
    }
    /* free, and strength 0: the route as it was; strength 0.5: about half the notes move */
    assert(same(base, render(pr_route(R"([{"type":"motion","a":0,"b":2,"motion":"free","from":0,"to":3}])"), 40)));
    assert(same(base, render(pr_route(R"([{"type":"motion","a":0,"b":2,"motion":"par3","strength":0,"from":0,"to":3}])"), 40)));
    const Log h = render(pr_route(R"([{"type":"motion","a":0,"b":2,"motion":"par3","strength":0.5,"from":0,"to":3}])"), 40);
    const std::vector<int> b0 = by_tick(base, 3, 256), b5 = by_tick(h, 3, 256); int n = 0, mv = 0;
    for (int k = 0; k < 256; k++) if (b0[k] >= 0) { n++; if (b5[k] != b0[k]) mv++; }
    assert(n > 100 && mv > n / 4 && mv < n * 3 / 4);
    /* every moved note on every chord (a 4-chord walk): inside 55..70 */
    for (size_t i = 0; i < h.f.size(); i++) if (h.role[i] == 3) assert(pitch(h, i) >= 55 && pitch(h, i) <= 70);
    /* a leader that plays after its follower in the voice order (a = voice 2, b = voice 0): b still reads a's CURRENT pitch, not the previous one */
    { const Log p = render(rel_comp(ARPV1, ARPV3, MOT, R"([{"type":"motion","a":2,"b":0,"motion":"par3","from":0,"to":0}])"), 40);
      const std::vector<int> pa = by_tick(p, 3, SPAN), pb = by_tick(p, 1, SPAN); int ok = 0, nn = 0;
      for (int k = 0; k < SPAN; k++) if (pa[k] >= 0 && pb[k] >= 0) { nn++; const int d = (((pa[k] - pb[k]) % 12) + 12) % 12; if (d == 3 || d == 4) ok++; }
      assert(nn >= SPAN * 9 / 10 && ok >= nn * 9 / 10); }
    std::printf("C motion: contrary opposes a on %d of 31 moves (never with it), par3/par6 are a diatonic 3rd/6th below on >=90%% of %d onsets, strength 0 and free are the route unchanged, 0.5 moved %d of %d notes\n", strict, SPAN, mv, n);
}
static void test_unison() {
    const int SPAN = span_ticks();
    const Log base = render(pr_route("[]"), 40);
    const std::vector<int> b0 = by_tick(base, 3, SPAN + 8);
    /* meet change, unison: the first b note after each chord change (tick 0, tick SPAN) is a's pitch (a's register holds it: 55..70), the rest as before */
    const Log u = render(pr_route(R"([{"type":"unison","a":0,"b":2,"meet":"change","octave":"unison","from":0,"to":3}])"), 40);
    const std::vector<int> ua = by_tick(u, 1, SPAN + 8), ub = by_tick(u, 3, SPAN + 8);
    for (int k : { 0, SPAN }) { assert(ub[k] >= 55 && ub[k] <= 70 && ((ub[k] - ua[k]) % 12 + 12) % 12 == 0); if (ua[k] >= 55 && ua[k] <= 70) assert(ub[k] == ua[k]); }
    for (int k = 0; k < SPAN + 8; k++) if (k != 0 && k != SPAN) assert(ub[k] == b0[k]);
    /* octave: a's pitch class, in b's own register, the octave nearest the note b would have played */
    const Log o = render(pr_route(R"([{"type":"unison","a":0,"b":2,"meet":"change","octave":"octave","from":0,"to":3}])"), 40);
    const std::vector<int> oa = by_tick(o, 1, SPAN + 8), ob = by_tick(o, 3, SPAN + 8);
    for (int k : { 0, SPAN }) { assert(ob[k] >= 55 && ob[k] <= 70 && ((ob[k] - oa[k]) % 12 + 12) % 12 == 0 && std::abs(ob[k] - b0[k]) <= 6); }
    /* never: nothing; cadence with no cadence in the chain: nothing */
    assert(same(base, render(pr_route(R"([{"type":"unison","a":0,"b":2,"meet":"never","from":0,"to":3}])"), 40)));
    assert(same(base, render(pr_route(R"([{"type":"unison","a":0,"b":2,"meet":"cadence","from":0,"to":3}])"), 40)));
    /* cadence on chord 1 only: b meets a at the start of that chord's first bar (tick SPAN), not at tick 0 */
    char cb[4096]; std::snprintf(cb, sizeof cb, R"(,"comp":{"voice":%s,"sect":{"role":"off"},"v3":%s,"bass":{"mode":"off"},%s,"chain":[{"op":"cadence","cad":"full","from":1,"to":1}],"bars":"repeat","relations":[{"type":"unison","a":0,"b":2,"meet":"cadence","from":0,"to":3}]})", ARPV1, ARPV3, MOT);
    const Log k = render(cb, 40); const std::vector<int> ka = by_tick(k, 1, SPAN + 8), kb = by_tick(k, 3, SPAN + 8);
    assert(kb[0] == b0[0] && ((kb[SPAN] - ka[SPAN]) % 12 + 12) % 12 == 0);
    std::printf("C unison: change puts each voice's first note after a chord change on a (pitch %d = %d at tick %d), octave keeps b's register, cadence meets only at the cadence chord, never is nothing\n", ub[SPAN], ua[SPAN], SPAN);
}

/* composition 3, task 5: shared density. voice 0 = arpeggio on every sixteenth, voice 1 = 8n strum of 4, voice 2 = 8n euclid */
static std::string dn_route(const char *rels, const char *sect = R"({"style":"strum","rate":"8n","tones":[0,1,2,3],"spread":0,"lo":45,"hi":75})",
                            const char *v3 = R"({"style":"euclid","rate":"8n","pulses":5,"steps":8,"lo":55,"hi":80})") { return rel_comp(ARPV1, v3, MOT, rels, sect); }
static void bar_counts(const Log &l, int bars, std::vector<std::array<int, 3>> &c) {
    c.assign(bars, {0, 0, 0});
    for (size_t i = 0; i < l.f.size(); i++) { const int b = tick_of(l.t[i]) / 16; if (l.role[i] >= 1 && l.role[i] <= 3 && b < bars) c[b][l.role[i] - 1]++; }
}
static void test_density() {
    const int bars = span_ticks() / 16 - 1;
    std::vector<std::array<int, 3>> c0, c; bar_counts(render(dn_route("[]"), 40), bars, c0);
    const Log d = render(dn_route(R"([{"type":"density","cap":8,"weight":[2,1,1]}])"), 40); bar_counts(d, bars, c);
    int tot = 0, nb = 0, worst = 0;
    for (int b = 1; b < bars; b++) {   /* bar 0 can hold the chord's first notes only */
        assert(c0[b][0] + c0[b][1] + c0[b][2] > 8);
        const int want[3] = { 4, 2, 2 };
        for (int q = 0; q < 3; q++) { worst = std::max(worst, std::abs(c[b][q] - want[q])); assert(std::abs(c[b][q] - want[q]) <= 1); }
        tot += c[b][0] + c[b][1] + c[b][2]; nb++;
    }
    assert(tot <= 8 * nb);
    /* weight 0: that voice's notes past the cap are dropped (it sounds only while the bar is under the cap) */
    const Log z = render(dn_route(R"([{"type":"density","cap":8,"weight":[1,0,1]}])"), 40);
    int zn = 0;
    for (int b = 1; b < bars; b++) { int run = 0;
        for (size_t i = 0; i < z.f.size(); i++) if (tick_of(z.t[i]) / 16 == b && z.role[i] >= 1 && z.role[i] <= 3) { assert(run < 8 || z.role[i] != 2); run++; zn += z.role[i] == 2; } }
    /* cap above what the voices play: nothing changes (quota 16/8/8 holds arp 16, strum 2n 8, euclid <= 8) */
    const char *quiet = R"({"style":"strum","rate":"2n","tones":[0,1,2,3],"spread":0,"lo":45,"hi":75})";
    assert(same(render(dn_route("[]", quiet), 40), render(dn_route(R"([{"type":"density","cap":32,"weight":[2,1,1]}])", quiet), 40)));
    /* every busy voice keeps a note a bar however small the cap or lopsided the weights; weight 0 may go silent */
    int kept = 0;
    for (const char *r : { R"([{"type":"density","cap":1,"weight":[1,1,1]}])", R"([{"type":"density","cap":2,"weight":[4,1,1]}])", R"([{"type":"density","cap":3,"weight":[1,4,1]}])" }) {
        bar_counts(render(dn_route(r), 40), bars, c);
        for (int b = 1; b < bars; b++) for (int q = 0; q < 3; q++) { assert(c[b][q] >= 1); kept++; }
    }
    bar_counts(render(dn_route(R"([{"type":"density","cap":1,"weight":[1,0,1]}])"), 40), bars, c);
    for (int b = 1; b < bars; b++) assert(c[b][0] >= 1 && c[b][2] >= 1 && c[b][1] <= 1);
    std::printf("C density: cap 8 weights 2/1/1 over %d bars - %.1f notes a bar (was %d), shares within %d of 4/2/2; weight 0 past the cap drops its notes (%d heard); cap 32 changes nothing; %d voice-bars each keep a note\n",
                nb, (double)tot / nb, c0[1][0] + c0[1][1] + c0[1][2], worst, zn, kept);
}

/* composition 3, Task 6: a voice whose material comes from a relation is at Free's level too. The follower (voice 2, sect) alone
   on the engine, dry: its leader (voice 1) has no instrument, so only what the relation gives voice 2 is heard. The leader is
   sparse (a melody, 4 notes a bar) or dense (an arpeggio, 16n); canon and heterophony replay it, hocket deals it among members.
   Each within 2 dB of voice 2's Free line (what level_db measures for it) on fm, am and metal */
static double rel_db(const char *sy, const char *leader, const char *rels, double secs) {
    char patch[4096], route[8192];
    std::snprintf(patch, sizeof patch, R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"bed":{"on":false},"zones":{"on":false},
        "fx":{"delayWet":0,"revWet":0},"fx2":{"delayWet":0,"revWet":0},"fx3":{"delayWet":0,"revWet":0},"morph":{"on":false},
        "voice":{"on":false},"sect":{"on":true,"synth":"%s","harm":%g,"index":%g},"v3":{"on":false},
        "comp":{"bass":{"mode":"off"},"voice":%s,"sect":{"role":"off"},"v3":{"role":"off"},%s,"chain":[],"bars":"repeat","relations":%s}})",
        sy, hd(sy, 0), hd(sy, 1), leader, MOT, rels);
    std::snprintf(route, sizeof route, R"({"type":"Feature","geometry":{"type":"LineString","coordinates":[[29.0,41.0],[29.004,41.0]]},"properties":{"id":"r1","kind":"route","name":"R","patch":%s}})", patch);
    fs_engine *e = fs_engine_create(48000, 128); fs_engine_upsert(e, route);
    const int blocks = (int)(secs * 48000 / 128); double s = 0; long long n = 0;
    for (int b = 0; b < blocks; b++) {
        if (b % 40 == 0) fs_engine_step(e, 29.0 + 0.004 * b / blocks, 41.0);
        fs_engine_process(e, 128);
        if (b >= 375) { const float *l = fs_engine_out(e, 0); for (int i = 0; i < 128; i++) { s += (double)l[i] * l[i]; n++; } }
    }
    fs_engine_destroy(e); return 10 * std::log10(s / std::max(1LL, n) + 1e-30);
}
static void test_relation_levels() {
    static const struct { const char *n, *leader; } LD[] = { { "melody", R"({"role":"melody","lo":50,"hi":81})" },
        { "arp16", R"({"style":"arpeggio","rate":"16n","lo":55,"hi":84,"grid":[0,1,2,3,0,1,2,3,0,1,2,3,0,1,2,3]})" } };
    static const struct { const char *n, *r; } RL[] = {
        { "canon", R"([{"type":"canon","a":0,"b":1,"delay":8}])" }, { "hetero", R"([{"type":"hetero","a":0,"b":1,"offset":30,"ornament":0}])" },
        { "hocket2", R"([{"type":"hocket","a":0,"b":1,"split":"alt"}])" }, { "hocket3", R"([{"type":"hocket","a":0,"b":1,"c":2,"split":"alt"}])" } };
    double worst = 0; const char *wn = "";
    std::printf("C relation levels (member - Free, dB, voice 2):");
    for (const char *sy : { "fm", "am", "metal" }) {
        const double fr = level_db(sy, "", 41); std::printf("\n  %-6s", sy);
        for (auto &l : LD) for (auto &r : RL) {
            const double d = rel_db(sy, l.leader, r.r, 9) - fr; std::printf(" %s/%s %+.1f", l.n, r.n, d);
            if (std::fabs(d) > std::fabs(worst)) { worst = d; wn = r.n; }
        }
    }
    std::printf("\nC relation levels: the furthest from Free %+.1f dB (%s)\n", worst, wn);
    assert(std::fabs(worst) <= 2.0);
}
/* Task 6: the patch read with every relation worked out (64 chords overridden, 7 relations), warm, under 1 ms; and a relation
   edit reads the gains a fresh solve gives (the memo holds what the hits decide, so an edit re-solves only what it changed) */
static void test_relation_read() {
    auto ms = [](std::chrono::steady_clock::time_point t0) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    double worst = 0, cold = 0;
    for (const char *sy : { "fm", "formant", "metal" }) {
        std::string prog = "[", over = "{"; for (int i = 0; i < 64; i++) { prog += std::string(i ? "," : "") + R"({"r":0,"q":"m7"})";
            over += std::string(i ? "," : "") + "\"" + std::to_string(i) + "\":{\"voice\":{\"style\":\"" + (i % 3 == 0 ? "strum" : i % 3 == 1 ? "swells" : "arpeggio") + "\"}}"; }
        prog += "]"; over += "}";
        const char *rels = R"([{"type":"canon","a":0,"b":2,"delay":8},{"type":"canon","a":1,"b":0,"delay":4},{"type":"hetero","a":2,"b":1,"offset":30,"ornament":0.4},{"type":"hetero","a":0,"b":1},
            {"type":"hocket","a":1,"b":0,"c":2,"split":"alt"},{"type":"call","a":0,"b":1},{"type":"density","cap":8}])";
        std::string r = std::string(R"({"version":17,"tempo":96,"key":50,"prog":)") + prog + R"(,"voice":{"on":true,"synth":")" + sy + R"("},"sect":{"on":true,"synth":")" + sy + R"("},"v3":{"on":true,"synth":")" + sy +
            R"("},"zones":{"on":false},"bed":{"on":false},"comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum"},"v3":{"style":"swells"},"over":{"chord":)" + over + R"(},"relations":)" + rels + "}}";
        fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128);
        auto t0 = std::chrono::steady_clock::now(); const int id = fs_piece_add_route(pc, r.c_str()); cold = std::max(cold, ms(t0));
        for (int rep = 0; rep < 5; rep++) { t0 = std::chrono::steady_clock::now(); fs_piece_set_route(pc, id, r.c_str()); worst = std::max(worst, ms(t0)); }
        float rg[36]; fs_piece_test_route_rgains(pc, id, rg); int solved = 0; for (float x : rg) solved += x > 0;
        std::printf("C relation read %-7s: %d of 36 relation gains solved\n", sy, solved); assert(solved == 7);   /* 2 canons, 2 heterophonies, a hocket of 3 members: the call and density have no material to level */
        fs_destroy(pc);
    }
    std::printf("C relation read: worst %.2f ms warm (64 chords overridden, 7 relations; fm, formant, metal), cold %.2f ms\n", worst, cold);
    assert(worst < 1.0);
    /* the memo: a relation edit, read after the unedited patch, is the fresh solve */
    auto patch = [](const char *rels) { char b[4096]; std::snprintf(b, sizeof b, R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"bed":{"on":false},"zones":{"on":false},
        "voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"metal","harm":4.1,"index":1.2},"v3":{"on":true,"synth":"formant","harm":0.5,"index":0.5},
        "comp":{"bass":{"mode":"off"},"voice":{"role":"melody","lo":50,"hi":81},"sect":{"style":"arpeggio","rate":"16n"},"v3":{"style":"swells"},%s,"relations":%s}})", MOT, rels); return std::string(b); };
    const std::string A = patch(R"([{"type":"canon","a":0,"b":2},{"type":"hocket","a":1,"b":0,"split":"alt"}])");
    const std::string B[] = { patch(R"([{"type":"canon","a":1,"b":2},{"type":"hocket","a":1,"b":0,"split":"alt"}])"), patch(R"([{"type":"canon","a":0,"b":2},{"type":"hocket","a":1,"b":0,"c":2,"split":"alt"}])"),
        patch(R"([{"type":"canon","a":0,"b":2},{"type":"hocket","a":1,"b":0,"split":"every","every":2}])"), patch(R"([{"type":"canon","a":0,"b":2},{"type":"hocket","a":1,"b":0,"split":"alt"},{"type":"hetero","a":1,"b":2}])"),
        patch(R"([{"type":"hocket","a":1,"b":0,"split":"alt"}])"), patch(R"([{"type":"canon","a":0,"b":2,"delay":4,"trans":3},{"type":"hocket","a":1,"b":0,"split":"alt"}])") };
    const char *what[] = { "canon leader", "hocket third member", "hocket split", "relation added", "relation removed", "canon delay (same material)" };
    fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128);
    const int id = fs_piece_add_route(pc, A.c_str()); int moved = 0;
    for (int i = 0; i < 6; i++) {
        fs_piece_set_route(pc, id, A.c_str()); fs_piece_set_route(pc, id, B[i].c_str());
        float got[36], fresh[36], a[36], c0[3], c1[3];
        fs_piece_test_route_rgains(pc, id, got); fs_piece_test_rgains(B[i].c_str(), fresh); fs_piece_test_rgains(A.c_str(), a);
        fs_piece_test_route_gains(pc, id, c0); fs_piece_test_gains(B[i].c_str(), 0, 0, 0, c1);
        for (int k = 0; k < 36; k++) { if (got[k] != fresh[k]) std::printf("C relation memo: %s slot %d %g, fresh %g\n", what[i], k, got[k], fresh[k]); assert(got[k] == fresh[k]); }
        for (int q = 0; q < 3; q++) assert(c0[q] == c1[q]);
        bool mv = false; for (int k = 0; k < 36; k++) mv = mv || got[k] != a[k]; moved += mv;
    }
    fs_destroy(pc);
    std::printf("C relation memo: 6 relation edits read after the unedited patch have a fresh solve's gains; %d moved them (the delay edit keeps the material, so it does not)\n", moved);
    assert(moved == 5);
}

/* composition 4, task 2: ostinato and chorale */
static const char *ONLY1 = R"("sect":{"role":"off"},"v3":{"role":"off"},"bass":{"mode":"off"})";
static std::vector<int> sorted_bar(const Log &l, int b) { std::vector<int> n = bar_notes(l, 1, b); std::sort(n.begin(), n.end()); return n; }
static void test_ostinato() {
    const int CB = span_ticks() / 16;   /* chord 1 (G maj7: 55 59 62 66) starts at this bar */
    auto ost = [&](const char *refit, const char *bars) { char b[1024]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"style":"ostinato","rate":"4n","lo":50,"hi":74,"refit":"%s","grid":[0,2,1,3]},%s%s})", refit, ONLY1, bars); return render(b, 40); };
    const Log d = ost("degree", ""), t = ost("transpose", "");
    const std::vector<int> a0 = bar_notes(d, 1, 0), a1 = bar_notes(d, 1, CB), t0 = bar_notes(t, 1, 0), t1 = bar_notes(t, 1, CB);
    assert((a0 == std::vector<int>{ 50, 57, 53, 60 }) && (t0 == a0));                       /* D A F C on Dm7, both refits */
    assert(a1 == (std::vector<int>{ 55, 62, 59, 66 }));                                     /* degrees on the new chord: G D B F# */
    assert(t1 == (std::vector<int>{ 55, 62, 58, 65 }));                                     /* the cell moved by the root step (+5), intervals 0 7 3 10 exact */
    for (int b = 1; b < CB; b++) assert(bar_notes(d, 1, b) == a0 && bar_notes(t, 1, b) == t0);   /* develop is on (default): an ostinato still repeats */
    std::printf("C ostinato: cell 0 2 1 3 = D A F C; chord 2 degree refit G D B F#, transpose G D Bb E (intervals exact); %d bars identical under develop\n", CB);
}
static int motion(const std::vector<int> &a, const std::vector<int> &b) { int m = 0; for (size_t i = 0; i < a.size(); i++) m += std::abs(a[i] - b[i]); return m; }
static void test_chorale() {
    auto cho = [&](const char *extra) { char b[1024]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"style":"chorale","restrike":"1n","len":1,"lo":40,"hi":76,%s},%s})", extra, ONLY1); return render(b, 40); };
    const Log c = cho(R"("voicing":"close","voices":4,"strict":0)"), o = cho(R"("voicing":"open","voices":4,"strict":0)"), d2 = cho(R"("voicing":"drop2","voices":4,"strict":0)");
    assert(sorted_bar(c, 0) == (std::vector<int>{ 50, 53, 57, 60 }));
    assert(sorted_bar(o, 0) == (std::vector<int>{ 50, 57, 65, 72 }));
    assert(sorted_bar(d2, 0) == (std::vector<int>{ 45, 50, 53, 60 }));
    /* held to the next restrike: a bar long (len 1) */
    for (size_t i = 0; i < c.f.size(); i++) if (c.role[i] == 1) assert(std::fabs(c.d[i] - 2.5) < 1e-6);
    /* Review Focus 1: 6 voices on a 4-tone chord - doubled in other octaves, no unisons, inside lo..hi, every voicing */
    int doubled = 0, bars = 0;
    for (const char *vo : { "close", "open", "drop2" }) for (const char *st : { "0", "1" }) {
        char e[128]; std::snprintf(e, sizeof e, R"("voicing":"%s","voices":6,"strict":%s)", vo, st);
        const Log s = cho(e);
        for (int b = 0; b < 16; b++) {
            const std::vector<int> n = sorted_bar(s, b); if (n.empty()) continue;
            bars++; assert(n.size() == 5);   /* fm: its own voice and a pool of 4 */
            for (size_t i = 0; i < n.size(); i++) { assert(n[i] >= 40 && n[i] <= 76); if (i) assert(n[i] != n[i - 1]); }
            std::set<int> pcs; for (int m : n) pcs.insert(m % 12); if (pcs.size() < n.size()) doubled++;
        }
    }
    assert(bars > 30 && doubled >= bars / 2 && doubled < bars);   /* the 4-tone chords double a tone; the m9 has five */
    /* strict 1: less total motion between consecutive chords than strict 0 */
    int m0 = 0, m1 = 0;
    const Log s0 = cho(R"("voicing":"close","voices":4,"strict":0)"), s1 = cho(R"("voicing":"close","voices":4,"strict":1)");
    for (int b = 1; b < 16; b++) { const auto p0 = sorted_bar(s0, b - 1), q0 = sorted_bar(s0, b), p1 = sorted_bar(s1, b - 1), q1 = sorted_bar(s1, b);
        if (p0.size() == 4 && q0.size() == 4 && p1.size() == 4 && q1.size() == 4) { m0 += motion(p0, q0); m1 += motion(p1, q1); } }
    assert(m0 > 0 && m1 < m0);
    /* final review 3: a chorale asks no more voices than the synth has (fm 5, metal 3), so none re-attacks another at the same time */
    for (const char *sy : { "fm", "metal" }) for (int nv = 2; nv <= 6; nv++) {
        char b[512], buf[8192]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":{"style":"chorale","restrike":"1n","len":1,"lo":40,"hi":76,"voices":%d},%s})", nv, ONLY1);
        std::snprintf(buf, sizeof buf, ROUTE, b); std::string pj(buf); const std::string was = R"("voice":{"on":true,"synth":"fm"})";
        pj.replace(pj.find(was), was.size(), std::string(R"("voice":{"on":true,"synth":")") + sy + "\"}");
        unsigned seed = 11; Log l; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, lg, &l);
        const int r = fs_piece_add_route(pc, pj.c_str()); for (int k = 0; k < (int)(20 * 48000 / 128); k++) { fs_piece_walk(pc, r, k / 7500.0, 0); fs_process(pc, 128); } fs_destroy(pc);
        const int cap = !std::strcmp(sy, "fm") ? 5 : 3;
        for (int bar = 0; bar < 6; bar++) { const auto n = sorted_bar(l, bar); if (n.empty()) continue; assert((int)n.size() == std::min(nv, cap)); for (size_t i = 1; i < n.size(); i++) assert(n[i] != n[i - 1]); }
    }
    std::printf("C chorale: 2..6 voices play at most 5 on fm and 3 on metal, all distinct\n");
    std::printf("C chorale: close 50 53 57 60, open 50 57 65 72, drop2 45 50 53 60; 6 voices on 4 tones (5 sound on fm): %d bars, all doubled, no unisons, inside 40..76; held a bar; voice-leading motion %d (strict 1) vs %d (strict 0)\n", bars, m1, m0);
}

/* composition 4, task 3: tintinnabuli and pointillist */
static void test_tintinnabuli() {
    const int CB = span_ticks() / 16;
    auto tin = [&](const char *lead, const char *mode) { char b[1024]; std::snprintf(b, sizeof b, R"(,"comp":{"voice":%s,"sect":{"style":"tintinnabuli","answers":0,"tmode":"%s","lo":40,"hi":70},"v3":{"role":"off"},"bass":{"mode":"off"}})", lead, mode); return render(b, 40); };
    const char *OST = R"({"style":"ostinato","rate":"4n","lo":50,"hi":74,"grid":[0,2,1,3]})";
    /* the melody D A F C on Dm7 (triad D F A): nearest triad tone above / below each, in 40..70, same time and length */
    const Log a = tin(OST, "above"), b = tin(OST, "below"), l = tin(OST, "alt");
    assert(bar_notes(a, 1, 0) == (std::vector<int>{ 50, 57, 53, 60 }));
    assert(bar_notes(a, 2, 0) == (std::vector<int>{ 53, 62, 57, 62 }));
    assert(bar_notes(b, 2, 0) == (std::vector<int>{ 45, 53, 50, 57 }));
    assert(bar_notes(l, 2, 0) == (std::vector<int>{ 53, 53, 57, 57 }));   /* above, below, above, below */
    for (size_t i = 0, j = 0; i < a.f.size(); i++) if (a.role[i] == 2) { while (a.role[j] != 1 || std::fabs(a.t[j] - a.t[i]) > 1e-9) j++; assert(std::fabs(a.d[j] - a.d[i]) < 1e-9); }
    /* a Free voice is answered too: every T note sounds with a Free note, the nearest triad tone above it, not equal to it */
    const Log f = tin(R"({"style":"free"})", "above");
    int n = 0;
    for (size_t i = 0; i < f.f.size(); i++) if (f.role[i] == 2 && f.t[i] < CB * 2.5 - 1e-6) {
        int m = -1; for (size_t j = 0; j < f.f.size(); j++) if (f.role[j] == 1 && std::fabs(f.t[j] - f.t[i]) < 1e-9) m = (int)std::lround(midi(f.f[j]));
        const int t = (int)std::lround(midi(f.f[i])); assert(m >= 0 && t != m && t >= 40 && t <= 70);
        int d = 1; while (!(((m + d) % 12 == 2) || ((m + d) % 12 == 5) || ((m + d) % 12 == 9))) d++;
        assert((t - m - d) % 12 == 0); n++;
    }
    assert(n > 3);
    std::printf("C tintinnabuli: D A F C -> above F D A D, below A F D A, alt F F A A (40..70, same time and length); a Free voice answered too (%d notes in chord 1)\n", n);
}
static void test_pointillist() {
    const int CB = span_ticks() / 16;
    auto pt = [&](const char *sil, int seed) { char b[1024]; std::snprintf(b, sizeof b, R"(,"comp":{"seed":%d,"voice":{"style":"pointillist","silence":%s,"plen":0.1,"lo":50,"hi":74},%s})", seed, sil, ONLY1); return render(b, 40); };
    const Log a = pt("[0.3,0.9]", 1), a2 = pt("[0.3,0.9]", 1), o = pt("[0.3,0.9]", 2), r = pt("[0.625,0.625]", 1);
    const double s16 = 60.0 / 96 / 4;
    int n = 0; double prev = -1;
    for (size_t i = 0; i < a.f.size(); i++) if (a.role[i] == 1) {
        assert(std::fabs(a.d[i] - 0.1) < 1e-6);
        if (prev >= 0) { const double g = a.t[i] - prev; assert(g >= 0.3 - s16 - 1e-9 && g <= 0.9 + s16 + 1e-9); }
        prev = a.t[i]; n++;
        if (a.t[i] < CB * 2.5 - 1e-6) { const int pc = (int)std::lround(midi(a.f[i])) % 12; assert(pc == 2 || pc == 5 || pc == 9 || pc == 0); }
    }
    assert(n > 20 && same(a, a2) && !same(a, o));
    prev = -1; for (size_t i = 0; i < r.f.size(); i++) if (r.role[i] == 1) { if (prev >= 0) assert(std::fabs(r.t[i] - prev - 0.625) < 1e-9); prev = r.t[i]; }
    std::printf("C pointillist: %d onsets, every gap in 0.3..0.9 s (+-1/16), chord tones, same seed same notes, other seed differs; 0.625..0.625 is a regular pulse\n", n);
    /* final review 7: ornaments fire at the defaults (its room was a hidden rate's) and stay before the next onset */
    { char b[512]; std::snprintf(b, sizeof b, R"(,"comp":{"seed":1,"voice":{"style":"pointillist","orn":"grace","orn_every":1,"lo":50,"hi":74},%s})", ONLY1);
      const Log l = render(b, 40); std::vector<size_t> pl; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1) pl.push_back(i);
      int g = 0; for (size_t i = 0; i < pl.size(); i++) { if (std::fabs(l.d[pl[i]] - 0.078125) < 1e-9) g++; if (i + 1 < pl.size()) assert(l.t[pl[i]] + l.d[pl[i]] <= l.t[pl[i + 1]] + 1e-9); }
      std::printf("C pointillist: orn grace at the defaults - %d graces in %zu notes, each ending before the next onset\n", g, pl.size()); assert(g >= 8); }
}

/* ---- composition 4: ornaments, glides, microtonal offsets ---- */
static std::string orn_voice(const char *extra, const char *rate = "4n", double len = 0.5) {
    char b[1024]; std::snprintf(b, sizeof b, R"(,"comp":{"seed":1,"voice":{"style":"arpeggio","rate":"%s","len":%g,"lo":50,"hi":74,"grid":[0,1,2,3],%s},%s})", rate, len, extra, ONLY1);
    return b;
}
static void test_ornaments() {
    const double U = 0.078125, S16 = 0.15625;   /* 1/32 and a sixteenth at 96 bpm */
    const Log base = render(orn_voice(R"("orn":"none")"), 40);
    std::vector<size_t> pl; for (size_t i = 0; i < base.f.size(); i++) if (base.role[i] == 1) pl.push_back(i);
    assert(pl.size() > 40 && same(base, render(orn_voice(R"("orn":"none","orn_every":1)"), 40)));   /* none: untouched */
    auto notes = [&](const Log &l, double a, double b) { std::vector<size_t> o; for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && l.t[i] > a - 1e-9 && l.t[i] < b - 1e-9) o.push_back(i); return o; };
    auto gap_ok = [&](const Log &l) { for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1) { const double nb = (std::floor(l.t[i] / 0.625 + 1e-9) + 1) * 0.625; assert(l.t[i] + l.d[i] <= nb + 1e-9); } };
    /* grace: every 2nd note is the scale tone above, 1/32, then the note after it, ending where it did */
    { const Log g = render(orn_voice(R"("orn":"grace","orn_every":2)"), 40); int ng = 0; gap_ok(g);
      for (size_t k = 0; k < pl.size(); k++) {
          const size_t b = pl[k]; const auto at = notes(g, base.t[b], base.t[b] + 0.3);
          if (at.size() == 1) { assert(g.f[at[0]] == base.f[b] && g.d[at[0]] == base.d[b]); continue; }
          assert(at.size() == 2); ng++;
          assert(std::fabs(g.d[at[0]] - U) < 1e-9 && std::fabs(g.t[at[1]] - (base.t[b] + U)) < 1e-9);          /* short, just before */
          const int st = pitch(g, at[0]) - pitch(g, at[1]); assert(st >= 1 && st <= 2);                           /* one scale step up */
          assert(g.f[at[1]] == base.f[b] && std::fabs(g.t[at[1]] + g.d[at[1]] - (base.t[b] + base.d[b])) < 1e-9);
      }
      assert(ng >= (int)pl.size() / 2 - 2 && ng <= (int)pl.size() / 2 + 2);
      std::printf("C ornaments: grace every 2nd note - %d graces in %zu notes, each a 1/32 one scale step up before its note\n", ng, pl.size()); }
    /* trill: the note's length filled with alternating pitches at 1/32 */
    { const Log t = render(orn_voice(R"("orn":"trill","orn_every":1)"), 40); gap_ok(t); int nt = 0;
      for (size_t k = 0; k < pl.size(); k++) {
          const size_t b = pl[k]; const auto at = notes(t, base.t[b], base.t[b] + 0.6); assert(at.size() >= 3);
          double sum = 0; for (size_t j = 0; j < at.size(); j++) {
              sum += t.d[at[j]]; assert(std::fabs(t.t[at[j]] - (base.t[b] + j * U)) < 1e-9);
              assert(j % 2 ? pitch(t, at[j]) > pitch(base, b) && pitch(t, at[j]) - pitch(base, b) <= 2 : t.f[at[j]] == base.f[b]);
              if (j + 1 < at.size()) assert(std::fabs(t.d[at[j]] - U) < 1e-9);
          }
          assert(std::fabs(sum - base.d[b]) < 1e-9); nt++;
      }
      std::printf("C ornaments: trill - %d notes each filled with alternating pitches every 1/32, summing to the note's length\n", nt); }
    /* mordent: note, tone above, note in the first 3/32 */
    { const Log m = render(orn_voice(R"("orn":"mordent","orn_every":1)"), 40); gap_ok(m);
      for (size_t k = 0; k < pl.size(); k++) {
          const size_t b = pl[k]; const auto at = notes(m, base.t[b], base.t[b] + 0.6); assert(at.size() == 3);
          assert(m.f[at[0]] == base.f[b] && m.f[at[2]] == base.f[b] && pitch(m, at[1]) > pitch(base, b));
          assert(std::fabs(m.d[at[0]] - U) < 1e-9 && std::fabs(m.d[at[1]] - U) < 1e-9 && std::fabs(m.t[at[2]] - (base.t[b] + 2 * U)) < 1e-9);
          assert(std::fabs(m.t[at[2]] + m.d[at[2]] - (base.t[b] + base.d[b])) < 1e-9);
      }
      std::printf("C ornaments: mordent - note, tone above, note, the first two 1/32 each\n"); }
    /* chance: orn_every 0 and prob 0.5: about half, the same seed the same notes, another seed other notes */
    { const std::string a = orn_voice(R"("orn":"grace","orn_every":0,"orn_prob":0.5)");
      const Log x = render(a, 40), y = render(a, 40); int ng = 0; for (size_t i = 0; i < x.f.size(); i++) if (x.role[i] == 1 && std::fabs(x.d[i] - U) < 1e-9) ng++;
      std::string o = a; o.replace(o.find("\"seed\":1"), 8, "\"seed\":7");
      const double share = (double)ng / pl.size();
      assert(same(x, y) && !same(x, render(o, 40)) && share > 0.3 && share < 0.7);
      std::printf("C ornaments: prob 0.5 - %.0f%% of notes graced; same seed same notes, another seed differs\n", 100 * share); }
    /* a 16n arpeggio with a trill (at 2x speed too) never crosses its next step */
    for (const char *sp : { R"("orn":"trill","orn_every":1)", R"("orn":"trill","orn_every":1,"orn_speed":2)", R"("orn":"mordent","orn_every":1,"orn_speed":2)", R"("orn":"grace","orn_every":1,"orn_speed":0.5)" }) {
        const Log t = render(orn_voice(sp, "16n", 0.9), 30); int n = 0;
        for (size_t i = 0; i < t.f.size(); i++) if (t.role[i] == 1) {
            const double nb = (std::floor(t.t[i] / S16 + 1e-9) + 1) * S16; assert(t.t[i] + t.d[i] <= nb + 1e-9); n++; }
        assert(n > 40);
    }
    std::printf("C ornaments: at 16n, trills, mordents and graces (0.5-2x speed) end before the voice's next step\n");
}

/* the audio of voice 2 alone (chord 1 silent when `quiet`); the notes it played */
struct Aud { std::vector<float> x; std::vector<double> t, f, vel; };
static void audv(void *p, int role, double f, double, double t, double vel) { if (role == 2) { Aud *o = (Aud *)p; o->t.push_back(t); o->vel.push_back(vel); o->f.push_back(f); } }
static Aud audio_run(const char *synth, double harm, double index, const char *st, double secs, bool quiet) {
    char patch[4096];
    std::snprintf(patch, sizeof patch, R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"bed":{"on":false},"zones":{"on":false},
        "fx":{"delayWet":0,"revWet":0},"fx2":{"delayWet":0,"revWet":0},"fx3":{"delayWet":0,"revWet":0},"morph":{"on":false},
        "voice":{"on":false},"sect":{"on":true,"synth":"%s","harm":%g,"index":%g},"v3":{"on":false},
        "comp":{"bars":"repeat","bass":{"mode":"off"},"sect":%s%s}})", synth, harm, index, st, quiet ? R"(,"over":{"chord":{"0":{"sect":{"role":"off"}}}})" : "");
    unsigned seed = 11; Aud o; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, audv, &o);
    const int r = fs_piece_add_route(pc, patch); const int blocks = (int)(secs * 48000 / 128);
    o.x.reserve(blocks * 128);
    for (int b = 0; b < blocks; b++) { fs_piece_walk(pc, r, (double)b / blocks, 0); fs_process(pc, 128); const float *out = fs_out(pc, 0); o.x.insert(o.x.end(), out, out + 128); }
    fs_destroy(pc); return o;
}
/* the pitch (Hz) over [t, t+win): positive-going zero crossings, interpolated; 0 when under 3 */
static double zc_pitch(const std::vector<float> &x, double t, double win) {
    const long long a = (long long)std::llround(t * 48000), b = std::min((long long)x.size() - 1, (long long)std::llround((t + win) * 48000));
    double first = -1, last = -1; int n = 0;
    for (long long i = std::max(1LL, a); i <= b; i++) if (x[i - 1] < 0 && x[i] >= 0) { const double c = (double)(i - 1) + -x[i - 1] / (double)(x[i] - x[i - 1]); if (first < 0) first = c; last = c; n++; }
    return n < 3 ? 0 : (n - 1) * 48000.0 / (last - first);
}
static std::string glide_st(const char *grid, double ms, const char *iv) {
    char b[512]; std::snprintf(b, sizeof b, R"({"style":"arpeggio","rate":"2n","len":0.6,"lo":55,"hi":75,"grid":%s,"glide":%g,"glide_iv":"%s"})", grid, ms, iv); return b;
}
static void test_glides() {
    auto track = [&](const Aud &a, size_t k, double dt) { return zc_pitch(a.x, a.t[k] + dt, 0.02); };
    auto run = [&](const char *grid, double ms, const char *iv) { return audio_run("fm", 1, 0.01, glide_st(grid, ms, iv).c_str(), 14, false); };
    /* D A (a 7-semitone leap) with glide 120 ms: continuous, the pitch passes through the way between, then holds */
    { const Aud a = run("[0,2]", 120, "all"); int n = 0;
      for (size_t k = 1; k + 1 < a.t.size() && k < 8; k++) {
          const double f0 = a.f[k - 1], f1 = a.f[k], up = f1 > f0 ? 1 : -1; double prev = f0; int mid = 0;
          for (double dt = 0.012; dt <= 0.116; dt += 0.012) {
              const double p = track(a, k, dt); assert(p > 0);
              assert((p - prev) * up > -0.03 * prev);                                  /* never turns back */
              if ((p - f0) * up > 0.1 * std::fabs(f1 - f0) && (f1 - p) * up > 0.1 * std::fabs(f1 - f0)) mid++;
              prev = p;
          }
          assert(mid >= 4);                                                            /* most of the windows between the two pitches */
          assert(std::fabs(track(a, k, 0.16) / f1 - 1) < 0.02 && std::fabs(track(a, k, 0.3) / f1 - 1) < 0.01);   /* arrived by ~120-160 ms */
          assert(std::fabs(track(a, k, 0.012) / f1 - 1) > 0.05);                       /* started at the old pitch, not the new */
          n++;
      }
      assert(n >= 5);
      const Aud c = run("[0,2]", 0, "all");                                            /* control: no glide, the new pitch within 40 ms */
      for (size_t k = 1; k < 6; k++) assert(std::fabs(track(c, k, 0.04) / c.f[k] - 1) < 0.02);
      std::printf("C glides: fm D<->A at 120 ms - %d notes slid monotonically from the old pitch through the middle to the new by 160 ms; no glide: new pitch by 40 ms\n", n); }
    /* steps only skips leaps; leaps only skips steps */
    { auto glided = [&](const char *grid, const char *iv) { const Aud a = run(grid, 120, iv); int g = 0, p = 0;
          for (size_t k = 1; k < 4; k++) { const double r = track(a, k, 0.03) / a.f[k] - 1; if (std::fabs(r) > 0.04) g++; else p++; } return g > 0 && p == 0 ? 1 : p > 0 && g == 0 ? 0 : -1; };
      assert(glided("[3,4]", "steps") == 1 && glided("[0,2]", "steps") == 0 && glided("[0,2]", "leaps") == 1 && glided("[3,4]", "leaps") == 0 && glided("[0,2]", "all") == 1);
      std::printf("C glides: steps-only glides a 2-semitone move and skips a leap; leaps-only the reverse\n"); }
    /* no onset spike above a clean attack: the high band as a note starts, over what it was just before, per unit of velocity, against
       a clean attack at the pitch it starts from (a glide starts at the old pitch; a plain change at its own, here the old note's too) */
    { const char *ST = R"({"style":"arpeggio","rate":"8n","len":0.9,"lo":55,"hi":70,"grid":[0,2,0,2,0,2,0,2,0,2,0,2,0,2,0,2],"glide":120})";
      auto clean = [&](const char *g, double &f) { char b[256]; std::snprintf(b, sizeof b, R"({"style":"arpeggio","rate":"1n","len":0.3,"lo":55,"hi":70,"grid":[%s]})", g);
          const Onsets o = onset_run("fm", b); f = o.f[0]; return onset_peak(o, 0, false, false) / o.vel[0]; };
      double fa, fb; const double ca = clean("0", fa), cb = clean("2", fb);
      auto ratio = [&](const char *st, int &n) { const Onsets o = onset_run("fm", st); double most = 0; n = 0;
          for (size_t k = 1; k < o.t.size() && o.t[k] < o.t[0] + 5; k++) { const double sf = o.f[k - 1] /* the pitch the note starts at */, c = o.f[k] != fa && o.f[k] != fb ? 0 : sf == fa ? ca : sf == fb ? cb : 0; if (c == 0) break; most = std::max(most, onset_peak(o, k, false, true) / o.vel[k] / c); n++; }
          return most; };
      int n; const double g = ratio(ST, n);
      std::printf("C glides: onsets - %d glided notes, the largest rise in the highs x%.2f a clean attack\n", n, g);
      assert(n >= 8 && g <= 1.0); }
    /* a sampler voice and a chord-voice pool have no continuous pitch: the glide setting changes nothing there */
    { const char *S = R"({"style":"arpeggio","rate":"2n","len":0.6,"lo":55,"hi":75,"grid":[0,2],"glide":%d})"; char a[256], b[256]; std::snprintf(a, sizeof a, S, 0); std::snprintf(b, sizeof b, S, 120);
      const Aud x = audio_run("s-resonator", 0.5, 0.5, a, 12, false), y = audio_run("s-resonator", 0.5, 0.5, b, 12, false);
      assert(x.t.size() > 6 && x.t == y.t && x.f == y.f && x.x == y.x);
      const char *P = R"({"style":"strum","rate":"2n","glide":%d})"; std::snprintf(a, sizeof a, P, 0); std::snprintf(b, sizeof b, P, 120);
      const Aud u = audio_run("fm", 1, 4, a, 12, false), v = audio_run("fm", 1, 4, b, 12, false);
      assert(u.t.size() > 6 && u.x == v.x);
      std::printf("C glides: a sampler voice and a strummed chord-voice pool - audio bit-identical with and without glide (plain note change)\n"); }
    /* slide: the ornament ramps into the note from a third below over a sixteenth */
    { const char *S = R"({"style":"arpeggio","rate":"2n","len":0.6,"lo":55,"hi":75,"grid":[0,2],"orn":"slide","orn_every":1})";
      const Aud a = audio_run("fm", 1, 0.01, S, 14, false); int n = 0;
      for (size_t k = 1; k < 7; k++) {
          const double p0 = zc_pitch(a.x, a.t[k] + 0.012, 0.02), p1 = zc_pitch(a.x, a.t[k] + 0.3, 0.02);
          assert(std::fabs(p1 / a.f[k] - 1) < 0.01 && p0 > 0 && p0 / a.f[k] < std::pow(2.0, -2.0 / 12) && p0 / a.f[k] > std::pow(2.0, -4.5 / 12));   /* starts a minor/major third below */
          const double pm = zc_pitch(a.x, a.t[k] + 0.07, 0.02); assert(pm > p0 * 1.03 && pm < p1 * 0.99);
          n++;
      }
      std::printf("C ornaments: slide - %d notes ramp up into the note from a third below over a 1/16\n", n); }
}

/* final review C1 (composition 4): a long note's trill keeps its level. A pedal on every note at 1n/2n/4n with a trill: each 1/32 window within
   3 dB of the plain pedal's at the same place (the envelope's 40-event cap folded the first notes' events when a trill was ~100 attacks), at
   most 16 alternations on a synth with a freq Param (one attack and pitch steps) and 5 where each is a new attack, the last pitch the main note */
static double win_rms(const std::vector<float> &x, double t, double w) {
    const long long a = (long long)std::llround(t * 48000), b = std::min((long long)x.size(), (long long)std::llround((t + w) * 48000)); double s = 0;
    for (long long i = a; i < b; i++) s += (double)x[i] * x[i];
    return std::sqrt(s / std::max(1LL, b - a));
}
static void test_trill_budget() {
    const double U = 0.078125; int checked = 0; double worst = 0;
    for (const char *sy : { "simple", "fm", "s-resonator", "pluck" })
        for (const char *rate : { "1n", "2n", "4n" }) for (const char *orn : { "trill", "mordent", "grace", "slide" }) {
            char a[256], b[256]; const bool smp = !std::strcmp(sy, "s-resonator") || !std::strcmp(sy, "pluck");
            if (smp && std::strcmp(orn, "trill")) continue;
            std::snprintf(a, sizeof a, R"({"style":"pedal","rate":"%s","len":0.95,"pedal":"root","lo":50,"hi":74,"orn":"none"})", rate);
            std::snprintf(b, sizeof b, R"({"style":"pedal","rate":"%s","len":0.95,"pedal":"root","lo":50,"hi":74,"orn":"%s","orn_every":1})", rate, orn);
            const double secs = 24; const Aud p = audio_run(sy, 1, 0.01, a, secs, false), t = audio_run(sy, 1, 0.01, b, secs, false);
            for (size_t k = 1; k + 1 < p.t.size() && p.t[k + 1] < secs - 1; k++) {
                std::vector<size_t> st; for (size_t j = 0; j < t.t.size(); j++) if (t.t[j] > p.t[k] - 1e-6 && t.t[j] < p.t[k + 1] - 1e-6) st.push_back(j);
                assert(!st.empty()); const bool tr = !std::strcmp(orn, "trill");
                if (tr) { assert(st.size() <= (smp ? 5u : 17u)); assert(std::fabs(t.f[st.back()] / p.f[k] - 1) < 1e-9); }
                if (smp) continue;
                const double room = (p.t[k + 1] - p.t[k]) * 0.95 - 0.02; const int nw = std::min(17, (int)(room / U) - 1);
                for (int i = tr ? 0 : 6; i < nw; i++) {   /* a mordent's or grace's own attacks are louder than the plain note's decay: after them the levels match */
                    const double rp = win_rms(p.x, p.t[k] + i * U, U), rt = win_rms(t.x, p.t[k] + i * U, U);
                    if (rp < 1e-4) continue;
                    const double d = 20 * std::log10(std::max(1e-9, rt) / rp); if (std::fabs(d) > std::fabs(worst)) worst = d; checked++;
                    if (std::fabs(d) >= 3) std::printf("  %s %s %s note %zu window %d: %+.1f dB\n", sy, rate, orn, k, i, d);
                    assert(std::fabs(d) < 3);
                }
            }
        }
    std::printf("C trill budget: pedal at 1n/2n/4n with every ornament on simple and fm, trills on samplers - %d windows within 3 dB of the plain pedal (worst %+.1f), trills end on the main note\n", checked, worst);
}

/* final review 8: a route change clears the glide's memory - the new route's first note starts at its own pitch, not sliding from the old route's last */
static void test_glide_route_change() {
    auto route = [&](int deg) { char st[256], b[4096]; std::snprintf(st, sizeof st, R"({"style":"arpeggio","rate":"2n","len":0.6,"lo":55,"hi":75,"grid":[%d],"glide":120})", deg);
        std::snprintf(b, sizeof b, R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"}],"bed":{"on":false},"zones":{"on":false},"fx":{"delayWet":0,"revWet":0},"fx2":{"delayWet":0,"revWet":0},"fx3":{"delayWet":0,"revWet":0},"morph":{"on":false},
            "voice":{"on":false},"sect":{"on":true,"synth":"fm","harm":1,"index":0.01},"v3":{"on":false},"comp":{"bars":"repeat","bass":{"mode":"off"},"sect":%s}})", st); return std::string(b); };
    const std::string a = route(0), b = route(3);
    unsigned seed = 11; Aud o; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, draw, &seed, audv, &o);
    const int r1 = fs_piece_add_route(pc, a.c_str()), r2 = fs_piece_add_route(pc, b.c_str()); const int blocks = (int)(20 * 48000 / 128);
    for (int k = 0; k < blocks; k++) { fs_piece_walk(pc, k < blocks / 2 ? r1 : r2, 0.02, 0); fs_process(pc, 128); const float *out = fs_out(pc, 0); o.x.insert(o.x.end(), out, out + 128); }
    fs_destroy(pc);
    size_t first = 0; while (first < o.t.size() && std::fabs(o.f[first] / o.f[0] - 1) < 0.01) first++;
    assert(first > 3 && first < o.t.size());
    const double p = zc_pitch(o.x, o.t[first] + 0.012, 0.02);
    std::printf("C glide route change: the new route's first note (%.1f Hz) sounds %.1f Hz 12 ms in (the old route's was %.1f)\n", o.f[first], p, o.f[first - 1]);
    assert(std::fabs(p / o.f[first] - 1) < 0.03);
}
static double cents_of(double f) { const double m = 69 + 12 * std::log2(f / 440); return 100 * (m - std::round(m)); }
static void test_micro() {
    const Log base = render(orn_voice(R"("orn":"none")", "4n", 0.5), 40);
    const Log l = render(orn_voice(R"("micro":[0,25,0,0,0])", "4n", 0.5), 40); int sharp = 0, plain = 0;
    assert(l.f.size() == base.f.size());
    for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1) {
        const double c = cents_of(l.f[i]); assert(l.t[i] == base.t[i]);
        if (std::fabs(c - 25) < 0.01) sharp++; else { assert(std::fabs(c) < 0.01); plain++; }
    }
    for (size_t i = 0; i < l.f.size(); i++) if (l.role[i] == 1 && tick_of(l.t[i]) < span_ticks()) {   /* chord 0: the F (degree 1) is sharp, D A C are not */
        const int pc = pitch(l, i) % 12; assert((std::fabs(cents_of(l.f[i]) - 25) < 0.01) == (pc == 5)); }
    assert(sharp > 8 && plain > 24 && std::fabs(cents_of(base.f[0])) < 0.01);
    /* a canon follower replays the notes with their offsets; so does a heterophony double */
    const char *MV = R"({"role":"melody","lo":50,"hi":81,"micro":[0,25,0,0,0]})";
    const Log c = render(rel_comp(MV, ARPV3, MOT, R"([{"type":"canon","a":0,"b":2,"delay":8,"from":0,"to":0}])"), 40); int nc = 0, ns = 0;
    for (size_t i = 0; i < c.f.size(); i++) if (c.role[i] == 1 && tick_of(c.t[i]) + 8 < span_ticks()) {
        bool found = false; for (size_t j = 0; j < c.f.size(); j++) if (c.role[j] == 3 && tick_of(c.t[j]) == tick_of(c.t[i]) + 8) { found = true; assert(std::fabs(cents_of(c.f[j]) - cents_of(c.f[i])) < 0.01); }
        assert(found); nc++; if (std::fabs(cents_of(c.f[i]) - 25) < 0.01) ns++; }
    assert(nc >= 12 && ns >= 3);
    /* final review 5: a transposed follower lands on other degrees - its own table (here +40 on the 4th tone), not the leader's +25 */
    { const Log x = render(rel_comp(MV, R"({"role":"off","micro":[0,0,0,40,0]})", MOT, R"([{"type":"canon","a":0,"b":2,"delay":8,"trans":2,"from":0,"to":0}])"), 40); int n = 0, f40 = 0;
      for (size_t i = 0; i < x.f.size(); i++) if (x.role[i] == 3 && tick_of(x.t[i]) < span_ticks()) { const double c = cents_of(x.f[i]); assert(std::fabs(c) < 0.01 || std::fabs(c - 40) < 0.01); f40 += std::fabs(c - 40) < 0.01; n++; }
      assert(n >= 12 && f40 >= 2);
      std::printf("C micro: a canon follower transposed 2 degrees plays its own table - %d notes, %d at +40, none at the leader's +25\n", n, f40); }
    const Log h = render(rel_comp(MV, R"({"role":"off"})", MOT, R"([{"type":"hetero","a":0,"b":2,"offset":30,"ornament":0,"from":0,"to":0}])"), 40); int nh = 0;
    for (size_t i = 0; i < h.f.size(); i++) if (h.role[i] == 1 && tick_of(h.t[i]) < span_ticks()) {
        bool found = false; for (size_t j = 0; j < h.f.size(); j++) if (h.role[j] == 3 && std::fabs(h.t[j] - h.t[i] - 0.03) < 1e-4 && h.f[j] == h.f[i]) found = true; assert(found); nh++; }
    assert(nh >= 12);
    std::printf("C micro: +25 cents on the 3rd - %d of %d notes sharp (the 3rds only); a canon follower replays %d notes with their offsets (%d at +25), a heterophony double %d\n", sharp, sharp + plain, nc, ns, nh);
}

/* Sequencer form, Part 1 Task 2: core/form.hpp - sections, order, primes, the bar math, conditions, seeded draws */
static form::Cfg form_cfg(const char *j) { form::Cfg c; Json x = Json::parse(j); form::form_of(x.get("form"), c); return c; }
static bool same_sec(const form::Section &a, const form::Section &b) {
    return a.bars == b.bars && a.density == b.density && a.pat == b.pat && a.dev_op == b.dev_op && a.dev_arg == b.dev_arg && a.dev_auto == b.dev_auto && a.scene == b.scene && a.glide == b.glide;
}
static void test_form() {
    using namespace form;
    { Cfg c; form_of(nullptr, c); assert(!c.present); }
    { Cfg c = form_cfg(R"({"form":{}})");
      assert(c.present && !c.on && c.seed == 1 && c.fill == 0 && c.vary == 0.5f && c.n == 1 && c.order[0] == A && !c.prime[0] && c.bars == 4);
      for (int s = 0; s < NSEC; s++) assert(same_sec(c.sec[s], form::DEFAULTS[s])); }
    /* the defaults: the spec's section table */
    assert(form::DEFAULTS[A].bars == 4 && form::DEFAULTS[B].density == 1.3f && form::DEFAULTS[C].pat == 2 && form::DEFAULTS[F].bars == 1 && form::DEFAULTS[F].pat == PAT_PREV
           && form::DEFAULTS[F].scene == SCENE_PREV && !form::DEFAULTS[F].dev_auto && form::DEFAULTS[X].density == 0.15f && form::DEFAULTS[X].pat == -1 && form::DEFAULTS[X].scene == 3
           && form::DEFAULTS[X].glide == 1 && form::DEFAULTS[A].dev_auto && form::DEFAULTS[C].glide == 2 && form::DEFAULTS[C].density == 0.8f && form::DEFAULTS[F].density == 1.6f);
    /* the spec's example, field for field */
    { Cfg c = form_cfg(R"({"form":{"on":true,"seed":48213,"order":"A A B A' F C A B'","fill":8,"vary":0.5,
        "sections":{"A":{"bars":4},"B":{"bars":4,"density":1.4,"pat":1,"scene":1,"dev":["seq",2]},"X":{"bars":2,"density":0.15}}}})");
      assert(c.present && c.on && c.seed == 48213 && c.fill == 8 && c.vary == 0.5f && c.n == 8);
      const uint8_t o[8] = { A, A, B, A, F, C, A, B }; const bool pr[8] = { 0, 0, 0, 1, 0, 0, 0, 1 };
      for (int i = 0; i < 8; i++) assert(c.order[i] == o[i] && c.prime[i] == pr[i]);
      assert(c.bars == 4 + 4 + 4 + 4 + 1 + 4 + 4 + 4);
      assert(c.sec[B].bars == 4 && c.sec[B].density == 1.4f && c.sec[B].pat == 1 && c.sec[B].scene == 1 && !c.sec[B].dev_auto
             && c.sec[B].dev_op == comp::OP_SEQ && c.sec[B].dev_arg == 2 && c.sec[B].glide == 2);
      assert(c.sec[X].bars == 2 && c.sec[X].density == 0.15f && c.sec[X].pat == -1);
      /* fill 8 counts on the form's running bar: every 8th bar fills across 4-bar sections; F fills */
      for (int b = 0; b < 29 * 3; b++) assert(at(c, b).fill == ((b + 1) % 8 == 0 || at(c, b).sec == F));
      assert(at(c, 7).fill && at(c, 7).idx == 1 && at(c, 15).fill && at(c, 15).prime && at(c, 16).fill && at(c, 16).prev_sec == A && !at(c, 8).fill);
      assert(same_sec(c.sec[A], form::DEFAULTS[A]) && same_sec(c.sec[C], form::DEFAULTS[C])); }
    /* the bar math */
    { Cfg c = form_cfg(R"({"form":{"on":true,"order":"A A B A' C"}})");
      assert(c.n == 5 && c.bars == 20);
      Pos p = at(c, 0); assert(p.idx == 0 && p.sec == A && !p.prime && p.bar_in == 0 && p.bars == 4 && p.start_bar == 0 && p.pass == 0 && p.to_change == 8 && p.prev_sec == C);
      p = at(c, 4); assert(p.idx == 1 && p.sec == A && p.bar_in == 0 && p.start_bar == 4 && p.to_change == 4 && p.prev_sec == A);
      p = at(c, 8); assert(p.idx == 2 && p.sec == B && p.start_bar == 8);
      p = at(c, 12); assert(p.idx == 3 && p.sec == A && p.prime && p.prev_sec == B);
      p = at(c, 16); assert(p.idx == 4 && p.sec == C && !p.fill);
      p = at(c, 19); assert(p.sec == C && p.bar_in == 3 && p.to_change == 1);
      p = at(c, 20); assert(p.idx == 0 && p.pass == 1 && p.start_bar == 20 && p.bar_in == 0);
      p = at(c, 20 * 1000 + 13); assert(p.idx == 3 && p.pass == 1000 && p.bar_in == 1 && p.start_bar == 20 * 1000 + 12); }
    { Cfg c = form_cfg(R"({"form":{"on":true,"order":"A F B","fill":8,"sections":{"A":{"bars":16}}}})");
      assert(at(c, 7).fill && at(c, 15).fill && !at(c, 8).fill && !at(c, 0).fill && at(c, 16).fill && at(c, 16).sec == F && !at(c, 17).fill); }
    { Cfg c = form_cfg(R"({"form":{"on":true,"order":"A F F X","sections":{"F":{"bars":3}}}})");
      for (int b = 4; b < 10; b++) assert(at(c, b).fill && at(c, b).sec == F); assert(!at(c, 10).fill); }
    /* the section before an F skips F tokens (wrapping); an all-F order falls back to X's (a rest) */
    { Cfg c = form_cfg(R"({"form":{"on":true,"order":"A F F B"}})");
      assert(at(c, 4).sec == F && at(c, 4).prev_sec == A && at(c, 5).sec == F && at(c, 5).prev_sec == A && at(c, 6).prev_sec == A && at(c, 0).prev_sec == B); }
    { Cfg c = form_cfg(R"({"form":{"on":true,"order":"F'F"}})"); assert(c.n == 2 && at(c, 1).prev_sec == X && c.sec[X].pat == -1); }
    /* dev ops by name, not position */
    { Cfg c = form_cfg(R"({"form":{"sections":{"A":{"dev":["cadence",1]},"B":{"dev":["rotate",-3]},"C":{"dev":["fragment",20]}}}})");
      assert(c.sec[A].dev_op == comp::OP_CADENCE && !c.sec[A].dev_auto && c.sec[B].dev_op == comp::OP_ROTATE && c.sec[B].dev_arg == -3 && !c.sec[B].dev_auto
             && c.sec[A].dev_op != c.sec[B].dev_op && c.sec[C].dev_op == comp::OP_FRAGMENT && c.sec[C].dev_arg == 20); }
    /* the arg clamp is per op: seq +-7, rotate +-63, fragment 1-64 */
    { Cfg c = form_cfg(R"({"form":{"sections":{"A":{"dev":["seq",20]},"B":{"dev":["rotate",-100]},"C":{"dev":["fragment",99]},"X":{"dev":["fragment",-4]}}}})");
      assert(c.sec[A].dev_arg == 7 && c.sec[B].dev_arg == -63 && c.sec[C].dev_arg == 64 && c.sec[X].dev_arg == 1); }
    { Cfg c = form_cfg(R"({"form":{"sections":{"A":{"dev":["seq",-9]},"B":{"dev":["rotate",50]}}}})"); assert(c.sec[A].dev_arg == -7 && c.sec[B].dev_arg == 50); }
    { Cfg c = form_cfg(R"({"form":{"on":false,"order":"B C","fill":4}})");
      Pos p = at(c, 1000); assert(p.idx == 0 && p.sec == A && p.start_bar == 0 && p.bar_in == 1000 && p.pass == 0 && !p.fill && at(c, 1003).fill && !at(c, 1004).fill); }
    /* junk */
    assert(form_cfg(R"({"form":{"order":"ZZZ"}})").n == 1 && form_cfg(R"({"form":{"order":"ZZZ"}})").order[0] == A);
    assert(form_cfg(R"({"form":{"order":7}})").n == 1);
    { std::string o; for (int i = 0; i < 300; i++) o += "B' "; Cfg c = form_cfg(("{\"form\":{\"order\":\"" + o + "\"}}").c_str());
      assert(c.n == ORDER_MAX && c.order[15] == B && c.prime[15] && c.bars == 64); }
    { Cfg c = form_cfg(R"({"form":{"order":"A·B  zz C\u2032","sections":{"A":{"bars":"x"},"B":{"bars":0},"C":{"bars":99,"density":-3,"pat":7,"scene":"q","glide":40,"dev":["nope",3]},"Q":{"bars":2}}}})");
      assert(c.n == 3 && c.order[1] == B && c.order[2] == C && c.prime[2] && c.sec[A].bars == 4 && c.sec[B].bars == 1 && c.sec[C].bars == 16);
      assert(c.sec[C].density == 0 && c.sec[C].pat == 2 && c.sec[C].scene == 2 && c.sec[C].glide == 16 && c.sec[C].dev_auto); }
    { std::string s = R"({"form":{"order":"A A A A A A A A A A A A A A A A","sections":{"A":{"bars":16}}}})"; Cfg c = form_cfg(s.c_str());
      assert(c.n == 16 && c.bars == FORM_BARS_MAX); }
    assert(form_cfg(R"({"form":{"seed":-5}})").seed == 4294967291u && form_cfg(R"({"form":{"seed":1e300}})").seed <= 0xFFFFFFFFu && form_cfg(R"({"form":{"seed":"x"}})").seed == 1);
    assert(form_cfg(R"({"form":{"fill":6,"vary":9}})").fill == 4 && form_cfg(R"({"form":{"fill":6,"vary":9}})").vary == 1 && form_cfg(R"({"form":{"fill":99}})").fill == 8);
    /* conditions on the 8 loops of an occurrence */
    const char *want[NCOND] = { "11111111", "10101010", "01010101", "10001000", "01000100", "00100010", "00010001", "", "", "10000000", "01111111", "00000001" };
    for (int f = 0; f < 2; f++) for (int k = 0; k < NCOND; k++) for (int l = 0; l < 8; l++) {
        bool w = k == C_FILL ? f : k == C_NOT_FILL ? !f : want[k][l] == '1';
        assert(cond_ok(k, l, 8, f) == w); }
    assert(cond_ok(99, 3, 8, false) && cond_ok(-1, 3, 8, false));
    assert(!std::strcmp(COND_NAMES[C_1_2], "1:2") && !std::strcmp(COND_NAMES[C_NOT_FILL], "!fill") && !std::strcmp(COND_NAMES[C_LAST], "last"));
    /* draws */
    { double s = 0; for (int i = 0; i < 100000; i++) { double d = draw(48213, i / 16, L_PROB, i % 16); assert(d >= 0 && d < 1); s += d; }
      assert(std::fabs(s / 100000 - 0.5) < 0.01);
      assert(draw(7, 12, L_VARY, 3) == draw(7, 12, L_VARY, 3) && draw(7, 12, L_VARY, 3) != draw(8, 12, L_VARY, 3));
      /* lanes never share numbers, however far n runs */
      assert(draw(48213, 5, L_PROB, 977) != draw(48213, 5, L_VARY, 0));
      for (int i = 0; i < 5000; i++) assert(draw(48213, 5, L_PROB, i) != draw(48213, 5, L_VARY, i) && draw(48213, 5, L_MUT, i) != draw(48213, 5, L_RATCHET, i));
      Stream a{ 7, 12, L_MUT }, b{ 7, 12, L_MUT }; double x[8];
      for (double &v : x) v = a(); for (double v : x) assert(v == b()); assert(x[0] != x[1] && x[0] == draw(7, 12, L_MUT, 0)); }
    std::printf("form ok: sections, order, primes, bar math, conditions, seeded draws\n");
}

/* seq 1: comp::develop - the route chain's ops on a line, tag carried (named _ops: test_develop is the bars-develop render test) */
static void test_develop_ops() {
    using namespace comp;
    auto line = [](int step) { static MNote in[4]; const int d[4] = { 0, 2, 1, 4 };
        for (int i = 0; i < 4; i++) { in[i] = MNote(); in[i].deg = (int8_t)d[i]; in[i].start = (uint8_t)(i * step); in[i].len = 1; in[i].tag = (uint8_t)(10 + i); }
        return (const MNote *)in; };
    MNote o[128]; int L2 = 0, n;
    auto degs = [&](std::initializer_list<int> w) { int i = 0; for (int x : w) { if (o[i].deg != x) return false; i++; } return i == n; };
    auto starts = [&](std::initializer_list<int> w) { int i = 0; for (int x : w) { if (o[i].start != x) return false; i++; } return i == n; };
    auto tags = [&](std::initializer_list<int> w) { int i = 0; for (int x : w) { if (o[i].tag != x) return false; i++; } return i == n; };
    n = develop(line(1), 4, 8, OP_REPEAT, 0, 32, o, 16, &L2); assert(n == 4 && L2 == 8 && degs({ 0, 2, 1, 4 }) && starts({ 0, 1, 2, 3 }) && tags({ 10, 11, 12, 13 }));
    n = develop(line(1), 4, 8, OP_SEQ, 2, 32, o, 16, &L2); assert(degs({ 2, 4, 3, 6 }) && tags({ 10, 11, 12, 13 }));
    n = develop(line(1), 4, 8, OP_INVERT, 0, 32, o, 16, &L2); assert(degs({ 0, -2, -1, -4 }) && tags({ 10, 11, 12, 13 }));
    n = develop(line(1), 4, 8, OP_RETRO, 0, 32, o, 16, &L2); assert(degs({ 4, 1, 2, 0 }) && starts({ 4, 5, 6, 7 }) && tags({ 13, 12, 11, 10 }));
    n = develop(line(1), 4, 8, OP_AUGMENT, 0, 64, o, 16, &L2); assert(L2 == 16 && starts({ 0, 2, 4, 6 }) && o[0].len == 2 && tags({ 10, 11, 12, 13 }));
    n = develop(line(1), 4, 8, OP_AUGMENT, 0, 8, o, 16, &L2); assert(L2 == 8 && n == 4);   /* maxL caps the phrase */
    /* diminish halves the starts and plays the line twice; one note per start, so the line spaced 2 apart gives all 8 */
    n = develop(line(2), 4, 8, OP_DIMINISH, 0, 32, o, 16, &L2); assert(n == 8 && L2 == 8 && starts({ 0, 1, 2, 3, 4, 5, 6, 7 }) && tags({ 10, 11, 12, 13, 10, 11, 12, 13 }));
    n = develop(line(1), 4, 8, OP_DIMINISH, 0, 32, o, 16, &L2); assert(n == 4 && starts({ 0, 1, 4, 5 }) && tags({ 11, 13, 11, 13 }));   /* as motif_step: the later kept */
    n = develop(line(1), 4, 8, OP_FRAGMENT, 2, 32, o, 16, &L2); assert(n == 2 && degs({ 0, 2 }) && tags({ 10, 11 }));
    n = develop(line(1), 4, 8, OP_ROTATE, 3, 32, o, 16, &L2); assert(L2 == 8 && starts({ 3, 4, 5, 6 }) && tags({ 10, 11, 12, 13 }));
    n = develop(line(1), 4, 8, OP_ROTATE, -1, 32, o, 16, &L2); assert(starts({ 0, 1, 2, 7 }) && degs({ 2, 1, 4, 0 }) && tags({ 11, 12, 13, 10 }));   /* sorted by start */
    n = develop(line(1), 4, 8, OP_ROTATE, 63, 32, o, 16, &L2); assert(starts({ 0, 1, 2, 7 }));   /* 63 mod 8 = 7 */
    n = develop(line(1), 4, 8, OP_ROTATE, -63, 32, o, 16, &L2); assert(starts({ 1, 2, 3, 4 }) && tags({ 10, 11, 12, 13 }));   /* -63 mod 8 = 1 */
    { MNote big[64]; for (int i = 0; i < 64; i++) { big[i] = MNote(); big[i].deg = (int8_t)(i % 7); big[i].start = (uint8_t)i; big[i].len = 1; big[i].tag = (uint8_t)i; }
      n = develop(big, 64, 64, OP_SEQ, 1, 128, o, 128, &L2); assert(n == 64 && L2 == 64);   /* Task 5's 64-step pattern: nothing truncated */
      for (int i = 0; i < 64; i++) assert(o[i].start == i && o[i].tag == i && o[i].deg == i % 7 + 1);
      n = develop(big, 64, 64, OP_DIMINISH, 0, 128, o, 64, &L2); assert(n == 64);   /* 128 in the scratch, one per start: 64, in bounds of cap 64 */
      for (int i = 0; i < 64; i++) assert(o[i].start == i && o[i].tag == (i % 32) * 2 + 1);
      n = develop(big, 64, 64, OP_AUGMENT, 0, 128, o, 128, &L2); assert(n == 64 && L2 == 128 && o[63].start == 126 && o[63].tag == 63);
      n = develop(big, 64, 64, OP_ROTATE, -1, 128, o, 128, &L2); assert(n == 64 && o[0].tag == 1 && o[63].start == 63 && o[63].tag == 0); }
    n = develop(line(1), 4, 8, OP_SEQ, 1, 32, o, 3, &L2); assert(n == 3 && degs({ 1, 3, 2 }));   /* cap */
    n = develop(line(1), 0, 8, OP_INVERT, 0, 32, o, 16, &L2); assert(n == 0 && L2 == 8);
    { MNote w = MNote(); w.start = 6; w.len = 9; n = develop(&w, 1, 8, OP_REPEAT, 0, 32, o, 16, &L2); assert(n == 1 && o[0].len == 2);   /* clipped to the phrase */
      w.start = 9; n = develop(&w, 1, 8, OP_REPEAT, 0, 32, o, 16, &L2); assert(n == 0); }
    std::printf("C develop ops: seq, invert, retro, augment, diminish, fragment, rotate +-, cap, clip; tag carried\n");
}

int main(int argc, char **argv) {
    const bool nocost = argc > 1 && !std::strcmp(argv[1], "nocost");   /* every test but test_cost (load-sensitive) */
    if (argc > 1 && !std::strcmp(argv[1], "form")) { test_form(); test_develop_ops(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "walk")) { test_walk(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "tp")) { test_tintinnabuli(); test_pointillist(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "final")) { test_empty_motif(); test_melody_gain_chain(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "room")) { test_room(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "levels")) { test_levels(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "walklevel")) { test_walk_level(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "ornlevel")) { test_ornament_level(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "levels-table")) { levels_table(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "fix")) { test_hetero_with(); test_motion(); test_density(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "orn")) { test_ornaments(); test_glides(); test_trill_budget(); test_glide_route_change(); test_micro(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "chorale")) { test_chorale(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "trill")) { test_trill_budget(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "onsets")) { test_onsets(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "cost")) { test_cost(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "rel")) { test_relation_levels(); test_relation_read(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "read")) { test_gain_memo(); test_gain_lengths(); test_patch_read_cost(); return 0; }
    test_form();
    test_develop_ops();
    test_repeat_hash();
    test_ornaments();
    test_glides();
    test_trill_budget();
    test_glide_route_change();
    test_micro();
    test_ostinato();
    test_chorale();
    test_tintinnabuli();
    test_pointillist();
    test_walk();
    test_develop();
    test_canon();
    test_canon_no_feedback();
    test_hetero();
    test_canon_strum();
    test_canon_swap();
    test_hocket();
    test_hocket_mask();
    test_hetero_with();
    test_call();
    test_motion();
    test_unison();
    test_density();
    test_parse();
    test_styles4_parse();
    test_resolve();
    test_motif_parse();
    test_relations_parse();
    test_kept();
    test_off();
    test_arpeggio();
    test_melody();
    test_cadence();
    test_melody_change_at_bar();
    test_swell_to_melody();
    test_empty_motif();
    test_styles();
    test_bass();
    test_bass_switch();
    test_model_defaults();
    test_chord_out();
    test_enter_phrase();
    test_bass_off_heard();
    test_quiet();
    test_chord_past_16();
    test_patch_read_cost();
    test_gain_memo();
    test_relation_read();
    test_gain_lengths();
    if (!nocost) test_cost();
    test_engine_zone();
    test_onsets();
    test_levels();
    test_walk_level();
    test_ornament_level();
    test_relation_levels();
    test_melody_gain_chain();
    test_room();
    std::printf("composer ok\n");
    return 0;
}
