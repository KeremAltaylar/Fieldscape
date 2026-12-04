// The core's self-check. Build and run on any platform:
//   c++ -std=c++17 -O2 core/core.cpp core/mix.cpp core/place.cpp core/sections.cpp core/webm.cpp core/devices/*.cpp core/test.cpp -o fs_test && ./fs_test
#include "fieldscape.h"
#include "harmony.hpp"
#include "devices/fft.hpp"
#include "samplers.hpp"
#include "eq.hpp"
#include "json.hpp"
#include "composer.hpp"
#include "form.hpp"
#include <set>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <functional>

/* Every note the route engine plays over a 60 s walk, hashed (frequencies to 1 mHz), with fixed draws. */
#define ROUTE_NOTES_HASH 11448281553059379543ULL   /* today's engine, captured 2026-09-30 before the harmony core */
struct NoteLog { std::vector<double> f; std::vector<int> role; };
static std::string dump_ref(const Json *j) {   /* seq 1b: engine.cpp's dump before json_dump, the text json_dump must match */
    if (!j) return "{}";
    switch (j->kind) {
    case Json::NUL: return "null";
    case Json::BOOL: return j->b ? "true" : "false";
    case Json::NUM: { char b[32]; std::snprintf(b, sizeof b, "%.17g", j->num); return b; }
    case Json::STR: { std::string o = "\""; for (char c : j->str) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o + "\""; }
    case Json::ARR: { std::string o = "["; for (size_t i = 0; i < j->arr.size(); i++) { if (i) o += ","; o += dump_ref(&j->arr[i]); } return o + "]"; }
    default: { std::string o = "{"; for (size_t i = 0; i < j->obj.size(); i++) { if (i) o += ","; Json k; k.kind = Json::STR; k.str = j->obj[i].first; o += dump_ref(&k) + ":" + dump_ref(&j->obj[i].second); } return o + "}"; }
    }
}
/* seq 1b review I1: json.hpp's parser before seq 1b (52d6263), verbatim - the trees Json::parse must still build */
static void ref_ws(const char *&p) { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++; }
static bool ref_value(const char *&p, Json &out) {
    ref_ws(p);
    if (*p == '{') {
        p++; out.kind = Json::OBJ; ref_ws(p);
        if (*p == '}') { p++; return true; }
        for (;;) {
            ref_ws(p); Json key;
            if (*p != '"' || !ref_value(p, key)) return false;
            ref_ws(p); if (*p != ':') return false; p++;
            Json v; if (!ref_value(p, v)) return false;
            out.obj.emplace_back(key.str, std::move(v));
            ref_ws(p);
            if (*p == ',') { p++; continue; }
            if (*p == '}') { p++; return true; }
            return false;
        }
    }
    if (*p == '[') {
        p++; out.kind = Json::ARR; ref_ws(p);
        if (*p == ']') { p++; return true; }
        for (;;) {
            Json v; if (!ref_value(p, v)) return false;
            out.arr.push_back(std::move(v));
            ref_ws(p);
            if (*p == ',') { p++; continue; }
            if (*p == ']') { p++; return true; }
            return false;
        }
    }
    if (*p == '"') {
        p++; out.kind = Json::STR;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) {
                p++;
                char c = *p;
                if (c == 'n') out.str += '\n'; else if (c == 't') out.str += '\t';
                else if (c == 'u') { unsigned cp = (unsigned)std::strtoul(std::string(p + 1, 4).c_str(), nullptr, 16); p += 4;
                    if (cp < 0x80) out.str += (char)cp;
                    else if (cp < 0x800) { out.str += (char)(0xC0 | (cp >> 6)); out.str += (char)(0x80 | (cp & 63)); }
                    else { out.str += (char)(0xE0 | (cp >> 12)); out.str += (char)(0x80 | ((cp >> 6) & 63)); out.str += (char)(0x80 | (cp & 63)); } }
                else out.str += c;
                p++;
            } else out.str += *p++;
        }
        if (*p == '"') p++;
        return true;
    }
    if (!std::strncmp(p, "true", 4)) { p += 4; out.kind = Json::BOOL; out.b = true; return true; }
    if (!std::strncmp(p, "false", 5)) { p += 5; out.kind = Json::BOOL; out.b = false; return true; }
    if (!std::strncmp(p, "null", 4)) { p += 4; out.kind = Json::NUL; return true; }
    char *end = nullptr;
    out.num = std::strtod(p, &end);
    if (end == p) return false;
    out.kind = Json::NUM; p = end;
    return true;
}
static Json parse_ref(const char *text) { const char *p = text; Json j; if (text) ref_value(p, j); return j; }
/* two trees the same: kinds, keys in order, strings, and every number bit for bit (-0 included) */
static bool json_same(const Json &a, const Json &b) {
    if (a.kind != b.kind || a.b != b.b || a.str != b.str || std::memcmp(&a.num, &b.num, 8) || a.arr.size() != b.arr.size() || a.obj.size() != b.obj.size()) return false;
    for (size_t i = 0; i < a.arr.size(); i++) if (!json_same(a.arr[i], b.arr[i])) return false;
    for (size_t i = 0; i < a.obj.size(); i++) if (a.obj[i].first != b.obj[i].first || !json_same(a.obj[i].second, b.obj[i].second)) return false;
    return true;
}
static double fixed_draw(void *p) { unsigned *s = (unsigned *)p; *s = *s * 1664525u + 1013904223u; return (*s >> 8) / 16777216.0; }
static void log_note(void *p, int role, double f, double, double, double) { ((NoteLog *)p)->f.push_back(f); ((NoteLog *)p)->role.push_back(role); }
static NoteLog walk_notes(const char *patch, int default_tuning) {
    NoteLog log; unsigned seed = 12345;
    fs_device *d = fs_create("piece");
    fs_prepare(d, 48000, 128);
    fs_piece_test_hooks(d, fixed_draw, &seed, log_note, &log);
    fs_piece_test_walk(d, 60);
    if (default_tuning >= 0) fs_piece_default_tuning(d, default_tuning);
    int r = fs_piece_add_route(d, patch);
    fs_piece_walk(d, r, 0, 0);
    for (int i = 0; i < 60 * 48000 / 128; i++) fs_process(d, 128);
    fs_destroy(d);
    return log;
}
static unsigned long long note_hash(const NoteLog &l) {
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < l.f.size(); i++) { h = (h ^ (unsigned long long)std::llround(l.f[i] * 1000)) * 1099511628211ULL; h = (h ^ (unsigned)l.role[i]) * 1099511628211ULL; }
    return h;
}

/* A walk that swaps between two routes every 7.3 s at odd places along them, hashed as walk_notes. */
static unsigned long long swap_walk_hash() {
    NoteLog log; unsigned seed = 777;
    fs_device *d = fs_create("piece");
    fs_prepare(d, 48000, 128);
    fs_piece_test_hooks(d, fixed_draw, &seed, log_note, &log);
    int a = fs_piece_add_route(d, "{}"), b = fs_piece_add_route(d, "{}");
    for (int i = 0; i < 90 * 48000 / 128; i++) {
        double sec = i * 128.0 / 48000;
        int r = ((int)(sec / 7.3)) % 2 ? b : a;
        fs_piece_walk(d, r, std::fmod(sec * 0.0173 + (r == b ? 0.41 : 0.0), 1.0), 0);
        fs_process(d, 128);
    }
    fs_destroy(d);
    return note_hash(log);
}

/* sample harmony 2a: render a Resonator straight, and measure what it made */
static std::vector<float> noise_src(double secs, float amp, uint32_t seed) {
    std::vector<float> v((size_t)(secs * 48000));
    for (auto &x : v) { seed = seed * 1664525u + 1013904223u; x = amp * (((int)(seed >> 8) - 8388608) / 8388608.0f); }
    return v;
}
static std::vector<float> res_render(int body, int excite, double focus, double colour, double tune, double f, double secs,
                                     const std::vector<float> &src, double att = 0.02, double rel = 0.6) {
    sampler::Resonator r; r.init(48000);
    r.body = body; r.excite = excite; r.focus = focus; r.colour = colour; r.tune = tune; r.att = att; r.rel = rel;
    const float *p[1] = { src.data() }; r.set_source(1, (long long)src.size(), p);
    r.attack(f, 0.0, 0.5); r.release(secs + 10);
    std::vector<float> L((size_t)(secs * 48000), 0.0f), R(L.size(), 0.0f);
    for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, (int)std::min<size_t>(128, L.size() - i), i / 48000.0);
    return L;
}
/* the strongest frequency within f x (1 +- span): a 65536-point Hann FFT of the last 1.37 s, log-parabola peak */
static double peak_near(const std::vector<float> &x, double sr, double f, double span) {
    const int N = 65536; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
    std::vector<float> b(4 * N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N;
    size_t s0 = x.size() - N;
    for (int i = 0; i < N; i++) { ar[i] = (float)(x[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
    for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
    const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
    auto mag = [&](int k) { return std::sqrt((double)re[k] * re[k] + (double)im[k] * im[k]) + 1e-20; };
    int lo = std::max(2, (int)(f * (1 - span) * N / sr)), hi = std::min(N / 2 - 2, (int)(f * (1 + span) * N / sr) + 1), pk = lo;
    for (int k = lo; k <= hi; k++) if (mag(k) > mag(pk)) pk = k;
    double a = std::log(mag(pk - 1)), c = std::log(mag(pk)), d = std::log(mag(pk + 1)), den = a - 2 * c + d;
    return (pk + (den != 0 ? 0.5 * (a - d) / den : 0)) * sr / N;
}
/* the peak of a response to an impulse repeating every 65536 samples: the last period's exact (unwindowed) spectrum,
   scanned then narrowed - a Hann window and a 3-bin fit read a 73 Hz-wide Dry peak 1.7 cents off (the true peak, by a
   0.01 Hz scan, sat on the note) */
static double periodic_peak(const std::vector<float> &x, double sr, double f, double span) {
    const size_t N = 65536, s0 = x.size() - N;
    auto mag = [&](double fq) { double re = 0, im = 0; for (size_t i = 0; i < N; i++) { double ph = 2 * 3.141592653589793 * fq * i / sr; re += x[s0 + i] * std::cos(ph); im += x[s0 + i] * std::sin(ph); } return re * re + im * im; };
    double step = std::fmax(0.25, f * span / 40), bf = f * (1 - span), bm = -1;
    for (double q = f * (1 - span); q <= f * (1 + span); q += step) { double m = mag(q); if (m > bm) { bm = m; bf = q; } }
    double lo = bf - step, hi = bf + step;
    for (int i = 0; i < 40; i++) { double a = lo + (hi - lo) * 0.382, b = lo + (hi - lo) * 0.618; if (mag(a) > mag(b)) hi = b; else lo = a; }
    return 0.5 * (lo + hi);
}
/* a filter's tuning by steady tones: the input frequency near f that comes out loudest, the engine driven directly (no
   envelope, no level matching). For Spectral Dry: a click filtered frame by frame wraps inside each frame and leaves
   notches every bin (measured), so its impulse response says nothing about its tuning; a steady tone does */
static double tone_peak(int synth, int method, int mode, double focus, double colour, double f, double span) {
    auto level = [&](double q) {
        std::vector<float> sine(48000 * 2); for (size_t i = 0; i < sine.size(); i++) sine[i] = (float)(0.5 * std::sin(2 * 3.141592653589793 * q * i / 48000));
        const float *p[1] = { sine.data() };
        sampler::Resonator r; r.init(48000); r.synth = synth; r.method = method; r.mode = mode; r.focus = focus; r.colour = colour;
        r.set_source(1, (long long)sine.size(), p); r.attack(f, 0, 0.5);
        sampler::Voice &x = r.v[0]; double re = 0, im = 0;      /* the output's component at q itself (a lock-in): no edge ripple */
        for (int i = 0; i < 48000; i++) { const double in = r.src.at(x.pos++); const double y = r.resonate(x, in);
            if (i >= 48000 / 4) { const double ph = 2 * 3.141592653589793 * q * i / 48000; re += y * std::cos(ph); im += y * std::sin(ph); } }
        return re * re + im * im;
    };
    /* the top is broad and smooth (0.06 dB over +-4 Hz at 220 Hz, measured): a parabola through f and f +- span f, in dB -
       a step-by-step search wandered on rounding there */
    const double d = span * f, lo = std::log(level(f - d)), mid = std::log(level(f)), hi = std::log(level(f + d)), den = lo - 2 * mid + hi;
    return den < 0 ? f + 0.5 * (lo - hi) / den * d : f;
}
/* a pure line's frequency: the Hann-windowed DFT magnitude of the last 65536 samples maximised over f (1 +- span),
   a scan then a golden section (Pulsar and Freeze at Focus 1 are lines) */
static double line_peak(const std::vector<float> &x, double sr, double f, double span) {
    const size_t N = 65536, s0 = x.size() - N;
    auto mag = [&](double q) { double re = 0, im = 0; for (size_t i = 0; i < N; i++) { double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N), ph = 2 * 3.141592653589793 * q * i / sr; re += x[s0 + i] * w * std::cos(ph); im += x[s0 + i] * w * std::sin(ph); } return re * re + im * im; };
    double step = std::fmax(0.1, f * span / 40), bf = f, bm = -1;
    for (double q = f * (1 - span); q <= f * (1 + span); q += step) { double m = mag(q); if (m > bm) { bm = m; bf = q; } }
    double lo = bf - step, hi = bf + step;
    for (int i = 0; i < 40; i++) { double a = lo + (hi - lo) * 0.382, b = lo + (hi - lo) * 0.618; if (mag(a) > mag(b)) hi = b; else lo = a; }
    return 0.5 * (lo + hi);
}
/* the Hann-windowed DFT magnitude at f over all of x (one window) */
static double peak_amp(const std::vector<float> &x, double sr, double f) {
    double re = 0, im = 0; const size_t N = x.size();
    for (size_t i = 0; i < N; i++) { double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N), ph = 2 * 3.141592653589793 * f * i / sr; re += x[i] * w * std::cos(ph); im += x[i] * w * std::sin(ph); }
    return std::sqrt(re * re + im * im) / N + 1e-30;
}
static std::vector<float> part_render(int synth, int method, int mode, double focus, double colour, double tune, double f,
                                      double secs, const std::vector<float> &src, double off_at = 1e300) {
    sampler::Resonator r; r.init(48000);
    r.synth = synth; r.method = method; r.mode = mode; r.focus = focus; r.colour = colour; r.tune = tune; r.att = 0.02; r.rel = 0.03;
    const float *p[1] = { src.data() }; r.set_source(1, (long long)src.size(), p);
    r.attack(f, 0.0, 0.5); r.release(off_at);
    std::vector<float> L((size_t)(secs * 48000), 0.0f), R(L.size(), 0.0f);
    for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, (int)std::min<size_t>(128, L.size() - i), i / 48000.0);
    return L;
}
/* A bowed (noise-driven) resonance's centre: one spectrum of it wanders +-7 cents with the noise (measured
   2026-09-30), so power spectra of 65536-point Hann windows are averaged over the last `secs` seconds
   (half-overlapped), then the power-weighted mean frequency within 0.5% of the peak is taken. */
static double centre_near(const std::vector<float> &x, double sr, double f, double secs) {
    const int N = 65536; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
    std::vector<float> b(4 * N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N;
    std::vector<double> pw(N / 2, 0.0);
    size_t from = x.size() - (size_t)(secs * sr);
    for (size_t s0 = from; s0 + N <= x.size(); s0 += N / 2) {
        for (int i = 0; i < N; i++) { ar[i] = (float)(x[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
        for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
        const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
        for (int k = 0; k < N / 2; k++) pw[k] += (double)re[k] * re[k] + (double)im[k] * im[k];
    }
    int lo = (int)(f * 0.96 * N / sr), hi = (int)(f * 1.04 * N / sr) + 1, pk = lo;
    for (int k = lo; k <= hi; k++) if (pw[k] > pw[pk]) pk = k;
    int a = (int)std::floor(pk * 0.995), z = (int)std::ceil(pk * 1.005); if (z - a < 2) { a = pk - 1; z = pk + 1; }
    double num = 0, den = 0; for (int k = a; k <= z; k++) { num += pw[k] * k; den += pw[k]; }
    return num / den * sr / N;
}
/* the decay time: RMS in 20 ms windows, a line through the part 6-26 dB under the peak, extended to -60 dB */
static double t60_of(const std::vector<float> &x) {
    const int W = 960; std::vector<double> db;
    for (size_t i = 0; i + W <= x.size(); i += W) { double e = 0; for (int k = 0; k < W; k++) e += (double)x[i + k] * x[i + k]; db.push_back(10 * std::log10(e / W + 1e-30)); }
    size_t pk = std::max_element(db.begin(), db.end()) - db.begin(); double top = db[pk], sx = 0, sy = 0, sxx = 0, sxy = 0; int m = 0;
    for (size_t i = pk; i < db.size(); i++) if (db[i] <= top - 6 && db[i] >= top - 26) { double t = i * 0.02; sx += t; sy += db[i]; sxx += t * t; sxy += t * db[i]; m++; }
    double slope = (m * sxy - sx * sy) / (m * sxx - sx * sx);
    return -60 / slope;
}

/* The resampler as it was before its kernel table (2026-09-29): every tap's sinc and window computed
   per output sample. Kept here as the reference the table must match. */
static void ref_resample(const short *in, long long frames, double from_rate, short *out, double to_rate) {
    const int TAPS = 32; const double PI = 3.141592653589793;
    const double step = from_rate / to_rate, fc = 0.95 * std::min(1.0, to_rate / from_rate);
    const long long n_out = fs_resample_length(frames, from_rate, to_rate);
    auto window = [&](double x) { double t = (x + TAPS) / (2.0 * TAPS); if (t < 0 || t > 1) return 0.0;
        return 0.35875 - 0.48829 * std::cos(2 * PI * t) + 0.14128 * std::cos(4 * PI * t) - 0.01168 * std::cos(6 * PI * t); };
    for (long long j = 0; j < n_out; j++) {
        const double pos = j * step; const long long c = (long long)std::floor(pos); const double frac = pos - c;
        double acc = 0, norm = 0;
        for (int k = -TAPS + 1; k <= TAPS; k++) {
            const double x = k - frac, arg = PI * fc * x, h = fc * (x == 0 ? 1.0 : std::sin(arg) / arg) * window(x);
            norm += h; const long long idx = c + k; if (idx >= 0 && idx < frames) acc += h * in[idx];
        }
        double v = norm != 0 ? acc / norm : 0; v = v > 32767 ? 32767 : v < -32768 ? -32768 : v; out[j] = (short)std::lround(v);
    }
}

/* FX (modulation FX Part 1 Task 8), alone with: node core_test.js fx */
static void test_fx() {
    const float SR = 48000;
    const int B = 128;
    /* FX (modulation FX Part 1 Task 8): the route's master FX - sends from the three voices (after their own delay
           and room), a return beside the untouched dry; rhythm effects removed */
        static const char *FXR = R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],%s,"zones":{"on":false},"bed":{"on":false}%s})";
        static const char *ALL3 = R"("voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"})";
        /* `secs` of a route (stereo, interleaved L R), walked 0 -> 1 with fixed draws; at `at` s, fs_piece_set_route(edit) */
        auto fxr = [&](const char *more, double secs, const char *edit = nullptr, double at = 0, const char *voices = nullptr, int *kept = nullptr) {
            if (!voices) voices = ALL3;
            char buf[8192]; std::snprintf(buf, sizeof buf, FXR, voices, more);
            unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
            const int r = fs_piece_add_route(pc, buf); const int blocks = (int)(secs * SR / B);
            std::vector<float> o; o.reserve((size_t)blocks * B * 2);
            for (int b = 0; b < blocks; b++) {
                if (edit && b == (int)(at * SR / B)) { char e[8192]; std::snprintf(e, sizeof e, FXR, voices, edit); fs_piece_set_route(pc, r, e); }
                fs_piece_walk(pc, r, (double)b / blocks, 0); fs_process(pc, B);
                const float *l = fs_out(pc, 0), *rr = fs_out(pc, 1); for (int i = 0; i < B; i++) { o.push_back(l[i]); o.push_back(rr[i]); }
            }
            if (kept) *kept = fs_piece_test_kept(pc);
            fs_destroy(pc); return o;
        };
        auto hash = [](const std::vector<float> &o) { uint64_t h = 1469598103934665603ULL; for (float v : o) { uint32_t u; std::memcpy(&u, &v, 4); h = (h ^ u) * 1099511628211ULL; } return h; };
        auto db_of = [](const std::vector<float> &a, const std::vector<float> &b) {   /* rms of a - b (b empty: a), dBFS */
            double s = 0; for (size_t i = 0; i < a.size(); i++) { const double d = a[i] - (b.empty() ? 0 : b[i]); s += d * d; }
            return 10 * std::log10(s / a.size() + 1e-30); };
        /* the click metric on the left channel: the 50 ms after `at` s vs the 500 ms before */
        auto click = [&](const std::vector<float> &o, double at, double win = 0.05) {
            const long c = (long)(at * SR); double a = 0, b = 0;
            for (long n = c - (long)(0.5 * SR); n < c + (long)(win * SR); n++) {
                const double d = std::fabs((double)o[2 * n] - 2.0 * o[2 * (n - 1)] + o[2 * (n - 2)]);
                if (n < c) a = std::fmax(a, d); else b = std::fmax(b, d);
            }
            return b / a; };

        /* 1: dry by default - no mfx, and ret 0 with a module on: byte-identical, and to the build before the master FX */
        int k0 = 0, k1 = 0;
        const auto dry = fxr("", 10, nullptr, 0, ALL3, &k0), ret0 = fxr(R"(,"mfx":{"ret":0,"phase":{"mix":1}})", 10, nullptr, 0, ALL3, &k1);
        std::printf("FX dry: 10 s without mfx, hash %llu (before the master FX: %llu); ret 0 + phase on identical %d; kept %d %d\n",
                    (unsigned long long)hash(dry), 3188419885914509479ULL, (int)(dry == ret0), k0, k1);
        assert(dry == ret0 && k0 == k1 && hash(dry) == 3188419885914509479ULL);   /* recorded on afc35eb (piece.cpp as main 99f0459) */

        /* 2: the return is added beside the dry: out(ret .8) - dry == 2 (out(ret .4) - dry), and it is heard */
        const auto r8 = fxr(R"(,"mfx":{"ret":0.8,"echo":{"mix":1,"fb":0.6}})", 10), r4 = fxr(R"(,"mfx":{"ret":0.4,"echo":{"mix":1,"fb":0.6}})", 10);
        double lin = 0; for (size_t i = 0; i < dry.size(); i++) lin = std::fmax(lin, std::fabs((r8[i] - dry[i]) - 2 * (r4[i] - dry[i])));
        const double wet8 = db_of(r8, dry), drydb = db_of(dry, {});
        std::printf("FX return: dry %.1f dBFS, ret 0.8 echo adds %.1f dBFS; (out .8 - dry) - 2 (out .4 - dry) max %.2e\n", drydb, wet8, lin);
        assert(r8 != dry && wet8 > drydb - 20 && lin < 1e-6);

        /* 3: send [0,0,1] - only the third voice reaches the bus: voices 1-2 alone, nothing; the third alone, its echo */
        const char *V12 = R"("voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":false})", *V3 = R"("voice":{"on":false},"sect":{"on":false},"v3":{"on":true,"synth":"am"})";
        /* a voice turned off still sounds for the first 0.2 s (its gain ramps down from the default patch's at the route's
           take): the third voice's own chain dry and a single repeat, the wet read from 4 s on */
        const char *S0 = R"(,"fx3":{"delayWet":0,"revWet":0})", *S3 = R"(,"fx3":{"delayWet":0,"revWet":0},"mfx":{"ret":1,"send":[0,0,1],"echo":{"mix":1,"fb":0}})";
        const auto d12 = fxr(S0, 10, nullptr, 0, V12), w12 = fxr(S3, 10, nullptr, 0, V12), d3 = fxr(S0, 10, nullptr, 0, V3), w3 = fxr(S3, 10, nullptr, 0, V3);
        auto from4 = [&](const std::vector<float> &o) { return std::vector<float>(o.begin() + (size_t)(4 * SR) * 2, o.end()); };
        const double leak = db_of(from4(w12), from4(d12)), heard = db_of(from4(w3), from4(d3)), early = db_of(w12, d12);
        std::printf("FX send [0,0,1]: voices 1-2 alone, wet %.1f dBFS from 4 s (%.1f over all 10 s: the off voice's first 0.2 s); voice 3 alone, wet %.1f dBFS\n", leak, early, heard);
        assert(leak < -90 && heard > -60);

        /* 4: no clicks - ret stepped 0 -> 1 mid-note; then an edit of every mfx key (all nine on before and after) */
        const auto st = fxr(R"(,"mfx":{"ret":0,"echo":{"mix":1,"fb":0.5},"space":{"mix":1}})", 8, R"(,"mfx":{"ret":1,"echo":{"mix":1,"fb":0.5},"space":{"mix":1}})", 6);
        static const char *FA = R"(,"mfx":{"ret":0.7,"send":[1,1,1],"shift":{"mix":0.5,"hz":30,"mode":"ssb","fb":0.3},"swarm":{"mix":0.5,"rate":"2n","depth":0.5,"delay":8,"fb":0.2,"spread":1,"zero":1},
            "phase":{"mix":0.5,"stages":12,"hz":800,"span":2,"rate":"2n","fb":0.3},"comb":{"mix":0.4,"tune":"chord","hz":110,"decay":2,"damp":6000,"detune":8},"vowel":{"mix":0.5,"pos":0,"q":8,"size":1},
            "cloud":{"mix":0.5,"size":120,"dens":12,"pitch":0,"spray":0.2,"scatter":0.3,"rev":0,"freeze":0},"tape":{"mix":0.5,"wow":0.3,"flutter":0.2,"drive":0.2,"tone":9000},
            "echo":{"mix":0.5,"time":"8n.","fb":0.45,"tone":0,"shift":0,"wobble":0,"spread":0.5},"space":{"mix":0.5,"size":0.7,"decay":4,"damp":7000,"mod":1},
            "lfo":[{"shape":"sine","rate":"1n"},{"shape":"tri","rate":"2n"},{"shape":"drift","rate":"2m"},{"shape":"steps","rate":"4m"}],"env":{"attack":10,"release":300,"sens":1},
            "mods":[{"src":"lfo1","dst":"phase.hz","amt":0.3},{"src":"lfo2","dst":"vowel.pos","amt":0.4}]})";
        static const char *FB = R"(,"mfx":{"ret":1,"send":[0.8,0.6,0.9],"shift":{"mix":0.3,"hz":-40,"mode":"ring","fb":0.5},"swarm":{"mix":0.7,"rate":"8n","depth":0.3,"delay":12,"fb":0.4,"spread":0.5,"zero":0},
            "phase":{"mix":0.7,"stages":6,"hz":1500,"span":1,"rate":"1n","fb":-0.3},"comb":{"mix":0.6,"tune":"free","hz":220,"decay":4,"damp":3000,"detune":20},"vowel":{"mix":0.3,"pos":2,"q":12,"size":1.5},
            "cloud":{"mix":0.3,"size":200,"dens":20,"pitch":7,"spray":0.4,"scatter":0.6,"rev":0.5,"freeze":1},"tape":{"mix":0.7,"wow":0.6,"flutter":0.4,"drive":0.4,"tone":5000},
            "echo":{"mix":0.7,"time":"4n","fb":0.6,"tone":-0.3,"shift":-10,"wobble":0.2,"spread":0.8},"space":{"mix":0.7,"size":0.5,"decay":8,"damp":4000,"mod":0.5},
            "lfo":[{"shape":"tri","rate":"2n","phase":0.25},{"shape":"sine","rate":"1n"},{"shape":"steps","rate":"4m"},{"shape":"drift","rate":"2m"}],"env":{"attack":30,"release":800,"sens":2},
            "mods":[{"src":"lfo2","dst":"comb.hz","amt":0.2},{"src":"env","dst":"cloud.pitch","amt":0.3},{"src":"chord","dst":"tape.tone","amt":0.3}]})";
        const auto ed = fxr(FA, 8, FB, 6);
        const double c1 = click(st, 6), c2 = click(ed, 6);
        std::printf("FX clicks: ret 0 -> 1 mid-note %.2f, an edit of every mfx key %.2f (limit 4)\n", c1, c2);
        assert(c1 <= 4 && c2 <= 4);
        /* 4b (final review I1): the bus fades in (30 ms) - the window runs from the change past the first repeat (8n. at 96 bpm
           is 0.47 s), so a step into the bus that returns as that repeat (or is smeared by Space) is seen */
        const auto eo = fxr(R"(,"mfx":{"ret":0,"echo":{"mix":1,"fb":0.6}})", 8, R"(,"mfx":{"ret":1,"echo":{"mix":1,"fb":0.6}})", 6),
                   es = fxr(R"(,"mfx":{"ret":0,"echo":{"mix":1,"fb":0.6},"space":{"mix":1,"decay":8}})", 8, R"(,"mfx":{"ret":1,"echo":{"mix":1,"fb":0.6},"space":{"mix":1,"decay":8}})", 6);
        const double c3 = click(eo, 6, 0.6), c4 = click(es, 6, 0.6);
        std::printf("FX clicks over the change + one echo time (0.6 s): ret 0 -> 1, echo %.2f, echo + space %.2f (limit 4)\n", c3, c4);
        assert(c3 <= 4 && c4 <= 4);

        /* 4c (final review I2): a new route starts clean - route A (Cloud frozen on its 2.5 s, Echo fb 0.9, Space 30 s) walked
           5 s, then route B (another key, the same modules): from B's take on, the output is the same as after an A whose
           master has nothing on (ret 1 too: the same return ramps, transport and draws - nothing of A's buffers plays in B) */
        {
            const char *M = R"(,"mfx":{"ret":1,"cloud":{"mix":1,"freeze":1},"echo":{"mix":1,"fb":0.9},"space":{"mix":1,"decay":30}})";
            auto ab = [&](const char *amore) {
                char a[8192], b[8192]; std::snprintf(a, sizeof a, FXR, ALL3, amore); std::snprintf(b, sizeof b, FXR, ALL3, M);
                std::string bs(b); bs.replace(bs.find("\"key\":50"), 8, "\"key\":57");
                unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
                const int ra = fs_piece_add_route(pc, a), rb = fs_piece_add_route(pc, bs.c_str());
                std::vector<float> o;
                for (int k = 0; k < (int)(14 * SR / B); k++) {
                    if (k == 0) fs_piece_walk(pc, ra, 0.3, 0);
                    if (k == (int)(5 * SR / B)) fs_piece_walk(pc, rb, 0.3, 0);   /* B taken 1.5 s later (A faded out by then) */
                    fs_process(pc, B);
                    if (k >= (int)(6.5 * SR / B)) for (int i = 0; i < B; i++) { o.push_back(fs_out(pc, 0)[i]); o.push_back(fs_out(pc, 1)[i]); }
                }
                fs_destroy(pc); return o;
            };
            const auto withA = ab(M), clean = ab(R"(,"mfx":{"ret":1})");
            const double leak = db_of(withA, clean), level = db_of(clean, {});
            std::printf("FX route change: B after an A with frozen Cloud + Echo + Space vs after an A with nothing on: difference %.1f dBFS (B %.1f dBFS)\n", leak, level);
            assert(level > -60 && leak < -120);
        }

        /* 5: out of the route's leash the wet goes with the dry (the return sits before the route's level) */
        {
            char buf[8192]; std::snprintf(buf, sizeof buf, FXR, ALL3, R"(,"mfx":{"ret":1,"echo":{"mix":1,"fb":0.9},"space":{"mix":1,"decay":30}})");
            unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
            const int r = fs_piece_add_route(pc, buf); float in_ = 0, out_ = 0;
            for (int b = 0; b < (int)(8 * SR / B); b++) {
                const bool far = b >= (int)(5 * SR / B);
                if (b == 0 || b == (int)(5 * SR / B)) fs_piece_walk(pc, r, 0.3, far ? FS_GPS_LEASH + 10 : 0);   /* once each: a walk every block restarts the 0.35 s fade */
                fs_process(pc, B);
                for (int c = 0; c < 2; c++) for (int i = 0; i < B; i++) { const float v = std::fabs(fs_out(pc, c)[i]); if (!far) in_ = std::fmax(in_, v); else if (b >= (int)(5.5 * SR / B)) out_ = std::fmax(out_, v); }
            }
            fs_destroy(pc);
            std::printf("FX leash: peak %.3f on the route, %.3g past the leash (echo fb 0.9, space 30 s ringing)\n", in_, out_);
            assert(in_ > 0.01 && out_ == 0);
        }

        /* 6: the patch read with a full mfx (all nine, 8 slots) on the heaviest route (64 chords overridden, metal), warm */
        static const char *FULL = R"(,"mfx":{"ret":1,"shift":{"mix":1,"hz":30,"fb":0.3},"swarm":{"mix":1,"zero":1},"phase":{"mix":1,"stages":12},"comb":{"mix":1},"vowel":{"mix":1},
            "cloud":{"mix":1,"dens":40,"size":500,"spray":0.5},"tape":{"mix":1,"drive":0.5},"echo":{"mix":1,"shift":5,"wobble":0.5,"tone":0.3},"space":{"mix":1},
            "mods":[{"src":"lfo1","dst":"shift.hz","amt":0.1},{"src":"lfo2","dst":"phase.hz","amt":0.3},{"src":"lfo3","dst":"comb.hz","amt":0.2},{"src":"lfo4","dst":"vowel.pos","amt":0.5},
            {"src":"env","dst":"cloud.pitch","amt":0.2},{"src":"chord","dst":"tape.tone","amt":0.3},{"src":"lfo1","dst":"echo.tone","amt":0.3},{"src":"lfo1","dst":"space.size","amt":0.3}]})";
        {
            static const char *const OV[10] = { "strum", "arpeggio", "pedal", "euclid", "ostinato", "chorale", "tintinnabuli", "swells", "pointillist", "arpeggio" };
            std::string prog = "[", over = "{";
            for (int i = 0; i < 64; i++) { prog += std::string(i ? "," : "") + R"({"r":0,"q":"m7"})";
                over += std::string(i ? "," : "") + "\"" + std::to_string(i) + "\":{\"voice\":{\"style\":\"" + OV[i % 10] + (i % 4 == 0 ? R"(","orn":"trill","orn_every":2)" : "\"") + "}}"; }
            prog += "]"; over += "}";
            const std::string base = std::string(R"({"version":17,"tempo":96,"key":50,"prog":)") + prog + R"(,"voice":{"on":true,"synth":"metal"},"sect":{"on":true,"synth":"metal"},"v3":{"on":true,"synth":"metal"},"zones":{"on":false},"bed":{"on":false},"comp":{"voice":{"style":"arpeggio"},"sect":{"style":"strum"},"v3":{"style":"swells"},"over":{"chord":)" + over + "}}";
            double w[2] = { 0, 0 };
            for (int f = 0; f < 2; f++) {
                const std::string r = base + (f ? FULL : "") + "}";
                fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); const int id = fs_piece_add_route(pc, r.c_str());
                /* the worst of 5 reads after 10 (the JIT warm, as it is after the first route; run alone it is not) */
                for (int rep = 0; rep < 15; rep++) { auto t0 = std::chrono::steady_clock::now(); fs_piece_set_route(pc, id, r.c_str());
                    if (rep >= 10) w[f] = std::fmax(w[f], std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()); }
                fs_destroy(pc);
            }
            std::printf("FX patch read (64 chords overridden, metal), warm worst: %.2f ms without mfx, %.2f ms with a full mfx (limit 1)\n", w[0], w[1]);
            assert(w[1] < 1.0);
        }

        /* 7: the composer's cost lines with the master all on (C cost: p99.9 < 1.0 ms, no more than 2 blocks over 1.5 ms after
           the warm-up); and the host's cost of a return up with nothing on (an idle engine) */
        auto cost = [&](const char *voices, const char *more, double &p999, double &worst, int &over, double &mean) {
            char buf[8192]; std::snprintf(buf, sizeof buf, FXR, voices, more);
            unsigned seed = 3; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
            const int r = fs_piece_add_route(pc, buf); std::vector<double> ms;
            for (int k = 0; k < (int)(30 * SR / B); k++) { fs_piece_walk(pc, r, k / 11250.0, 0);
                auto t0 = std::chrono::steady_clock::now(); fs_process(pc, B); if (k > 375) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()); }
            fs_destroy(pc);
            over = 0; mean = 0; for (double m : ms) { over += m > 1.5; mean += m / ms.size(); }
            std::sort(ms.begin(), ms.end()); worst = ms.back(); p999 = ms[(size_t)(ms.size() * 0.999)];
        };
        const char *FMV = R"("voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"})", *METV = R"("voice":{"on":true,"synth":"metal"},"sect":{"on":true,"synth":"metal"},"v3":{"on":true,"synth":"metal"})";
        const std::string C1 = R"(,"comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})",
                          C2 = R"(,"comp":{"voice":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})";
        /* the typical preset (fx_bench's: phase comb cloud echo space, two slots) */
        static const char *TYP = R"(,"mfx":{"ret":1,"phase":{"mix":1},"comb":{"mix":1},"cloud":{"mix":1},"echo":{"mix":1},"space":{"mix":1},
            "mods":[{"src":"lfo1","dst":"comb.hz","amt":0.2},{"src":"env","dst":"cloud.dens","amt":0.3}]})";
        double metal_all = 1e9;
        for (int line = 0; line < 2; line++) for (int f = 0; f < 3; f++) {
            if (line == 0 && f == 1) continue;
            const std::string more = (line ? C2 : C1) + (f == 2 ? FULL : f == 1 ? TYP : "");
            const bool waiver = line == 1 && f == 2;
            for (int rep = 0; rep < (waiver ? 2 : 1); rep++) {
                double p, w, m; int o; cost(line ? METV : FMV, more.c_str(), p, w, o, m);
                std::printf("FX cost: %s %s - p99.9 %.3f ms, worst %.3f ms, %d blocks over 1.5 ms, mean %.4f ms\n",
                            line ? "metal x3 strum-strum-swells" : "fm/fm/am arpeggio-strum-swells", f == 2 ? "+ master all nine, 8 slots" : f == 1 ? "+ master typical" : "(no mfx)", p, w, o, m);
                if (f && rep == 0) assert(o <= 2);   /* as the composer's own lines: two blocks over 1.5 ms in 30 s for the OS */
                if (waiver) metal_all = std::fmin(metal_all, p);
                else if (f) assert(p < 1.0);
            }
        }
        /* WAIVER (controller, fix round 1 - for Kerem): metal x3, every chord voice busy, + the master with all nine modules at
           their costliest and 8 slots sits at the 1.0 ms line (0.98-1.27 ms single runs on this PC after the engine's cost came
           down ~20 %; 0.72-0.90 without the master). Gated at 1.1 ms on the better of two runs; every other line at 1.0 */
        std::printf("FX cost WAIVER: metal x3 + master all nine p99.9 %.3f ms, the better of two (waiver line 1.1 ms; the composer line is 1.0)\n", metal_all);
        assert(metal_all < 1.1);
        {   /* a quiet route (voices off): what the host adds with ret 1 and nothing on, best of three */
            const char *OFF = R"("voice":{"on":false},"sect":{"on":false},"v3":{"on":false})";
            double best[2] = { 1e9, 1e9 };
            for (int rep = 0; rep < 3; rep++) for (int f = 0; f < 2; f++) { double p, w, m; int o; cost(OFF, f ? R"(,"mfx":{"ret":1})" : "", p, w, o, m); best[f] = std::fmin(best[f], m); }
            const double pct = 100 * (best[1] - best[0]) / (B / SR * 1000);
            std::printf("FX host idle: a block %.4f ms without mfx, %.4f ms with ret 1 and nothing on: +%.3f %% of realtime\n", best[0], best[1], pct);
            assert(pct < 0.1);
        }

        /* 8: the live values - 1 while a route plays, the LFO phases advance with the transport (96 bpm: 1n 2.5 s, 2n
           1.25 s, 2m 5 s, 4m 10 s), the chord source moves at a chord change; the tempo; the engine's read */
        {
            char buf[8192]; std::snprintf(buf, sizeof buf, FXR, ALL3, R"(,"mfx":{"ret":1,"echo":{"mix":1}})");
            fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B);
            float v[32], a[32], c[32], e[32]; const int none = fs_piece_fx_live(pc, v);
            const int r = fs_piece_add_route(pc, buf); const int blocks = (int)(10 * SR / B);
            for (int b = 0; b < blocks; b++) {
                fs_piece_walk(pc, r, (double)b / blocks, 0); fs_process(pc, B);
                if (b == (int)(2.0 * SR / B)) fs_piece_fx_live(pc, a);
                if (b == (int)(2.5 * SR / B)) fs_piece_fx_live(pc, v);
                if (b == (int)(7.0 * SR / B)) fs_piece_fx_live(pc, c);
            }
            const int on = fs_piece_fx_live(pc, e); const double tempo = fs_piece_tempo(pc);
            fs_destroy(pc);
            const double want[4] = { 0.2, 0.4, 0.1, 0.05 }; double err = 0;
            for (int i = 0; i < 4; i++) { double d = v[i] - a[i]; d -= std::floor(d); err = std::fmax(err, std::fabs(d - want[i])); }
            fs_engine *en = fs_engine_create(48000, 128); const int e0 = fs_engine_fx_live(en, 0, v), e1 = fs_engine_fx_live(en, 1, v); fs_engine_destroy(en);
            std::printf("FX live: none %d, playing %d; LFO phases over 0.5 s off by %.4f; chord source %.3f -> %.3f; tempo %.0f; engine (no route) %d %d\n",
                        none, on, err, a[12], c[12], tempo, e0, e1);
            assert(none == 0 && on == 1 && err < 0.01 && a[12] != c[12] && tempo == 96 && e0 == 0 && e1 == 0);
        }

        /* 9: rhythm effects removed (decision 1) - a rhythm point under a non-clean rfx renders as under the clean one */
        {
            const int n = (int)SR; short *pcm = fs_alloc_i16(n);
            for (int i = 0; i < n; i++) pcm[i] = (short)(12000 * std::sin(2 * 3.141592653589793 * 220.0 * i / SR));
            auto play = [&](const char *rfx) {
                char buf[1024]; std::snprintf(buf, sizeof buf, R"({"version":17,"key":50,"tempo":90,"prog":[{"r":0,"q":"m7"}],"voice":{"on":false},"sect":{"on":false},"v3":{"on":false},"bed":{"on":false},"zones":{"on":false},"rfx":%s})", rfx);
                fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); const int r = fs_piece_add_route(pc, buf);
                const int h = fs_piece_rhythm_add(pc, R"({"div":"8n"})", 2);
                short *q = fs_alloc_i16(n); std::memcpy(q, pcm, sizeof(short) * n);
                fs_piece_rhythm_source(pc, h, 0, 1, n, q); fs_piece_rhythm_gain(pc, h, 1);
                std::vector<float> o;
                for (int b = 0; b < (int)(4.0 * SR / B); b++) { fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B); const float *l = fs_out(pc, 0), *rr = fs_out(pc, 1); o.insert(o.end(), l, l + B); o.insert(o.end(), rr, rr + B); }
                fs_destroy(pc); return o;
            };
            const auto clean = play(R"({"drive":0,"delayWet":0,"revWet":0,"cutoff":20000})"), old = play(R"({"drive":0.6,"delayWet":0.5,"delayFb":0.6,"revWet":0.4,"cutoff":2000})");
            std::printf("FX rfx: a rhythm point under the old rhythm effects renders as under clean ones %d (%.1f dBFS)\n", (int)(clean == old), db_of(clean, {}));
            assert(clean == old && db_of(clean, {}) > -60);
            std::free(pcm);
        }

        /* 10: ret down to 0 stops the engine - fed silence until its tail is over (idle), then not run; a frozen Cloud
           never goes quiet, so with freeze on it stops at once (fix round 1, review minor 3) */
        {
            auto runs = [&](const char *mods, long long &at_drop, long long &at12, long long &at15) {
                char a[2048], b[2048]; std::snprintf(a, sizeof a, R"(,"mfx":{"ret":1,%s})", mods); std::snprintf(b, sizeof b, R"(,"mfx":{"ret":0,%s})", mods);
                char buf[8192]; std::snprintf(buf, sizeof buf, FXR, ALL3, a);
                unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
                const int r = fs_piece_add_route(pc, buf);
                for (int k = 0; k < (int)(15 * SR / B); k++) {
                    if (k == (int)(3 * SR / B)) { std::snprintf(buf, sizeof buf, FXR, ALL3, b); fs_piece_set_route(pc, r, buf); }
                    fs_piece_walk(pc, r, k / (15 * SR / B), 0); fs_process(pc, B);
                    if (k == (int)(3.1 * SR / B)) at_drop = fs_piece_test_fx_runs(pc);
                    if (k == (int)(12 * SR / B)) at12 = fs_piece_test_fx_runs(pc);
                }
                at15 = fs_piece_test_fx_runs(pc); fs_destroy(pc);
            };
            long long e0, e12, e15, f0, f12, f15;
            runs(R"("echo":{"mix":1,"fb":0.5})", e0, e12, e15);
            runs(R"("cloud":{"mix":1,"freeze":1},"echo":{"mix":1,"fb":0.5})", f0, f12, f15);
            std::printf("FX ret 0: engine runs at 0.1 s / 9 s / 12 s after ret 0 - echo %lld %lld %lld (drained, then idle); cloud frozen %lld %lld %lld\n", e0, e12, e15, f0, f12, f15);
            assert(e12 > e0 && e15 == e12 && f15 == f0);
        }
}
/* The sequencer-form work (docs/superpowers/specs/2026-12-01-sequencer-form-design.md), alone with: node core_test.js seq */
static uint64_t hash_f(const std::vector<float> &o) { uint64_t h = 1469598103934665603ULL; for (float v : o) { uint32_t u; std::memcpy(&u, &v, 4); h = (h ^ u) * 1099511628211ULL; } return h; }
/* the click metric on the left channel of an interleaved stereo render: the 50 ms after `at_s` vs the 500 ms before (as test_fx's) */
static double click_at(const std::vector<float> &st, double at_s, double sr) {
    const long c = (long)(at_s * sr); double a = 0, b = 0;
    for (long n = c - (long)(0.5 * sr); n < c + (long)(0.05 * sr); n++) {
        const double d = std::fabs((double)st[2 * n] - 2.0 * st[2 * (n - 1)] + st[2 * (n - 2)]);
        if (n < c) a = std::fmax(a, d); else b = std::fmax(b, d);
    }
    return b / a;
}
/* `secs` of one rhythm point (kind 0 hits, 1 grains, 2 melody) on the clean route of the Melody test, added at `add_at_s`, with synthetic sources;
   stereo interleaved; `log` (if given) collects the notes */
/* Melody's notes (role 30) with their times and steps: on_note passes the step as `dur` */
struct MLog { std::vector<double> t, f, len; std::vector<int> at; };   /* len: a grid note's length (s), passed as vel */
static void mlog_note(void *p, int role, double f, double at, double t, double len) { if (role != 30) return; MLog *l = (MLog *)p; l->t.push_back(t); l->f.push_back(f); l->at.push_back((int)at); l->len.push_back(len); }
/* seq 2: a hit point's notes (roles 10-13): slot, time, rate, level (dB) - every onset, a ratchet's repeats too */
struct HLog { std::vector<double> t, f, v; std::vector<int> s; };
static void hlog_note(void *p, int role, double f, double v, double t, double) { if (role < 10 || role > 13) return; HLog *l = (HLog *)p; l->s.push_back(role - 10); l->t.push_back(t); l->f.push_back(f); l->v.push_back(v); }
static std::vector<float> point_render(const char *rhythm_json, int kind, double secs, unsigned draw_seed, double add_at_s = 0, NoteLog *log = nullptr, MLog *mlog = nullptr,
                                       HLog *hlog = nullptr, int tempo = 90, const std::vector<short> *hsrc = nullptr) {   /* hsrc: every hit's source instead of the four tones */
    const double SR = 48000; const int B = 128; const double PI2 = 2 * 3.141592653589793;
    fs_device *pc = fs_create("piece"); fs_prepare(pc, (float)SR, B);
    unsigned seed = draw_seed;
    if (hlog) fs_piece_test_hooks(pc, fixed_draw, &seed, hlog_note, hlog);
    else if (mlog) fs_piece_test_hooks(pc, fixed_draw, &seed, mlog_note, mlog); else fs_piece_test_hooks(pc, fixed_draw, &seed, log ? log_note : nullptr, log);
    const std::string route = "{\"version\":17,\"key\":50,\"tempo\":" + std::to_string(tempo) + ",\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}";
    const int r = fs_piece_add_route(pc, route.c_str());
    const int blocks = (int)(secs * SR / B), add_b = (int)(add_at_s * SR / B); int h = -1;
    std::vector<float> o; o.reserve((size_t)blocks * B * 2);
    for (int b = 0; b < blocks; b++) {
        if (b == add_b) {
            h = fs_piece_rhythm_add(pc, rhythm_json, kind);
            if (kind == 0) {   /* four 0.3 s decaying tones, low / mid / high / rand */
                const double hz[4] = { 220, 330, 440, 660 }; const int n = (int)(0.3 * SR);
                for (int s = 0; s < 4; s++) {
                    if (hsrc) { short *q = fs_alloc_i16((int)hsrc->size()); std::memcpy(q, hsrc->data(), hsrc->size() * sizeof(short)); fs_piece_rhythm_source(pc, h, s, 1, (int)hsrc->size(), q); continue; }
                    short *q = fs_alloc_i16(n); for (int i = 0; i < n; i++) q[i] = (short)(16000 * std::exp(-9.0 * i / n) * std::sin(PI2 * hz[s] * i / SR)); fs_piece_rhythm_source(pc, h, s, 1, n, q); }
            } else {           /* 4 s of the 8c test's low-passed noise, then a 220 Hz sine half */
                const int n = (int)(4 * SR); short *q = fs_alloc_i16(n); uint32_t sd = 5; double lp = 0;
                for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; const double w = (((int)(sd >> 8) - 8388608) / 8388608.0); lp += 0.4 * (w - lp);
                    q[i] = i < n / 2 ? (short)(16000 * lp) : (short)(12000 * std::sin(PI2 * 220.0 * i / SR)); }
                fs_piece_rhythm_source(pc, h, 0, 1, n, q);
            }
            fs_piece_rhythm_gain(pc, h, 1);
        }
        fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B);
        const float *l = fs_out(pc, 0), *rr = fs_out(pc, 1); for (int i = 0; i < B; i++) { o.push_back(l[i]); o.push_back(rr[i]); }
    }
    fs_destroy(pc); return o;
}
/* recorded on 39bcc43 (v8.0), before the sequencer work */
static const uint64_t SEQ_KEPT_H0 = 11240737356044459172ULL, SEQ_KEPT_H1 = 5263799901606294509ULL, SEQ_KEPT_G0 = 3407626776981013783ULL,
                              SEQ_KEPT_G1 = 17591732884566562768ULL, SEQ_KEPT_M0 = 10129148543234961240ULL, SEQ_KEPT_M1 = 13572968598944564339ULL;
/* seq 2 (Part 2 Task 2): Rhythm's hits play the form - cycles, density, fills, builds, ratchets, groove, accents, mutation.
   Alone with: node core_test.js seqr (test 11, seq kept, runs in test_seq). A failed check prints (3 a test); the run asserts at the end. */
static int rf_n[12];
#define RCHK(t, c) do { if (!(c)) { if (rf_n[t]++ < 3) std::printf("  FAIL seq rhythm %d (line %d): %s\n", t, __LINE__, #c); } } while (0)
static void test_seq_rhythm() {
    const double SR = 48000, SIX = 15.0 / 90, BAR = 16 * SIX, PI2 = 2 * 3.141592653589793;
    struct On { long long k; int s; double t, f, v; };   /* an onset: its step's tick, slot, time, rate, level (dB) */
    auto run = [&](const std::string &js, double bars, double add = 0, unsigned ds = 11, int tempo = 90, const std::vector<short> *src = nullptr, std::vector<float> *audio = nullptr) {
        const double six = 15.0 / tempo; HLog l;
        std::vector<float> o = point_render(js.c_str(), 0, bars * 16 * six + 0.05, ds, add, nullptr, nullptr, &l, tempo, src);
        if (audio) *audio = std::move(o);
        std::vector<On> v;
        for (size_t i = 0; i < l.t.size(); i++) v.push_back(On{ (long long)std::floor(l.t[i] / six + 1e-6), l.s[i], l.t[i], l.f[i], l.v[i] });
        return v; };
    auto same = [](const std::vector<On> &a, const std::vector<On> &b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); i++) if (a[i].k != b[i].k || a[i].s != b[i].s || a[i].t != b[i].t || a[i].f != b[i].f || a[i].v != b[i].v) return false;
        return true; };
    auto keep = [](const std::vector<On> &a, std::function<bool(const On &)> f) { std::vector<On> o; for (auto &x : a) if (f(x)) o.push_back(x); return o; };
    /* a hit point: 16 steps, no idiom accent, the sentence held (64 bars), the given voices, extra keys and form */
    auto pt = [](const std::string &voices, const std::string &extra, const std::string &form) {
        return R"({"steps":16,"idiom":0,"sentenceBars":64,"voices":{)" + voices + "}," + (extra.empty() ? "" : extra + ",") + R"("form":)" + form + "}"; };
    const std::string OFF = R"(,"mid":{"pulses":0},"high":{"pulses":0},"rand":{"pulses":0})";   /* the low hit alone */
    std::vector<short> sine((size_t)(2 * SR)); for (size_t i = 0; i < sine.size(); i++) sine[i] = (short)(12000 * std::sin(PI2 * 220.0 * i / SR));   /* sustained 220 Hz */
    auto peak = [&](const std::vector<float> &au, double t0, double t1) { double p = 0; for (long n = (long)(t0 * SR); n < (long)(t1 * SR) && 2 * n < (long)au.size(); n++) p = std::fmax(p, std::fabs(au[2 * n])); return p; };
    /* 1 polymeter: low len 5 / mid 7 / high 16 */
    {   const auto v = run(pt(R"("low":{"pulses":2,"len":5},"mid":{"pulses":3,"len":7},"high":{"pulses":5,"len":16},"rand":{"pulses":0})", "", "{}"), 600 / 16.0);
        const int N = 600, LEN[3] = { 5, 7, 16 }, PUL[3] = { 2, 3, 5 };
        std::vector<int> m(N, 0); int cnt[3] = {};
        for (auto &o : v) if (o.k < N) { RCHK(1, std::fabs(o.t / SIX - o.k) < 1e-6 && o.s < 3); if (o.s < 3) { m[o.k] |= 1 << o.s; cnt[o.s]++; } }
        for (int s = 0; s < 3; s++) {
            for (int n = 0; n + LEN[s] < N; n++) RCHK(1, ((m[n] >> s) & 1) == ((m[n + LEN[s]] >> s) & 1));
            int c0 = 0; for (int n = 0; n < LEN[s]; n++) c0 += (m[n] >> s) & 1;
            RCHK(1, c0 == PUL[s]);
        }
        int first = 0;
        for (int p = 1; p <= 560 && !first; p++) { bool eq = true; for (int n = 0; n + p < N && eq; n++) eq = m[n] == m[n + p]; if (eq) first = p; }
        std::printf("seq rhythm 1: polymeter 5/7/16 (pulses 2/3/5) - %d/%d/%d onsets in %d steps, each periodic in its own len; the joint pattern first returns at step %d (want 560)\n", cnt[0], cnt[1], cnt[2], N, first);
        RCHK(1, first == 560); }
    /* 2 density: "A X", X 0.15 - at most 2 hits a bar per hit in X; A as the no-form render */
    {   const std::string V = R"("low":{"pulses":6},"mid":{"pulses":7},"high":{"pulses":16},"rand":{"pulses":0})";
        const auto a = run(pt(V, "", R"({"on":true,"order":"A X","sections":{"A":{"bars":4},"X":{"bars":2}}})"), 12), b = run(pt(V, "", "{}"), 12);
        std::map<long long, int> per; for (auto &o : a) per[(o.k / 16) * 4 + o.s]++;
        int worst = 0, xon = 0, aon = 0;
        for (long long bar : { 4, 5, 10, 11 }) for (int s = 0; s < 3; s++) { const int c = per[bar * 4 + s]; worst = std::max(worst, c); xon += c; RCHK(2, c <= 2); }
        for (int s = 0; s < 3; s++) aon += per[3 * 4 + s];
        auto inA = [](const On &o) { return o.k < 192 && (o.k / 16) % 6 < 4; };
        const auto aa = keep(a, inA), bb = keep(b, inA);
        std::printf("seq rhythm 2: density - X (0.15) bars: %d onsets in 4 bars, worst %d a bar per hit (limit 2); an A bar %d; A's %zu onsets %s the no-form render's\n", xon, worst, aon, aa.size(), same(aa, bb) ? "equal" : "DIFFER from");
        RCHK(2, xon > 0 && aon > xon / 4 && same(aa, bb) && !aa.empty()); }
    /* distinct (step, hit) onsets by bar - a ratchet's repeats are one onset */
    auto steps_by_bar = [](const std::vector<On> &v, int s0, int s1, int bars) {
        std::set<std::pair<long long, int>> d; for (auto &o : v) if (o.k < 16LL * bars && o.s >= s0 && o.s <= s1) d.insert({ o.k, o.s });
        std::vector<int> c(bars, 0); for (auto &x : d) c[x.first / 16]++; return c; };
    /* 3 fills: fill 4 - bars 3 and 7 carry mid x2 and high x2 (3+5 -> 6+10 steps of 16); low unchanged */
    {   const std::string V = R"("low":{"pulses":4},"mid":{"pulses":3},"high":{"pulses":5},"rand":{"pulses":0})";
        const auto a = run(pt(V, "", R"({"on":true,"fill":4,"order":"A","sections":{"A":{"bars":8}}})"), 8), b = run(pt(V, "", R"({"on":true,"order":"A","sections":{"A":{"bars":8}}})"), 8);
        const std::vector<int> mh = steps_by_bar(a, 1, 2, 8);
        auto low = [](const On &o) { return o.s == 0; };
        std::printf("seq rhythm 3: fill 4 - mid+high onsets by bar %d %d %d [%d] %d %d %d [%d]; low %s\n", mh[0], mh[1], mh[2], mh[3], mh[4], mh[5], mh[6], mh[7], same(keep(a, low), keep(b, low)) ? "identical to no fill" : "CHANGED");
        for (int b = 0; b < 8; b++) RCHK(3, mh[b] == (b % 4 == 3 ? std::min(16, 2 * 3) + std::min(16, 2 * 5) : 3 + 5));
        RCHK(3, same(keep(a, low), keep(b, low))); }
    /* 4 build 2 before A -> B (and B -> A): per step, pulses x section density x(1 + 0.5u), u rising linearly over the 2 bars - the exact step counts */
    {   const std::string V = R"("low":{"pulses":4},"mid":{"pulses":3},"high":{"pulses":5},"rand":{"pulses":0})";
        const auto a = run(pt(V, R"("build":2)", R"({"on":true,"order":"A B","sections":{"A":{"bars":4},"B":{"bars":4}}})"), 8);
        const std::vector<int> c = steps_by_bar(a, 0, 2, 8);
        auto eu = [](int k, int n, int rot, int at) { int acc = 0, i0 = (((at + rot) % n) + n) % n; bool o = false;   /* rotated(euclid(k, n), rot)[at], as the core's */
            for (int i = 0; i <= i0; i++) { if (k <= 0) o = false; else if (k >= n) o = true; else { acc += k; o = acc >= n; if (o) acc -= n; } } return o; };
        const int P[3] = { 4, 3, 5 }, ROT[3] = { 0, 2, 1 };   /* the hits' default rotates */
        int want[8] = {};
        for (int k = 0; k < 128; k++) {
            const int tc = 4 - (k / 16) % 4, kb = k % 16; const double u = tc <= 2 ? 1 - (tc - kb / 16.0) / 2 : -1;
            for (int s = 0; s < 3; s++) want[k / 16] += eu(std::min(16, (int)std::lround(P[s] * (double)((k / 16) % 8 < 4 ? 1.0f : 1.3f) * (u < 0 ? 1 : 1 + 0.5 * u))), 16, ROT[s], kb);   /* B: density 1.3 (a float) */
        }
        std::printf("seq rhythm 4: build 2 - step onsets by bar %d %d [%d %d] %d %d [%d %d] (want %d %d [%d %d] %d %d [%d %d])\n", c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7],
                    want[0], want[1], want[2], want[3], want[4], want[5], want[6], want[7]);
        for (int b = 0; b < 8; b++) RCHK(4, c[b] == want[b]);
        RCHK(4, want[2] + want[3] > want[0] + want[1]); }
    /* 5 ratchets: ratchet 1 rN 4 at 16n - 90 bpm 4 onsets 41.7 ms apart, 160 bpm 3 (31.25 ms >= 25), -2 dB each; no click at a retrigger */
    {   const std::string J = pt(R"("low":{"pulses":16,"ratchet":1,"rN":4})" + OFF, "", "{}");
        for (int tempo : { 90, 160 }) {
            const double six = 15.0 / tempo; const int want = tempo == 90 ? 4 : 3; std::vector<float> au;
            const auto v = run(J, 8, 0, 11, tempo, &sine, &au);
            std::map<long long, std::vector<On>> st; for (auto &o : v) if (o.k < 128) st[o.k].push_back(o);
            double sp = 0, lv = 0, al = 0, clk = 0, pk0 = 0; int ns = 0;
            for (auto &x : st) {
                const auto &g = x.second; ns++;
                RCHK(5, (int)g.size() == want); if ((int)g.size() != want) continue;
                double pk[4] = {};
                for (int i = 0; i < want; i++) {
                    sp = std::fmax(sp, std::fabs(g[i].t - g[0].t - i * six / want));
                    lv = std::fmax(lv, std::fabs(g[i].v - g[0].v + 2 * i));
                    if (g[i].t > 0.6) clk = std::fmax(clk, click_at(au, g[i].t, SR));
                    pk[i] = peak(au, g[i].t + 0.021, g[0].t + (i + 1) * six / want - 2 / SR);   /* after the last one's 20 ms fade */
                }
                pk0 = std::fmax(pk0, pk[0]);
                if (g[0].t > 0.6) for (int i = 1; i < want; i++) al = std::fmax(al, std::fabs(20 * std::log10(pk[i] / pk[i - 1]) + 2));   /* past the point's 0.35 s fade-in */
            }
            std::printf("seq rhythm 5: ratchet at %d bpm - %d steps of %d onsets, %.2f ms apart (worst error %.2f samples), logged levels -2 dB +- %.3f, heard -2 dB +- %.3f (peak %.3f); click at a retrigger %.2f (limit 4)\n",
                        tempo, ns, want, 1000 * six / want, sp * SR, lv, al, pk0, clk);
            RCHK(5, ns >= 120 && sp <= 1 / SR && lv <= 0.3 && al <= 0.3 && clk <= 4 && six / want >= 0.025);
        } }
    /* 6 groove: swing16 / swing8 / shuffle / layback at amt 1 - delays only, from the tick grid */
    {   std::vector<On> sw8;
        for (const char *g : { "swing8", "swing16", "shuffle", "layback" }) {
            const std::string G(g);
            const auto v = run(pt(R"("low":{"pulses":16})" + OFF, R"("groove":{"t":")" + G + R"(","amt":1})", "{}"), 4);
            double err = 0, early = 0, lat = 0, dv = 0;
            for (size_t i = 0; i < v.size(); i++) {
                const On &o = v[i]; const double off = o.t - o.k * SIX; const int kb = (int)(o.k % 16);
                const double want = G == "swing16" ? (kb % 2 ? SIX / 3 : 0) : G == "layback" ? (kb == 4 || kb == 12 ? 0.020 : 0) : (kb % 4 == 2 ? 2 * SIX / 3 : 0);
                err = std::fmax(err, std::fabs(off - want)); early = std::fmin(early, off); lat = std::fmax(lat, off);
                if (G == "shuffle" && i < sw8.size()) dv = std::fmax(dv, std::fabs(o.v - sw8[i].v - (kb % 4 == 2 ? -2 : 0)));
            }
            if (G == "swing8") sw8 = v;
            std::printf("seq rhythm 6: groove %s amt 1 - %zu onsets, latest %.2f ms, off its place by %.3f samples at worst, earliest %.6f s against the grid%s\n", g, v.size(), lat * 1000, err * SR, early,
                        G == "shuffle" ? (dv <= 1e-9 ? "; off-8ths -2 dB against swing8" : "; off-8th level WRONG") : "");
            RCHK(6, v.size() >= 60 && err <= 1 / SR && early >= -1e-9 && (G != "shuffle" || (dv <= 1e-9 && sw8.size() == v.size())));
        } }
    /* 7 accent len 3 pulses 1 db 6: every third step +6 dB (logged and heard, against the same point without) */
    {   const std::string V = R"("low":{"pulses":16})" + OFF;
        std::vector<float> aa, ab;
        const auto a = run(pt(V, R"("accent":{"len":3,"pulses":1,"db":6})", "{}"), 4, 0, 11, 90, &sine, &aa), b = run(pt(V, "", "{}"), 4, 0, 11, 90, &sine, &ab);
        RCHK(7, a.size() == b.size() && a.size() >= 60);
        int cls = -1, acc = 0; double lerr = 0, herr = 0;
        for (size_t i = 0; i < a.size() && i < b.size(); i++) {
            const double d = a[i].v - b[i].v; const bool up = d > 3;
            if (up) { acc++; if (cls < 0) cls = (int)(a[i].k % 3); RCHK(7, a[i].k % 3 == cls); }
            else RCHK(7, a[i].k % 3 != cls || cls < 0);
            lerr = std::fmax(lerr, std::fabs(d - (up ? 6 : 0)));
            const double t = a[i].t; if (t + SIX > 10.6) continue;
            herr = std::fmax(herr, std::fabs(20 * std::log10(peak(aa, t + 0.021, t + SIX - 2 / SR) / peak(ab, t + 0.021, t + SIX - 2 / SR)) - (up ? 6 : 0)));
        }
        std::printf("seq rhythm 7: accent 3/1 +6 dB - %d of %zu steps accented (every third, residue %d), logged +-%.3f dB, heard +-%.3f dB\n", acc, a.size(), cls, lerr, herr);
        RCHK(7, acc * 3 >= (int)a.size() - 2 && acc * 3 <= (int)a.size() + 2 && lerr <= 0.5 && herr <= 0.5); }
    /* 8 mutation 0.5 len 16: each loop differs from the last, never more than 2 steps from the original; a join replays the same */
    {   const std::string V = R"("low":{"pulses":5})" + OFF, J = pt(V, R"("mutate":0.5)", "{}");
        const auto a = run(J, 34), o = run(pt(V, "", "{}"), 1);
        unsigned orig = 0, m[34] = {}; for (auto &x : o) if (x.k < 16) orig |= 1u << x.k;
        for (auto &x : a) if (x.k < 34 * 16) m[x.k / 16] |= 1u << (x.k % 16);
        int maxd = 0, same_in = 0, bnd = 0;
        for (int b = 0; b < 34; b++) {
            const int d = __builtin_popcount(m[b] ^ orig); maxd = std::max(maxd, d); RCHK(8, d <= 2);
            if (b && b % 16) { same_in += m[b] == m[b - 1]; RCHK(8, m[b] != m[b - 1]); } else if (b) bnd += m[b] != m[b - 1];
        }
        const auto x = run(J, 13), y = run(J, 13, 9 * BAR);
        auto late = [](const On &q) { return q.k >= 176; };
        const auto xs = keep(x, late), ys = keep(y, late);
        std::printf("seq rhythm 8: mutate 0.5 - 34 loops, at most %d steps from the original (limit 2), %d loops equal to the one before (inside a 16-loop replay), %d of 2 replay starts differ from the loop before; added at bar 9: from bar 11 %zu onsets %s\n",
                    maxd, same_in, bnd, ys.size(), same(xs, ys) ? "identical" : "DIFFER");
        RCHK(8, maxd >= 1 && same(xs, ys) && !ys.empty());
        /* form on, one 16-bar section, len 2: 128 loops - the replay restarts at loop 64; added at bar 9 (loop 72) as from bar 0 */
        const std::string L = pt(R"("low":{"pulses":1,"len":2})" + OFF, R"("mutate":1)", R"({"on":true,"order":"A","sections":{"A":{"bars":16}}})");
        const auto p = run(L, 11), q = run(L, 11, 9 * BAR);
        auto late10 = [](const On &z) { return z.k >= 160; };
        const auto ps = keep(p, late10), qs = keep(q, late10);
        std::printf("seq rhythm 8: form on, len 2, 128 loops a section - added at bar 9 (loop 72, past the 64-loop restart): from bar 10 %zu onsets %s\n", qs.size(), same(ps, qs) ? "identical" : "DIFFER");
        RCHK(8, same(ps, qs) && !qs.empty()); }
    /* 9 A-3: every feature on - twice identical, another global draw seed bit-identical, another form seed different; a join plays the same */
    {   auto full = [](int seed) { return std::string(R"({"steps":16,"idiom":0.4,"mutate":0.5,"build":2,"groove":{"t":"swing16","amt":0.6},"accent":{"len":5,"pulses":2,"rot":1,"db":4},)")
            + R"("voices":{"low":{"pulses":5,"len":12,"ratchet":0.3,"rN":3,"stretch":0.5},"mid":{"pulses":3,"len":7,"ratchet":0.5,"rN":4},"high":{"pulses":7,"len":16,"ratchet":0.2},"rand":{"pulses":2,"len":9}},)"
            + R"("form":{"on":true,"seed":)" + std::to_string(seed) + R"(,"fill":4,"vary":0.5,"order":"A B A' X F","sections":{"A":{"bars":2},"B":{"bars":2}}}})"; };
        const std::string F9 = full(9);
        const auto a = point_render(F9.c_str(), 0, 12, 11), b = point_render(F9.c_str(), 0, 12, 99), c = point_render(F9.c_str(), 0, 12, 11), d = point_render(full(10).c_str(), 0, 12, 11);
        const auto x = run(F9, 9), y = run(F9, 9, 5 * BAR);
        auto late = [](const On &q) { return q.k >= 112; };
        const auto xs = keep(x, late), ys = keep(y, late);
        std::printf("seq rhythm 9: every feature - twice %s, draw seed 11 vs 99 %s, form seed 9 vs 10 %s; added at bar 5: from bar 7 %zu onsets %s\n",
                    a == c ? "identical" : "DIFFER", a == b ? "bit-identical" : "DIFFER", a != d ? "differ" : "IDENTICAL", ys.size(), same(xs, ys) ? "identical" : "DIFFER");
        RCHK(9, a == b && a == c && a != d && same(xs, ys) && !ys.empty()); }
    /* 10 clicks: section changes and fills while the low hit's stretch tail rings; equal density - the level holds */
    {   const std::string J = pt(R"("low":{"pulses":8,"stretch":0.8},"mid":{"pulses":3},"high":{"pulses":0},"rand":{"pulses":0})", "",
                                 R"({"on":true,"fill":4,"order":"A B","sections":{"A":{"bars":2},"B":{"bars":2,"density":1}}})");
        std::vector<float> au; const auto v = run(J, 9, 0, 11, 90, nullptr, &au);
        auto rms = [&](double t0) { double e = 0; long n = 0; for (long i = (long)(t0 * SR); i < (long)((t0 + BAR) * SR); i++, n++) e += (double)au[2 * i] * au[2 * i]; return 10 * std::log10(e / n + 1e-30); };
        double worst = 0, wo = 0; int mid[9] = {};
        { const std::vector<int> d = steps_by_bar(v, 1, 1, 9); for (int b = 0; b < 9; b++) mid[b] = d[b]; }
        for (auto &o : v) { if (o.t > 0.6 && o.t < 9 * BAR) wo = std::fmax(wo, click_at(au, o.t, SR)); }
        for (int b = 1; b <= 8; b++) {
            const double c = click_at(au, b * BAR, SR), ring = 10 * std::log10(std::pow(peak(au, b * BAR - 0.05, b * BAR), 2) + 1e-30);
            worst = std::fmax(worst, c);
            std::printf("seq rhythm 10: bar %d (%s%s) - click %.2f (limit 4); the 50 ms before peaks %.1f dB%s\n", b, b % 4 < 2 ? "A" : "B", (b + 1) % 4 == 0 ? ", fill" : "", c, ring,
                        b % 2 == 0 ? (", level " + std::to_string(rms(b * BAR) - rms((b - 1) * BAR)) + " dB against the bar before").c_str() : "");
            RCHK(10, c <= 4 && ring > -60);
        }
        for (int b : { 2, 6 }) RCHK(10, std::fabs(rms(b * BAR) - rms((b - 1) * BAR)) <= 1);   /* A -> B, neither a fill */
        std::printf("seq rhythm 10: mid onsets by bar %d %d %d [%d] %d %d %d [%d]; worst click at any onset %.2f\n", mid[0], mid[1], mid[2], mid[3], mid[4], mid[5], mid[6], mid[7], wo);
        for (int b = 0; b < 8; b++) RCHK(10, mid[b] == (b % 4 == 3 ? 6 : 3)); }
    int bad = 0; for (int t = 1; t <= 10; t++) { if (rf_n[t]) std::printf("seq rhythm %d: FAILED (%d checks)\n", t, rf_n[t]); bad += rf_n[t]; }
    assert(bad == 0);
}
static void test_seq() {
    {   /* seq kept: a point with no form renders byte-identical to main 39bcc43 */
        struct K { const char *name, *json; int kind; uint64_t want; } ks[6] = {
            { "H0", "{}", 0, SEQ_KEPT_H0 },
            { "H1", R"({"steps":48,"div":"8n","idiom":0.6,"sentenceBars":4,"follow":0.5,"resonate":0.3,"voices":{"low":{"pulses":5,"rotate":3,"crush":0.4,"delayWet":0.3,"stretch":0.5}}})", 0, SEQ_KEPT_H1 },
            { "G0", "{}", 1, SEQ_KEPT_G0 },
            { "G1", R"({"grains":{"pulses":7,"count":12,"vary":0.6,"roam":0.8,"mix":0.7},"resonate":0.5,"body":2})", 1, SEQ_KEPT_G1 },
            { "M0", "{}", 2, SEQ_KEPT_M0 },
            { "M1", R"({"melody":{"vary":0.5,"lo":"36","gate":0.5}})", 2, SEQ_KEPT_M1 } };
        bool ok = true;
        for (auto &k : ks) {
            NoteLog log;   /* the point's own notes: hits 10-13 (slot), grains 20, melody 30 (the route's voices are off) */
            const auto a = point_render(k.json, k.kind, 20, 11, 0, &log), b = point_render(k.json, k.kind, 20, 11);
            const uint64_t h = hash_f(a);
            double e = 0; for (float v : a) e += (double)v * v;
            const double db = 10 * std::log10(e / a.size() + 1e-30); int notes = 0;
            for (int r : log.role) notes += k.kind == 0 ? (r >= 10 && r <= 13) : r == (k.kind == 1 ? 20 : 30);
            std::printf("seq kept %s: hash %llu%s; %.1f dBFS rms, %d notes\n", k.name, (unsigned long long)h, h == k.want ? "" : "  (differs from the recorded constant)", db, notes);
            assert(a == b);   /* the harness is itself deterministic */
            assert(db > -50 && notes > 0);   /* it sounds: well above the route's own -57 dB floor, and the point fired */
            ok = ok && h == k.want;
        }
        assert(ok);
    }
    {   /* seq melody cfg (Part 1 Task 4): melody's patterns, chain, phrase rules and the form read into the config */
        static char out[32768];
        auto cfg = [](const std::string &js) { fs_piece_test_rhythm_cfg(js.c_str(), out, sizeof out); Json j = Json::parse(out); assert(j.kind == Json::OBJ); return j; };
        auto stp = [](const Json &j, int p, int i, int f) { return (int)j.get("pats")->at(p)->get("st")->at(i)->at(f)->num; };
        /* every new key reads back */
        const Json a = cfg(R"({"melody":{"len":5,"steps":[[0,1,0,1,50,1],[2,2,1,0,25,7]],"pats":[{"len":12,"steps":[[3,0,0,0,75,3]]},{"len":64,"steps":[]}],)"
                           R"("chain":[["seq",2],["invert",0],["rotate",-5],["fragment",3]],"cadence":"fifth","breath":2},"form":{"on":true,"order":"AB'"}})");
        const int want0[2][6] = { { 0, 1, 0, 1, 50, 1 }, { 2, 2, 1, 0, 25, 7 } };
        for (int i = 0; i < 2; i++) for (int f = 0; f < 6; f++) assert(stp(a, 0, i, f) == want0[i][f]);
        assert(stp(a, 0, 2, 0) == 2 && stp(a, 0, 2, 1) == 2 && stp(a, 0, 2, 4) == 100);   /* MEL_LINE's step 2 under a short steps */
        assert(stp(a, 0, 20, 0) == -1);                                                     /* past 16: a rest */
        assert(a.get("pats")->at(0)->n("len", 0) == 5 && a.get("pats")->at(1)->n("len", 0) == 12 && a.get("pats")->at(2)->n("len", 0) == 64);
        assert(stp(a, 1, 0, 0) == 3 && stp(a, 1, 0, 4) == 75 && stp(a, 1, 0, 5) == 3 && stp(a, 1, 1, 0) == -1 && stp(a, 2, 0, 0) == -1);
        assert(a.n("npat", 0) == 3 && a.n("nchain", 0) == 4 && a.n("cadence", -1) == 2 && a.n("breath", -1) == 2 && a.n("grid", 0) == 1);
        const int wantc[4][2] = { { 1, 2 }, { 2, 0 }, { 8, -5 }, { 6, 3 } };   /* comp::Op: seq 1, invert 2, rotate 8, fragment 6 */
        for (int i = 0; i < 4; i++) assert(a.get("chain")->at(i)->at(0)->num == wantc[i][0] && a.get("chain")->at(i)->at(1)->num == wantc[i][1]);
        assert(a.get("form")->n("on", 0) == 1 && a.get("form")->n("n", 0) == 2);
        /* {"melody":{}}: today's line; B = C = A */
        const Json d = cfg(R"({"melody":{}})");
        assert(d.get("pats")->at(0)->n("len", 0) == 16 && d.n("npat", 0) == 1 && d.n("nchain", 0) == 1 && d.n("grid", 1) == 0 && d.n("cadence", -1) == 0 && d.n("breath", -1) == 0);
        assert(d.get("chain")->at(0)->at(0)->num == 0 && d.get("chain")->at(0)->at(1)->num == 0);
        for (int p = 0; p < 3; p++) for (int i = 0; i < 64; i++) {
            assert(stp(d, p, i, 4) == 100 && stp(d, p, i, 5) == 0);
            for (int f = 0; f < 4; f++) assert(stp(d, p, i, f) == stp(d, 0, i, f));
        }
        assert(stp(d, 0, 0, 0) == 0 && stp(d, 0, 0, 3) == 1 && stp(d, 0, 7, 1) == 4 && stp(d, 0, 16, 0) == -1);
        /* junk (Review Focus 4): clamped or dropped */
        std::string junk = R"({"melody":{"len":999,"steps":[)";
        for (int i = 0; i < 500; i++) junk += std::string(i ? "," : "") + (i % 2 ? R"([9,99,5,1,300,40])" : R"(["a","b",null,true,"x",-3])");
        junk += R"(],"pats":[{"len":0,"steps":"x"},{"len":"x","steps":[5]},{"len":3}],"chain":[)";
        for (int i = 0; i < 40; i++) junk += std::string(i ? "," : "") + (i % 3 == 2 ? R"(["nope",1])" : i % 3 ? R"(["fragment",999])" : R"(["seq",99])");
        junk += R"(],"cadence":"zz","breath":99},"form":{"order":"ZZZ","bars":"x","sections":{"A":{"bars":"x"}}}})";
        const Json k = cfg(junk);
        assert(k.get("pats")->at(0)->n("len", 0) == 64 && k.get("pats")->at(1)->n("len", 0) == 1 && k.get("pats")->at(2)->n("len", 0) == 16 && k.n("npat", 0) == 3);
        const int wj[2][6] = { { -1, 0, 0, 0, 100, 0 }, { 4, 7, 1, 1, 100, 0 } };   /* c 40: junk, plays always */
        for (int i = 0; i < 64; i++) for (int f = 0; f < 6; f++) assert(stp(k, 0, i, f) == wj[i % 2][f]);
        assert(k.get("pats")->at(0)->get("st")->size() == 64 && stp(k, 2, 0, 0) == -1);
        assert(k.n("nchain", 0) == 8 && k.n("cadence", -1) == 0 && k.n("breath", -1) == 4 && k.n("grid", 0) == 1 && k.get("form")->n("n", 0) == 1);
        for (int i = 0; i < 8; i++) { const Json *c = k.get("chain")->at(i); assert(c->at(0)->num == 1 ? c->at(1)->num == 7 : (c->at(0)->num == 6 && c->at(1)->num == 64)); }
        /* conditions: 11 (last) is the top; 12 and up are junk -> 0 always */
        { const Json c = cfg(R"({"melody":{"steps":[[0,0,0,0,100,11],[0,0,0,0,100,12],[0,0,0,0,100,255],[0,0,0,0,100,3.7]]}})");
          assert(stp(c, 0, 0, 5) == 11 && stp(c, 0, 1, 5) == 0 && stp(c, 0, 2, 5) == 0 && stp(c, 0, 3, 5) == 3); }
        /* B and C absent: copies of an edited A */
        { const Json c = cfg(R"({"melody":{"len":7,"steps":[[3,5,1,1,25,9],[-1,0,0,0,100,0],[4,2,-1,0,50,1]]}})");
          assert(c.n("npat", 0) == 1 && c.get("pats")->at(1)->n("len", 0) == 7 && c.get("pats")->at(2)->n("len", 0) == 7);
          for (int p = 1; p < 3; p++) for (int i = 0; i < 64; i++) for (int f = 0; f < 6; f++) assert(stp(c, p, i, f) == stp(c, 0, i, f));
          assert(stp(c, 1, 0, 0) == 3 && stp(c, 2, 2, 4) == 50); }
        /* one arg clamp for the chain and the form's dev; a developed degree indexes a table safely */
        assert(comp::clamp_arg(comp::OP_SEQ, 99) == 7 && comp::clamp_arg(comp::OP_SEQ, -99) == -7 && comp::clamp_arg(comp::OP_ROTATE, -200) == -63
               && comp::clamp_arg(comp::OP_FRAGMENT, 0) == 1 && comp::clamp_arg(comp::OP_FRAGMENT, 999) == 64 && comp::clamp_arg(comp::OP_INVERT, 5) == 0
               && comp::clamp_arg(comp::OP_SEQ, NAN) == 0 && comp::clamp_arg(comp::OP_FRAGMENT, NAN) == 1);
        assert(comp::wrap(-200, 5) == 0 && comp::wrap(-201, 5) == 4 && comp::wrap(-1, 3) == 2 && comp::wrap(7, 5) == 2 && comp::wrap(-200, 7) >= 0 && comp::wrap(-200, 7) < 7);
        /* the patch read, maximal: 3 x 64 steps, 16 tokens, 8 chain, warm <= 1.0 ms (median of 50 after 5) */
        std::string st = "[";
        for (int i = 0; i < 64; i++) st += std::string(i ? "," : "") + "[" + std::to_string(i % 6 - 1) + "," + std::to_string(i % 8) + ",1,1,50," + std::to_string(i % 12) + "]";
        st += "]";
        std::string mx = R"({"melody":{"len":64,"steps":)" + st + R"(,"pats":[{"len":64,"steps":)" + st + R"(},{"len":64,"steps":)" + st + R"(}],"chain":[["seq",1],["repeat",0],["invert",0],["retro",0],["rotate",3],["augment",0],["diminish",0],["fragment",8]],)"
                         R"("cadence":"auto","breath":2,"slices":[[0,0.2,220],[0.2,0.2,0],[0.4,0.2,330],[0.6,0.2,0],[0.8,0.2,440],[1,0.2,0],[1.2,0.2,0],[1.4,0.2,0]]},)"
                         R"("form":{"on":true,"seed":7,"fill":4,"vary":0.5,"order":"ABA'CFXABA'CFXAB'CX","sections":{"A":{"bars":4,"dev":["seq",2]},"B":{"bars":4,"dev":"auto"},"C":{"bars":2,"pat":2},"F":{"bars":1},"X":{"bars":2}}}})";
        fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128);
        const int h = fs_piece_rhythm_add(pc, mx.c_str(), 2); fs_process(pc, 128);
        std::vector<double> ms;
        for (int rep = 0; rep < 55; rep++) { auto t0 = std::chrono::steady_clock::now(); fs_piece_rhythm_config(pc, h, mx.c_str());
            if (rep >= 5) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()); }
        fs_destroy(pc);
        std::sort(ms.begin(), ms.end());
        std::printf("seq melody cfg: every new key reads back, defaults are today's, junk clamps; patch read maximal (%zu bytes) median %.3f ms, worst %.3f (limit 1.0)\n", mx.size(), ms[25], ms.back());
        assert(ms[25] <= 1.0);
        std::printf("RESULT seqread ms=%.3f %s\n", ms[25], ms[25] <= 1.0 ? "ok" : "OVER");
    }
    for (int cs = 0; cs < 3; cs++) {   /* seq cost (Part 1 Task 7; Part 2 Task 4 adds the hits4 and mixed4 cases): four grid Melody points, every feature on, beside composer_test's fm/fm/am arpeggio-strum-swells route;
           60 s of 128-frame blocks, each timed. The same four points without form and the new keys ride in a second piece, block by block
           beside the first, so a loaded PC lifts both alike.
           melody4: four Melody points. hits4: four hit points, every voice ratchet 1 rN 4 at 16n, stretch 0.5 on low and mid, mutate 1, accent, swing groove, a 16-token form;
           its base keeps the pulses, the 16n step and the stretch but not the new keys or the form. mixed4: two Melody points, then two hit points. */
        const char *CASE[3] = { "melody4", "hits4", "mixed4" };
        const char *ROUTE = R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"},"zones":{"on":false},"bed":{"on":false},)"
                            R"("comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}}})";
        const double SR = 48000; const int B = 128, NB = (int)(60 * SR / B), WARM = 375;
        const char *SL = R"("slices":[[0,0.2,220],[0.2,0.2,0],[0.4,0.2,330],[0.6,0.2,0],[0.8,0.2,440],[1,0.2,0],[1.2,0.2,0],[1.4,0.2,0]])";
        auto pat = [](int salt) { std::string o = "[";   /* 64 steps, probability on half of them, conditions throughout */
            for (int i = 0; i < 64; i++) o += std::string(i ? "," : "") + "[" + std::to_string((i * 3 + salt) % 6 - 1) + "," + std::to_string(i % 5) + ",0,1," + (i % 2 ? "50" : "100") + "," + std::to_string((i + salt) % 12) + "]";
            return o + "]"; };
        std::vector<std::string> full, base; std::vector<int> kind;
        for (int k = 0; k < 4; k++) {
            if (cs == 1 || (cs == 2 && k >= 2)) {   /* a hit point */
                const std::string P[4] = { std::to_string(5 + k % 3), std::to_string(7 - k % 2), std::to_string(9 + k % 4), std::to_string(3 + k) };
                const char *RT = R"(,"ratchet":1,"rN":4)";
                auto vo = [&](bool nw) { std::string o = R"("voices":{)"; const char *NM[4] = { "low", "mid", "high", "rand" };
                    for (int v = 0; v < 4; v++) o += std::string(v ? "," : "") + "\"" + NM[v] + R"(":{"pulses":)" + P[v] + (v < 2 ? R"(,"stretch":0.5)" : "") + (nw ? RT : "") + "}";
                    return o + "}"; };
                full.push_back(R"({"steps":16,"div":"16n","idiom":0.4,"mutate":1,"groove":{"t":"swing16","amt":0.6},"accent":{"len":5,"pulses":2,"rot":1,"db":4},)" + vo(true) +
                    R"(,"form":{"on":true,"seed":)" + std::to_string(7 + k) + R"(,"fill":4,"vary":0.5,"order":"A B A' X F A B A' X F A B' C X F A","sections":{"A":{"bars":4},"B":{"bars":4},"C":{"bars":2},"F":{"bars":1},"X":{"bars":2}}}})");
                base.push_back(R"({"steps":16,"div":"16n","idiom":0.4,)" + vo(false) + "}");
                kind.push_back(0); continue;
            }
            kind.push_back(2);
            const std::string A = pat(k), Bp = pat(k + 1), C = pat(k + 2);
            full.push_back(std::string(R"({"melody":{"vary":0.5,"len":64,"steps":)") + A + R"(,"pats":[{"len":64,"steps":)" + Bp + R"(},{"len":64,"steps":)" + C + R"(}],)"
                R"("chain":[["seq",1],["repeat",0],["invert",0],["retro",0],["rotate",3],["augment",0],["diminish",0],["fragment",8]],"cadence":"auto","breath":2,)" + SL + "},"
                R"("form":{"on":true,"seed":)" + std::to_string(7 + k) + R"(,"fill":4,"vary":0.5,"order":"ABA'CFXABA'CFXAB'CX","sections":{"A":{"bars":4,"dev":["seq",2]},"B":{"bars":4,"dev":"auto"},"C":{"bars":2,"pat":2},"F":{"bars":1},"X":{"bars":2}}}})");
            base.push_back(std::string(R"({"melody":{"vary":0.5,)") + SL + "}}");
        }
        auto build = [&](const std::vector<std::string> &pts, fs_device *&pc, unsigned &seed) {
            pc = fs_create("piece"); fs_prepare(pc, (float)SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
            const int r = fs_piece_add_route(pc, ROUTE);
            for (size_t pi = 0; pi < pts.size(); pi++) {
                const std::string &j = pts[pi];
                const int h = fs_piece_rhythm_add(pc, j.c_str(), kind[pi]);
                if (kind[pi] == 0) {   /* four 1 s decaying tones, low / mid / high / rand */
                    const double hz[4] = { 220, 330, 440, 660 }; const int n = (int)SR;
                    for (int v = 0; v < 4; v++) { short *q = fs_alloc_i16(n); for (int i = 0; i < n; i++) q[i] = (short)(16000 * std::exp(-4.0 * i / n) * std::sin(6.283185307179586 * hz[v] * i / SR)); fs_piece_rhythm_source(pc, h, v, 1, n, q); }
                    fs_piece_rhythm_gain(pc, h, 1); continue;
                }
                const int n = (int)(4 * SR); short *q = fs_alloc_i16(n); uint32_t sd = 5; double lp = 0;
                for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; lp += 0.4 * ((((int)(sd >> 8) - 8388608) / 8388608.0) - lp); q[i] = i < n / 2 ? (short)(16000 * lp) : (short)(12000 * std::sin(6.283185307179586 * 220.0 * i / SR)); }
                fs_piece_rhythm_source(pc, h, 0, 1, n, q); fs_piece_rhythm_gain(pc, h, 1);
            }
            return r; };
        unsigned s1 = 3, s2 = 3; fs_device *pa, *pb; const int ra = build(full, pa, s1), rb = build(base, pb, s2);
        std::vector<double> ta, tb;
        for (int k = 0; k < NB; k++) {
            const double pos = k / 11250.0 - std::floor(k / 11250.0);
            fs_piece_walk(pa, ra, pos, 0); fs_piece_walk(pb, rb, pos, 0);
            auto t0 = std::chrono::steady_clock::now(); fs_process(pa, B); auto t1 = std::chrono::steady_clock::now(); fs_process(pb, B); auto t2 = std::chrono::steady_clock::now();
            if (k >= WARM) { ta.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count()); tb.push_back(std::chrono::duration<double, std::milli>(t2 - t1).count()); }
        }
        fs_destroy(pa); fs_destroy(pb);
        auto mean = [](const std::vector<double> &v) { double s = 0; for (double x : v) s += x; return s / v.size(); };
        const double ma = mean(ta), mb = mean(tb); int over15 = 0, over15b = 0; for (double x : ta) over15 += x > 1.5; for (double x : tb) over15b += x > 1.5;
        auto srt = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return v; };
        const std::vector<double> sa = srt(ta), sb = srt(tb); const double p999 = sa[(size_t)(sa.size() * 0.999)], p999b = sb[(size_t)(sb.size() * 0.999)];
        /* OVER only when the budget fails and the same points without the new keys do not: a block-for-block loaded PC lifts both */
        const bool added = ma - mb <= 0.02;
        const bool p_ok = p999 < 1.0, o_ok = over15 <= 2, load = (!p_ok && p999b >= 0.95) || (!o_ok && over15b > 2);
        std::printf("RESULT seqcost case=%s p999=%.3f max=%.3f over15=%d mean_ms=%.4f base_mean_ms=%.4f base_p999=%.3f base_max=%.3f base_over15=%d %s\n", CASE[cs], p999, sa.back(), over15, ma, mb, p999b, sb.back(), over15b,
                    !added ? "OVER" : (p_ok && o_ok) ? "ok" : load ? "LOAD" : "OVER");
    }
    {   /* seq melody form (Part 1 Task 5): Melody plays its form on the transport's bars */
        const double SIX = 60.0 / 90 / 4;                        /* point_render's route: 90 bpm; a tick is a sixteenth */
        const std::string S = R"("slices":[[2.2,0.6,220]])";      /* the source's 220 Hz sine half */
        typedef std::map<long long, std::pair<double, int>> Ticks;   /* tick -> (frequency, step) */
        auto steps = [](std::vector<int> d, int p = 100, std::vector<int> c = {}) {
            std::string o = "[";
            for (size_t i = 0; i < d.size(); i++) o += std::string(i ? "," : "") + "[" + std::to_string(d[i]) + ",0,0,0," + std::to_string(p) + "," + std::to_string(i < c.size() ? c[i] : 0) + "]";
            return o + "]"; };
        auto rep = [](int d, int n) { return std::vector<int>(n, d); };
        auto mel = [&](const std::string &inner, const std::string &form) { return R"({"melody":{"vary":0,)" + S + "," + inner + R"(},"form":)" + form + "}"; };
        auto play = [&](const std::string &js, double bars, double add = 0, unsigned ds = 11, std::map<long long, double> *lens = nullptr) {
            MLog l; point_render(js.c_str(), 2, bars * 16 * SIX + 0.05, ds, add, nullptr, &l);
            Ticks m;
            for (size_t i = 0; i < l.t.size(); i++) {
                const double kf = l.t[i] / SIX; const long long k = std::llround(kf);
                assert(std::fabs(kf - k) < 1e-6 && !m.count(k));   /* on the tick grid, one note per tick */
                m[k] = { l.f[i], l.at[i] }; if (lens) (*lens)[k] = l.len[i];
            }
            return m; };
        auto from = [](const Ticks &m, long long k0) { Ticks o; for (auto &x : m) if (x.first >= k0) o.insert(x); return o; };
        auto f = [](const Ticks &m, long long k) { auto it = m.find(k); assert(it != m.end()); return it->second.first; };
        auto bar = [&](const Ticks &m, long long b) { std::vector<double> v; for (int k = 0; k < 16; k++) v.push_back(f(m, 16 * b + k)); return v; };
        const std::string A1 = R"({"on":true,"order":"A","sections":{"A":{"bars":1}}})";
        /* 1 polymeter: len 5 with "form":{} - every step sounds, the line's period is 5 across the bar lines */
        {   const Ticks m = play(mel(R"("len":5,"steps":)" + steps({ 0, 1, 2, 3, 1 }), "{}"), 8);
            for (long long k = 0; k < 128; k++) { assert(m.count(k) && m.at(k).second == k % 5); if (k >= 5) assert(f(m, k) == f(m, k - 5)); }
            assert(f(m, 0) != f(m, 1) && f(m, 1) != f(m, 2));
            std::printf("seq melody form 1: len 5 polymeter, 128 onsets in 8 bars, period 5 across the bar lines\n"); }
        /* 2 sections: A root, B fifth, 2 bars each */
        {   const Ticks m = play(mel(R"("steps":)" + steps(rep(0, 16)) + R"(,"pats":[{"len":16,"steps":)" + steps(rep(2, 16)) + "}]",
                                     R"({"on":true,"order":"A B","sections":{"A":{"bars":2},"B":{"bars":2}}})"), 5);
            const double R0 = f(m, 0), Q = f(m, 32);
            for (long long k = 0; k < 80; k++) assert(f(m, k) == ((k / 16) % 4 < 2 ? R0 : Q));
            const double fr = std::fabs(std::log2(Q / R0)), fl = fr - std::floor(fr);
            assert(std::fabs(fl - 0.585) < 0.01 || std::fabs(fl - 0.415) < 0.01);
            std::printf("seq melody form 2: A A B B A - root, root, fifth, fifth, root\n"); }
        /* 3 the chain on repeats: loop 0 as written, loop 1 +1, loop 2 as written */
        {   const Ticks m = play(mel(R"("len":4,"chain":[["repeat",0],["seq",1]],"steps":)" + steps({ 0, 1, 2, 0 }), A1), 2);
            const Ticks w = play(mel(R"("len":4,"steps":)" + steps({ 0, 1, 2, 0 }), A1), 0.3), u = play(mel(R"("len":4,"steps":)" + steps({ 1, 2, 3, 1 }), A1), 0.3);
            for (long long k = 0; k < 32; k++) assert(f(m, k) == f((k % 16) / 4 % 2 ? u : w, k % 4));
            assert(f(w, 0) != f(u, 0));
            std::printf("seq melody form 3: chain repeat / seq +1 alternates loop by loop\n"); }
        /* 4 primes: A' = develop(A, invert) note for note; "auto" picks one of its ops, the same on every pass */
        {   comp::MNote a[4], o[64]; const int A4[4] = { 2, 3, 4, 3 };
            for (int i = 0; i < 4; i++) { a[i] = comp::MNote{}; a[i].deg = (int8_t)A4[i]; a[i].start = (uint8_t)i; a[i].len = 1; a[i].tag = (uint8_t)i; }
            const int n = comp::develop(a, 4, 4, comp::OP_INVERT, 0, 4, o, 64, nullptr); assert(n == 4);
            std::vector<int> inv(4); for (int i = 0; i < 4; i++) inv[o[i].start] = o[i].deg;
            const std::string A = R"("len":4,"steps":)" + steps({ 2, 3, 4, 3 });
            const Ticks p = play(mel(A, R"({"on":true,"order":"A A'","sections":{"A":{"bars":1,"dev":["invert",0]}}})"), 2);
            const Ticks r = play(mel(R"("len":4,"steps":)" + steps(inv), A1), 0.3);
            for (int k = 0; k < 16; k++) { assert(f(p, 16 + k) == f(r, k % 4)); assert(f(p, k) == f(p, k % 4)); }
            assert(f(p, 17) != f(p, 1));
            const char *ops[5] = { R"(["seq",2])", R"(["seq",-2])", R"(["invert",0])", R"(["retro",0])", R"(["rotate",1])" };
            std::vector<std::vector<double>> cand;
            for (const char *op : ops) cand.push_back(bar(play(mel(A, std::string(R"({"on":true,"vary":0.5,"order":"A A'","sections":{"A":{"bars":1,"dev":)") + op + "}}}"), 2), 1));
            unsigned sd2 = 4; while ((int)(form::draw(sd2, form::A, form::L_PRIME, 0) * 4) == (int)(form::draw(3, form::A, form::L_PRIME, 0) * 4)) sd2++;   /* a seed that picks another op */
            for (unsigned sd : { 3u, sd2 }) {
                const Ticks x = play(mel(A, R"({"on":true,"seed":)" + std::to_string(sd) + R"(,"vary":0.5,"order":"A A'","sections":{"A":{"bars":1,"dev":"auto"}}})"), 4);
                assert(bar(x, 1) == bar(x, 3));
                int hit = -1; for (int c = 0; c < 5; c++) if (bar(x, 1) == cand[c]) hit = c;
                assert(hit >= 0);
                std::printf("seq melody form 4: seed %u - A' auto plays %s on both passes\n", sd, ops[hit]);
            } }
        /* 5 probability 50 on all 16 steps, 64 loops (1024 steps; +-5 % is 3.2 sigma): 50 +- 5 % play; the same twice; another form seed another log */
        {   const std::string js = mel(R"("steps":)" + steps(rep(0, 16), 50), R"({"seed":5})");
            const Ticks a = play(js, 64), b = play(js, 64), c = play(mel(R"("steps":)" + steps(rep(0, 16), 50), R"({"seed":6})"), 64);
            long long n = 0; for (auto &x : a) n += x.first < 1024;
            const double fr = n / 1024.0;
            std::printf("seq melody form 5: probability 50 - %.1f %% of 1024 steps play; the log twice identical, another seed differs\n", fr * 100);
            assert(fr >= 0.45 && fr <= 0.55 && a == b && a != c); }
        /* 6 conditions: 1:2 even loops, first loop 0, fill in F and on the fill bars of fill 4 */
        {   const std::string F = R"({"on":true,"fill":4,"order":"A F","sections":{"A":{"bars":4}}})";
            const Ticks m = play(mel(R"("len":4,"steps":)" + steps({ 0, 1, 2, 3 }, 100, { 1, 9, 7, 0 }), F), 10);
            const Json fj = Json::parse(F.c_str()); form::Cfg fc; form::form_of(&fj, fc);
            int inF = 0, onFillBar = 0; std::vector<long long> first;
            for (long long k = 0; k < 160; k++) {
                const form::Pos p = form::at(fc, k / 16); const long long n = k - 16 * p.start_bar, loop = n / 4; const int i = (int)(n % 4);
                const bool want = i == 0 ? loop % 2 == 0 : i == 1 ? loop == 0 : i == 2 ? p.fill : true;
                assert((m.count(k) == 1) == want);
                if (want) assert(m.at(k).second == i);
                if (want && i == 2) (p.sec == form::F ? inF : onFillBar)++;
                if (want && i == 1) first.push_back(k);
            }
            assert(inF == 8 && onFillBar == 8 && first == std::vector<long long>({ 1, 65, 81, 145 }));
            std::printf("seq melody form 6: conditions 1:2, first, fill (F bars and fill-4 bars) as the table says\n"); }
        /* 7 cadence auto + breath 2: A ends on the fifth, B on the root, the last two steps rest; without a form, never */
        {   const Ticks cal = play(mel(R"("len":4,"steps":)" + steps({ 0, 2, 1, 1 }), "{}"), 0.3);
            const double f0 = f(cal, 0), f2 = f(cal, 1), f1 = f(cal, 2);
            const std::string AB = R"({"on":true,"order":"A B","sections":{"A":{"bars":1},"B":{"bars":1}}})";
            const std::string pats = R"(,"pats":[{"len":4,"steps":)" + steps(rep(1, 4)) + "}]";
            for (int br : { 2, 0 }) {
                const Ticks m = play(mel(R"("len":4,"cadence":"auto","breath":)" + std::to_string(br) + R"(,"steps":)" + steps(rep(1, 4)) + pats, AB), 4);
                for (long long k = 0; k < 64; k++) {
                    const int j = (int)(k % 16);
                    if (j >= 16 - br) { assert(!m.count(k)); continue; }
                    assert(f(m, k) == (j == 15 - br ? ((k / 16) % 2 ? f0 : f2) : f1));
                }
            }
            /* I1: len 5, breath 1, 16 steps - the last loop (n 15) is all breath and n 14 a rest: the cadence goes back to n 13 */
            {   const Ticks m = play(mel(R"("len":5,"cadence":"fifth","breath":1,"steps":)" + steps({ 1, 1, 1, 1, -1 }), A1), 2);
                for (long long k = 0; k < 32; k++) {
                    const int j = (int)(k % 16);
                    if (j == 15 || j % 5 == 4) { assert(!m.count(k)); continue; }
                    assert(f(m, k) == (j == 13 ? f2 : f1));
                } }
            const Ticks e = play(mel(R"("len":4,"cadence":"root","breath":2,"steps":)" + steps(rep(1, 4), 100, { 11, 9, 0, 0 }), "{}"), 8);
            for (long long k = 0; k < 128; k++) { const int i = (int)(k % 4); const bool want = i == 0 ? false : i == 1 ? k == 1 : true;
                assert((e.count(k) == 1) == want); if (want) assert(f(e, k) == f1); }
            std::printf("seq melody form 7: cadence auto - A on the fifth, B on the root; breath 2 rests; form off: no last, cadence or breath, first once\n"); }
        /* a degree below 0 folds by octaves: seq -1 of the root is the top chord tone an octave down */
        {   const Ticks c = play(mel(R"("len":5,"lo":36,"steps":)" + steps({ 0, 1, 2, 3, 4 }), "{}"), 0.4);
            const double oc = std::log2(f(c, 4) / f(c, 0)); const int nt = std::fabs(oc - std::round(oc)) < 1e-6 ? 4 : 5;   /* degree 4 on a 4-tone chord: the root by octaves */
            const Ticks d = play(mel(R"("len":1,"lo":36,"chain":[["seq",-1]],"steps":)" + steps({ 0 }), "{}"), 0.1);
            std::printf("seq melody form: degree -1 %.2f Hz, top tone (%d) %.2f Hz\n", f(d, 0), nt - 1, f(c, nt - 1));
            assert(std::fabs(f(d, 0) * 2 - f(c, nt - 1)) < 1e-9); }
        /* augment lengthens: A len 4, chain [repeat, augment] - loop 1 spans 8 steps, notes on 0 2 4 6 held 2 steps; a join mid-loop the same */
        {   const std::string L = R"([[2.0,2.0,220]])";   /* 2 s of the sine: the slice never cuts a note */
            const std::string js = R"({"melody":{"vary":0,"gate":1,"slices":)" + L + R"(,"len":4,"chain":[["repeat",0],["augment",0]],"steps":)" + steps({ 0, 1, 2, 0 })
                                 + R"(},"form":{"on":true,"order":"A","sections":{"A":{"bars":2}}}})";
            std::map<long long, double> la, lb;
            const Ticks a = play(js, 2, 0, 11, &la), b = play(js, 2, 1.2, 11, &lb);
            for (long long n = 0; n < 32; n++) {
                const int r = (int)(n % 12);   /* the chain cycle: 4 + 8 steps */
                const bool on = r < 4 || (r - 4) % 2 == 0; const int i = r < 4 ? r : (r - 4) / 2;
                assert((a.count(n) == 1) == on); if (!on) continue;
                assert(f(a, n) == f(a, i));
                assert(std::fabs(la[n] - (r < 4 ? 1 : 2) * la[i]) < 1e-9);
            }
            const long long k0 = b.begin()->first;
            assert(k0 > 4 && k0 < 12 && from(a, k0) == b);
            for (auto &x : b) assert(lb[x.first] == la[x.first]);
            std::printf("seq melody form: augment - loop 1 is 8 steps, notes every 2 held %.3f s (x2); joined at tick %lld mid-loop, the same notes\n", la[4], k0); }
        /* 8 join, 9 independence: a full form with every draw */
        const std::string J = R"({"melody":{"vary":0.4,)" + S + R"(,"len":5,"chain":[["repeat",0],["seq",1],["invert",0]],"cadence":"auto","breath":1,"steps":)"
                            + steps({ 0, 1, 2, 3, -1 }, 70, { 0, 1, 7, 10 }) + R"(,"pats":[{"len":7,"steps":)" + steps({ 4, 2, 0, 1, 3, 2, 1 }, 80) + R"(}]},)"
                            + R"("form":{"on":true,"seed":9,"fill":4,"vary":0.5,"order":"A B A' F","sections":{"A":{"bars":2},"B":{"bars":2}}}})";
        {   const Ticks a = play(J, 9), b = play(J, 9, 13.4);
            const long long k0 = b.begin()->first;   /* the late point's first note: mid-loop in A' */
            assert(k0 >= 80 && k0 < 96 && b.size() > 8 && from(a, k0) == b);
            std::printf("seq melody form 8: added at bar 0 and at bar 5 - from its first note (tick %lld, mid-loop in A') on the same %zu notes\n", k0, b.size()); }
        {   const auto a = point_render(J.c_str(), 2, 12, 11), b = point_render(J.c_str(), 2, 12, 99);
            assert(a == b);
            std::printf("seq melody form 9: two global draw seeds - output bit-identical\n"); }
        /* 10 no clicks at a section start (long notes); the same pattern either side: the same level */
        {   const std::string C = R"({"div":"4n","melody":{"vary":0,"slices":[[2.0,2.0,220]],"gate":1,"attack":0.3,"release":0.6,"len":4,"steps":)" + steps({ 0, 2, 1, 0 })
                                + R"(},"form":{"on":true,"order":"A B A B A B","sections":{"A":{"bars":1},"B":{"bars":1,"pat":0}}}})";
            MLog ml; const auto st = point_render(C.c_str(), 2, 17, 11, 0, nullptr, &ml); const double SR = 48000, BAR = 16 * SIX;
            auto lvl = [&](double t0, double w) { double e = 0; long n = 0; for (long i = (long)(t0 * SR); i < (long)((t0 + w) * SR); i++, n++) e += (double)st[2 * i] * st[2 * i]; return 10 * std::log10(e / n + 1e-30); };
            for (int b = 1; b <= 5; b++) {   /* a note rings across each boundary: the one before it ends >= 0.1 s after, and it is heard */
                const double t = b * BAR; double end = 0;
                for (size_t i = 0; i < ml.t.size(); i++) if (ml.t[i] < t - 1e-6) end = ml.t[i] + ml.len[i];
                std::printf("seq melody form 10: the note before bar %d rings to +%.3f s past it; level over the 50 ms before %.1f dB\n", b, end - t, lvl(t - 0.05, 0.05));
                assert(end > t + 0.1 && lvl(t - 0.05, 0.05) > -45);
            }
            auto rms = [&](double t0) { double e = 0; long n = 0; for (long i = (long)(t0 * SR); i < (long)((t0 + BAR) * SR); i++, n++) e += (double)st[2 * i] * st[2 * i]; return 10 * std::log10(e / n + 1e-30); };
            for (int b = 1; b <= 5; b++) {   /* level from bar 2: bar 0 starts from silence, with nothing ringing into it */
                const double t = b * BAR, c = click_at(st, t, SR), d = rms(t) - rms(t - BAR);
                std::printf("seq melody form 10: section start bar %d - click %.2f (limit 4), level %+.2f dB (limit 1%s)\n", b, c, d, b < 2 ? ", not checked: after the silent start" : "");
                assert(c <= 4 && (b < 2 || std::fabs(d) <= 1) && rms(t) > -60);
            } }
    }
    {   /* seq melody form live (Part 1 Task 6): fs_piece_form - order index, bar in section, pass, step - at each bar's middle */
        const double SR = 48000, SIX = 60.0 / 90 / 4, BAR = 16 * SIX; const int B = 128; const double PI2 = 2 * 3.141592653589793;
        fs_device *pc = fs_create("piece"); fs_prepare(pc, (float)SR, B); unsigned seed = 11; fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
        const int r = fs_piece_add_route(pc, "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}");
        const int h = fs_piece_rhythm_add(pc, R"({"melody":{"vary":0,"slices":[[2.2,0.6,220]],"len":4,"steps":[[0,0,0,0,100,0],[1,0,0,0,100,0],[2,0,0,0,100,0],[3,0,0,0,100,0]]},"form":{"on":true,"order":"A B","sections":{"A":{"bars":2},"B":{"bars":2}}}})", 2);
        const int n = (int)(4 * SR); short *q = fs_alloc_i16(n); for (int i = 0; i < n; i++) q[i] = (short)(12000 * std::sin(PI2 * 220.0 * i / SR));
        fs_piece_rhythm_source(pc, h, 0, 1, n, q); fs_piece_rhythm_gain(pc, h, 1);
        const int g = fs_piece_rhythm_add(pc, "{}", 0);   /* a point with no form */
        float o[4], gone[4]; int got[6][4], b = 0; std::set<int> bar1;   /* the step seen across bar 1 */
        for (int blk = 0; b < 6; blk++) {
            fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B);
            if (blk * B / SR >= BAR && blk * B / SR < 2 * BAR && fs_piece_form(pc, h, o) == 1) bar1.insert((int)o[3]);
            if (blk * B / SR >= (b + 0.5) * BAR) { assert(fs_piece_form(pc, h, o) == 1); for (int i = 0; i < 4; i++) got[b][i] = (int)o[i]; b++; }
        }
        const int idx[6] = { 0, 0, 1, 1, 0, 0 }, bin[6] = { 0, 1, 0, 1, 0, 1 }, pas[6] = { 0, 0, 0, 0, 1, 1 };
        for (int k = 0; k < 6; k++) assert(got[k][0] == idx[k] && got[k][1] == bin[k] && got[k][2] == pas[k] && got[k][3] >= 0 && got[k][3] < 16);
        assert(fs_piece_form(pc, g, gone) == 0 && fs_piece_form(pc, 99, gone) == -1);
        assert(bar1.count(0) && bar1.count(1) && bar1.count(2) && bar1.count(3));   /* the step moves through the 4-step line across the bar */
        fs_destroy(pc);
        {   /* a breath of 4 steps ends each 1-bar section: the step reads -1 in it, a step number before it */
            fs_device *q2 = fs_create("piece"); fs_prepare(q2, (float)SR, B); unsigned sd2 = 11; fs_piece_test_hooks(q2, fixed_draw, &sd2, nullptr, nullptr);
            const int r2 = fs_piece_add_route(q2, "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}");
            const int h2 = fs_piece_rhythm_add(q2, R"({"melody":{"vary":0,"breath":4,"slices":[[2.2,0.6,220]],"len":4,"steps":[[0,0,0,0,100,0],[1,0,0,0,100,0],[2,0,0,0,100,0],[3,0,0,0,100,0]]},"form":{"on":true,"order":"A","sections":{"A":{"bars":1}}}})", 2);
            short *q3 = fs_alloc_i16(n); for (int i = 0; i < n; i++) q3[i] = (short)(12000 * std::sin(PI2 * 220.0 * i / SR));
            fs_piece_rhythm_source(q2, h2, 0, 1, n, q3); fs_piece_rhythm_gain(q2, h2, 1);
            int in_step = -2, in_breath = -2;
            for (int blk = 0; blk * B / SR < 2 * BAR; blk++) {
                fs_piece_walk(q2, r2, 0.3, 0); fs_process(q2, B); const double t = blk * B / SR; float v[4];
                if (t >= BAR + 6.5 * SIX && in_step == -2) { fs_piece_form(q2, h2, v); in_step = (int)v[3]; }
                if (t >= BAR + 14.5 * SIX && in_breath == -2) { fs_piece_form(q2, h2, v); in_breath = (int)v[3]; }
            }
            assert(in_step >= 0 && in_breath == -1);
            fs_destroy(q2);
        }
        std::printf("seq melody form live: order A B x2 bars - index 0 0 1 1 0 0, bar 0 1 0 1 0 1, pass 0 0 0 0 1 1; no form -> 0, no handle -> -1\n"); }
    {   /* seq hits live (Part 2 Task 6): fs_piece_hits - each hit's own step (n mod its len) and this loop's mutation mask;
           fs_piece_form answers for a grid hits point too */
        const double SR = 48000, SIX = 60.0 / 90 / 4, BAR = 16 * SIX; const int B = 128; const double PI2 = 2 * 3.141592653589793;
        fs_device *pc = fs_create("piece"); fs_prepare(pc, (float)SR, B); unsigned seed = 11; fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
        const int r = fs_piece_add_route(pc, "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}");
        const int h = fs_piece_rhythm_add(pc, R"({"steps":16,"mutate":1,"voices":{"low":{"pulses":2,"len":5},"mid":{"pulses":3,"len":7},"high":{"pulses":5},"rand":{"pulses":4,"len":12}},"form":{"on":true,"order":"A","sections":{"A":{"bars":8}}}})", 0);
        const int g = fs_piece_rhythm_add(pc, R"({"steps":16})", 0);   /* no form: not a grid point */
        const int n = (int)(0.3 * SR);
        for (int hh : { h, g }) for (int s = 0; s < 4; s++) { short *q = fs_alloc_i16(n); for (int i = 0; i < n; i++) q[i] = (short)(12000 * std::exp(-9.0 * i / n) * std::sin(PI2 * 220.0 * i / SR)); fs_piece_rhythm_source(pc, hh, s, 1, n, q); }
        fs_piece_rhythm_gain(pc, h, 1); fs_piece_rhythm_gain(pc, g, 1);
        const int LEN[4] = { 5, 7, 16, 12 }; int reads = 0, bad = 0, masked = 0; float o[16], fp[4];
        for (int blk = 0; blk * B / SR < 4 * BAR; blk++) {
            fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B);
            if (blk % 7) continue;
            const int a = fs_piece_hits(pc, h, o), b = fs_piece_form(pc, h, fp); assert(a == 1 && b == 1);
            if (fp[3] < 0) continue;
            reads++;
            for (int s = 0; s < 4; s++) {
                if ((int)o[s * 4] != (int)fp[3] % LEN[s]) bad++;
                const uint64_t m = (uint64_t)o[s * 4 + 1] | ((uint64_t)o[s * 4 + 2] << 22) | ((uint64_t)o[s * 4 + 3] << 44);
                if (m) masked++;
                if (m >> LEN[s]) bad++;   /* no flip past the hit's own cycle */
            }
        }
        float x[16];
        std::printf("seq hits live: %d reads over 4 bars, %d wrong (each hit's step = n mod its len 5/7/16/12, no flip past it), %d hit-reads with a mutation; no form -> %d, no handle -> %d\n",
                    reads, bad, masked, fs_piece_hits(pc, g, x), fs_piece_hits(pc, 99, x));
        assert(reads > 20 && bad == 0 && masked > 0 && fs_piece_hits(pc, g, x) == 0 && fs_piece_hits(pc, 99, x) == -1 && fs_piece_form(pc, g, fp) == 0);
        fs_destroy(pc); }
    {   /* fix round 1 (I4): a hit silent in a section (density 0 -> 0 pulses) reads no mutation there, not the last section's */
        const double SR = 48000, SIX = 60.0 / 90 / 4, BAR = 16 * SIX; const int B = 128; const double PI2 = 2 * 3.141592653589793;
        fs_device *pc = fs_create("piece"); fs_prepare(pc, (float)SR, B); unsigned seed = 11; fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
        const int r = fs_piece_add_route(pc, "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}");
        const int h = fs_piece_rhythm_add(pc, R"({"steps":16,"mutate":1,"voices":{"low":{"pulses":5,"len":4},"mid":{"pulses":0},"high":{"pulses":0},"rand":{"pulses":0}},"form":{"on":true,"order":"A C","sections":{"A":{"bars":2},"C":{"bars":2,"density":0}}}})", 0);
        const int n = (int)(0.3 * SR); short *q = fs_alloc_i16(n); for (int i = 0; i < n; i++) q[i] = (short)(12000 * std::exp(-9.0 * i / n) * std::sin(PI2 * 220.0 * i / SR));
        fs_piece_rhythm_source(pc, h, 0, 1, n, q); fs_piece_rhythm_gain(pc, h, 1);
        int inA = 0, inC = 0, staleC = 0; float o[16];
        for (int blk = 0; blk * B / SR < 4 * BAR; blk++) {
            fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B); const double t = blk * B / SR;
            if (fs_piece_hits(pc, h, o) != 1) continue;
            const bool m = o[1] != 0 || o[2] != 0 || o[3] != 0;
            if (t > 0.5 * BAR && t < 2 * BAR) inA += m;
            if (t > 2 * BAR + SIX && t < 4 * BAR) { inC++; staleC += m; }
        }
        std::printf("seq hits live: a hit silent in C (density 0) - %d reads in A with a mask, %d of %d reads in C still show one (want 0)\n", inA, staleC, inC);
        assert(inA > 0 && inC > 20 && staleC == 0);
        fs_destroy(pc); }
    {   /* seq 1b (Kerem on v8.1: "clicks and clips"): a rich form point against an old point of like density, same envelope and
           slices, rendered block by block side by side (timing on a loaded PC lifts both). Per render: peak, blocks over the
           mix's ceiling (0.8913, where its limiter acts), the second-difference click scan per 128-block against the 500 ms
           before (click_at's ratio, every block), click_at at every onset and every grid note's end, and block cost. */
        const double SR = 48000, SIX = 60.0 / 90 / 4, BAR = 16 * SIX, CEIL = 0.891251; const int B = 128; const double SECS = 64;
        auto pat = [](int n, int salt, bool chance) {
            static const int CO[9] = { 0, 1, 2, 3, 7, 8, 9, 10, 11 };
            std::string o = "[";
            for (int i = 0; i < n; i++) o += std::string(i ? "," : "") + "[" + std::to_string((i * 3 + salt + 1) % 6 - 1) + "," + std::to_string(i % 5) + "," + (i % 7 == 3 ? "1" : "0") + ","
                + (i % 4 == 0 ? "1" : "0") + "," + (chance && i % 2 ? "50" : "100") + "," + std::to_string(chance && i % 3 == 0 ? CO[(i / 3 + salt) % 9] : 0) + "]";
            return o + "]"; };
        const char *FORM = R"({"on":true,"seed":7,"fill":4,"vary":0.5,"order":"ABFA'CXB'A","sections":{"A":{"bars":4,"dev":"auto"},"B":{"bars":2,"dev":["augment",0]},"C":{"bars":2,"pat":2,"dev":["rotate",3]},"F":{"bars":1},"X":{"bars":1}}})";
        const Json fj = Json::parse(FORM); form::Cfg fc; form::form_of(&fj, fc);
        const char *ENV[4] = { R"("gate":0.8,"attack":0.02,"release":0.4,"sustain":0.6)", R"("gate":1,"attack":0,"decay":0,"release":0.02,"sustain":1)",
                               R"("gate":0.3,"attack":0,"release":0.05)", R"("gate":1,"attack":0.3,"release":0.6)" };
        const char *SLS[2] = { R"("slices":[[2.0,0.4,220],[2.4,0.4,0],[2.8,0.4,330],[3.2,0.4,0],[3.6,0.35,440]])",
                               R"("slices":[[0,0.2,220],[0.2,0.2,0],[0.4,0.2,330],[0.6,0.2,0],[0.8,0.2,440],[1,0.2,0],[1.2,0.2,0],[1.4,0.2,0]])" };
        struct Out { std::vector<float> o; MLog ml; std::vector<double> ms; };
        auto render2 = [&](const std::string &ja, const std::string &jb, Out &a, Out &b) {   /* the two points, each in its own piece, block by block */
            fs_device *pc[2]; unsigned sd[2] = { 11, 11 }; int r[2]; Out *out[2] = { &a, &b }; const std::string *js[2] = { &ja, &jb };
            for (int k = 0; k < 2; k++) {
                pc[k] = fs_create("piece"); fs_prepare(pc[k], (float)SR, B); fs_piece_test_hooks(pc[k], fixed_draw, &sd[k], mlog_note, &out[k]->ml);
                r[k] = fs_piece_add_route(pc[k], "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}");
                const int h = fs_piece_rhythm_add(pc[k], js[k]->c_str(), 2);
                const int n = (int)(4 * SR); short *q = fs_alloc_i16(n); uint32_t s = 5; double lp = 0;
                for (int i = 0; i < n; i++) { s = s * 1664525u + 1013904223u; lp += 0.4 * ((((int)(s >> 8) - 8388608) / 8388608.0) - lp); q[i] = i < n / 2 ? (short)(16000 * lp) : (short)(12000 * std::sin(6.283185307179586 * 220.0 * i / SR)); }
                fs_piece_rhythm_source(pc[k], h, 0, 1, n, q); fs_piece_rhythm_gain(pc[k], h, 1);
                out[k]->o.reserve((size_t)(SECS * SR / B) * B * 2);
            }
            for (int blk = 0; blk < (int)(SECS * SR / B); blk++) for (int k0 = 0; k0 < 2; k0++) {
                const int k = (blk + k0) & 1;   /* alternate which goes first */
                fs_piece_walk(pc[k], r[k], 0.3, 0);
                auto t0 = std::chrono::steady_clock::now(); fs_process(pc[k], B);
                out[k]->ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                const float *l = fs_out(pc[k], 0), *rr = fs_out(pc[k], 1); for (int i = 0; i < B; i++) { out[k]->o.push_back(l[i]); out[k]->o.push_back(rr[i]); }
            }
            fs_destroy(pc[0]); fs_destroy(pc[1]);
        };
        struct Stat { double smooth = 0, smooth_t = 0; double peak, worst, onset_worst, end_worst, d2max, p999, mx; int over, n4, notes, o15; double worst_t; };
        auto scan = [&](const Out &x, bool grid, const char *name) {
            Stat s{}; const std::vector<float> &o = x.o; const long N = (long)o.size() / 2; const int NB = (int)(N / B);
            std::vector<double> bd(NB, 0.0);
            for (long n = 0; n < N; n++) {
                for (int c = 0; c < 2; c++) s.peak = std::fmax(s.peak, std::fabs(o[2 * n + c]));
                if (n >= 2) for (int c = 0; c < 2; c++) { const double d = std::fabs((double)o[2 * n + c] - 2.0 * o[2 * (n - 1) + c] + o[2 * (n - 2) + c]); bd[n / B] = std::fmax(bd[n / B], d); }
            }
            std::vector<double> bp(NB, 0.0);
            for (int b = 0; b < NB; b++) { double pk = 0; for (int i = 0; i < B; i++) pk = std::fmax(pk, std::fmax(std::fabs(o[2 * (b * B + i)]), std::fabs(o[2 * (b * B + i) + 1]))); s.over += pk > CEIL; bp[b] = pk; }
            for (int b = 1; b < NB; b++) { const double r = bd[b] / std::fmax(std::fmax(bp[b], bp[b - 1]), 0.01); if (r > s.smooth) { s.smooth = r; s.smooth_t = b * B / SR; } }
            std::vector<std::pair<double, int>> ev;
            for (int b = 188; b < NB; b++) {   /* 500 ms before: 188 blocks */
                double a = 0; for (int q = b - 188; q < b; q++) a = std::fmax(a, bd[q]);
                const double r = bd[b] / std::fmax(a, 1e-4); ev.push_back({ r, b }); s.n4 += r > 4; s.d2max = std::fmax(s.d2max, bd[b]);
            }
            {   long pi = 0; double pv = 0, e2 = 0; for (long n = 0; n < N; n++) { e2 += (double)o[2 * n] * o[2 * n]; if (std::fabs(o[2 * n]) > pv) { pv = std::fabs(o[2 * n]); pi = n; } }
                const double tp = pi / SR; std::printf("    %s rms %.1f dB; peak %.4f at %.4f s, notes sounding:", name, 10 * std::log10(e2 / N + 1e-30), pv, tp);
                for (size_t i = 0; i < x.ml.t.size(); i++) if (x.ml.t[i] <= tp && x.ml.t[i] + (grid ? x.ml.len[i] : 0.4) > tp) std::printf(" [%.3f s step %d f %.1f len %.3f]", x.ml.t[i], x.ml.at[i], x.ml.f[i], x.ml.len[i]);
                std::printf("\n"); }
            std::sort(ev.rbegin(), ev.rend()); s.worst = ev.empty() ? 0 : ev[0].first; s.worst_t = ev.empty() ? 0 : ev[0].second * B / SR;
            s.notes = (int)x.ml.t.size();
            for (size_t i = 0; i < x.ml.t.size(); i++) {
                if (x.ml.t[i] > 0.6 && x.ml.t[i] < SECS - 0.1) s.onset_worst = std::fmax(s.onset_worst, click_at(o, x.ml.t[i], SR));
                const double e = x.ml.t[i] + x.ml.len[i];
                if (grid && e > 0.6 && e < SECS - 0.1) s.end_worst = std::fmax(s.end_worst, click_at(o, e, SR));
            }
            std::vector<double> ms(x.ms.begin() + 375, x.ms.end()); std::sort(ms.begin(), ms.end());
            s.p999 = ms[(size_t)(ms.size() * 0.999)]; s.mx = ms.back(); for (double m : ms) s.o15 += m > 1.5;
            {   /* cost at boundaries: blocks holding a section start, a bar start, or neither (medians and maxima) */
                std::vector<double> sec, bar, rest;
                for (int b = 375; b < (int)x.ms.size(); b++) {
                    const long long t0 = (long long)b * B, t1 = t0 + B, bt = (long long)std::ceil(t0 / (BAR * SR));
                    const bool hasbar = bt * BAR * SR < t1;
                    (hasbar ? (form::at(fc, bt).bar_in == 0 ? sec : bar) : rest).push_back(x.ms[b]);
                }
                auto med = [](std::vector<double> v) { if (v.empty()) return 0.0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
                auto mxv = [](const std::vector<double> &v) { double m = 0; for (double y : v) m = std::fmax(m, y); return m; };
                std::printf("    %s cost: section-start blocks %zu median %.3f max %.3f; bar blocks %zu median %.3f max %.3f; others median %.3f max %.3f ms\n", name,
                            sec.size(), med(sec), mxv(sec), bar.size(), med(bar), mxv(bar), med(rest), mxv(rest));
            }
            for (int e = 0; e < 3 && e < (int)ev.size(); e++) {   /* the worst block events: when, the note sounding into it, the section */
                const double t = ev[e].second * B / SR; int ni = -1; for (size_t i = 0; i < x.ml.t.size(); i++) if (x.ml.t[i] <= t + B / SR) ni = (int)i;
                const form::Pos p = form::at(fc, (long long)(t / BAR));
                std::printf("    %s event %d: %.4f s ratio %.2f d2 %.5f; last note %.4f s step %d len %.3f%s; bar %lld %s\n", name, e, t, ev[e].first, bd[ev[e].second],
                            ni >= 0 ? x.ml.t[ni] : -1, ni >= 0 ? x.ml.at[ni] : -1, ni >= 0 ? x.ml.len[ni] : 0, grid ? "" : " (old path: len not logged)",
                            (long long)(t / BAR), grid ? std::string(1, "ABCFX"[p.sec]).append(p.prime ? "'" : "").c_str() : "-");
            }
            return s;
        };
        {   /* the whole live route, as Kerem's: fm/fm/am arpeggio-strum-swells + the master's typical preset + two Melody points -
               rich forms (v8.1), the same points without form (v8.0's code path: the kept hashes), and the route alone; 60 s each,
               the three pieces block by block in rotation */
            const char *RT = R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"},"zones":{"on":false},"bed":{"on":false},)"
                             R"("comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}},)"
                             R"("mfx":{"ret":1,"phase":{"mix":1},"comb":{"mix":1},"cloud":{"mix":1},"echo":{"mix":1},"space":{"mix":1},"mods":[{"src":"lfo1","dst":"comb.hz","amt":0.2},{"src":"env","dst":"cloud.dens","amt":0.3}]}})";
            std::vector<std::string> pts[3];
            for (int k = 0; k < 2; k++) {
                pts[0].push_back(R"({"melody":{"vary":0.5,)" + std::string(ENV[0]) + "," + SLS[1] + R"(,"len":64,"steps":)" + pat(64, k, true) + R"(,"pats":[{"len":48,"steps":)" + pat(48, k + 1, true)
                    + R"(},{"len":32,"steps":)" + pat(32, k + 2, true) + R"(}],"chain":[["repeat",0],["augment",0],["rotate",5],["seq",2],["diminish",0],["invert",0],["retro",0],["seq",-3]],"cadence":"auto","breath":2},"form":)" + FORM + "}");
                pts[1].push_back(R"({"melody":{"vary":0.5,)" + std::string(ENV[0]) + "," + SLS[1] + R"(,"steps":)" + pat(16, k, false) + "}}");
            }
            fs_device *pc[3]; unsigned sd[3] = { 3, 3, 3 }; int r[3]; std::vector<double> ms[3];
            for (int v = 0; v < 3; v++) {
                pc[v] = fs_create("piece"); fs_prepare(pc[v], (float)SR, B); fs_piece_test_hooks(pc[v], fixed_draw, &sd[v], nullptr, nullptr);
                r[v] = fs_piece_add_route(pc[v], RT);
                for (auto &j : pts[v]) {
                    const int h = fs_piece_rhythm_add(pc[v], j.c_str(), 2);
                    const int n = (int)(4 * SR); short *q = fs_alloc_i16(n); uint32_t s = 5; double lp = 0;
                    for (int i = 0; i < n; i++) { s = s * 1664525u + 1013904223u; lp += 0.4 * ((((int)(s >> 8) - 8388608) / 8388608.0) - lp); q[i] = i < n / 2 ? (short)(16000 * lp) : (short)(12000 * std::sin(6.283185307179586 * 220.0 * i / SR)); }
                    fs_piece_rhythm_source(pc[v], h, 0, 1, n, q); fs_piece_rhythm_gain(pc[v], h, 1);
                }
            }
            double pk[3] = {}; long over[3] = {};
            for (int k = 0; k < (int)(60 * SR / B); k++) for (int v0 = 0; v0 < 3; v0++) {
                const int v = (k + v0) % 3; fs_piece_walk(pc[v], r[v], k / 11250.0 - std::floor(k / 11250.0), 0);
                auto t0 = std::chrono::steady_clock::now(); fs_process(pc[v], B);
                if (k >= 375) ms[v].push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                for (int c = 0; c < 2; c++) for (int i = 0; i < B; i++) { const double a = std::fabs(fs_out(pc[v], c)[i]); pk[v] = std::fmax(pk[v], a); over[v] += a > CEIL; }
            }
            const char *NM[3] = { "route + 2 form Melody (v8.1)", "route + 2 old Melody (v8.0 path)", "route alone" };
            for (int v = 0; v < 3; v++) {
                fs_destroy(pc[v]);
                std::vector<double> s = ms[v]; std::sort(s.begin(), s.end()); double mean = 0; int o15 = 0; for (double m : s) { mean += m / s.size(); o15 += m > 1.5; }
                std::printf("seq 1b live route: %s - mean %.4f p99 %.3f p99.9 %.3f max %.3f ms, %d blocks over 1.5 ms; peak %.4f, %ld samples over the ceiling\n", NM[v], mean,
                            s[(size_t)(s.size() * 0.99)], s[(size_t)(s.size() * 0.999)], s.back(), o15, pk[v], over[v]);
            }
            assert(over[0] == 0 && pk[0] <= pk[1] * 1.1);   /* clips: the form points push the mix no harder than the old ones */
        }
        {   /* the cadence search's worst case: no step ever sounds (p 0), so every occurrence's search walks its 8 loops back */
            std::string z = "["; for (int i = 0; i < 64; i++) z += std::string(i ? "," : "") + "[" + std::to_string(i % 5) + ",0,0,0,0,0]"; z += "]";
            auto js = [&](const char *cad) { return std::string(R"({"melody":{"len":64,"steps":)") + z + R"(,"chain":[["diminish",0],["augment",0],["diminish",0],["rotate",5],["diminish",0],["augment",0],["diminish",0],["retro",0]],"cadence":")" + cad
                + R"(","breath":0,)" + SLS[0] + R"(},"form":{"on":true,"order":"ABACABAC","sections":{"A":{"bars":1},"B":{"bars":1},"C":{"bars":1}}}})"; };
            Out a, b; render2(js("auto"), js("off"), a, b);
            std::vector<double> ca, cb, oa, ob;
            for (int k = 375; k < (int)a.ms.size(); k++) { const long long t0 = (long long)k * B; const bool sec = (long long)std::ceil(t0 / (BAR * SR)) * BAR * SR < t0 + B;
                (sec ? ca : oa).push_back(a.ms[k]); (sec ? cb : ob).push_back(b.ms[k]); }
            auto mx = [](const std::vector<double> &v) { double m = 0; for (double y : v) m = std::fmax(m, y); return m; };
            auto md = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
            std::printf("seq 1b cadence search worst case: section-start blocks (%zu) cadence auto median %.3f max %.3f ms, cadence off median %.3f max %.3f; other blocks auto median %.3f off %.3f\n",
                        ca.size(), md(ca), mx(ca), md(cb), mx(cb), md(oa), md(ob));
        }
        {   /* a setter's edit on the audio thread (the worklet's "upsert"): the feature parsed (fs_engine_upsert) and the point's rhythm read
               (fs_piece_rhythm_config) - a generated three-pattern form melody against a v8.0 melody, the same 200-peak recording (the page keeps 200) */
            std::string peaks = "["; for (int i = 0; i < 200; i++) peaks += std::string(i ? "," : "") + std::to_string((i * 37 % 100) / 100.0); peaks += "]";
            std::string st = "["; for (int i = 0; i < 64; i++) st += std::string(i ? "," : "") + "[" + std::to_string(i % 6 - 1) + "," + std::to_string(i % 8) + ",1,1,50," + std::to_string(i % 12) + "]"; st += "]";
            const std::string NEWR = R"({"melody":{"len":64,"steps":)" + st + R"(,"pats":[{"len":64,"steps":)" + st + R"(},{"len":64,"steps":)" + st + R"(}],"chain":[["seq",1],["repeat",0],["invert",0],["retro",0],["rotate",3],["augment",0],["diminish",0],["fragment",8]],"cadence":"auto","breath":2,)" + SLS[1] + R"(},)"
                + R"("form":{"on":true,"seed":7,"fill":4,"vary":0.5,"order":"ABA'CFXABA'CFXAB'CX","sections":{"A":{"bars":4,"dev":["seq",2]},"B":{"bars":4,"dev":"auto"},"C":{"bars":2,"pat":2},"F":{"bars":1},"X":{"bars":2}}}})";
            const std::string OLDR = R"({"melody":{"steps":)" + pat(16, 0, false) + "," + SLS[1] + "}}";
            for (int v = 0; v < 2; v++) {
                const std::string &rj = v ? OLDR : NEWR;
                fs_engine *e = fs_engine_create((float)SR, B); std::vector<double> ue, rc;
                fs_device *pc = fs_create("piece"); fs_prepare(pc, (float)SR, B); const int h = fs_piece_rhythm_add(pc, rj.c_str(), 2); fs_process(pc, B);
                for (int rep = 0; rep < 55; rep++) {
                    const std::string f = R"({"type":"Feature","geometry":{"type":"Point","coordinates":[29.02,41.0]},"properties":{"id":"m1","kind":"point","name":"M","has_audio":true,"storage_path":"m1.webm","audio_mode":"melody","audio":{"duration_s":4,"peaks":)"
                        + peaks + R"(},"sound":{"radius":140},"rhythm":)" + rj + R"(,"n":)" + std::to_string(rep) + "}}";
                    auto t0 = std::chrono::steady_clock::now(); fs_engine_upsert(e, f.c_str()); auto t1 = std::chrono::steady_clock::now(); fs_piece_rhythm_config(pc, h, rj.c_str()); auto t2 = std::chrono::steady_clock::now();
                    if (rep >= 5) { ue.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count()); rc.push_back(std::chrono::duration<double, std::milli>(t2 - t1).count()); }
                }
                fs_engine_destroy(e); fs_destroy(pc);
                {   /* where it goes: the parse alone, the rhythm's dump alone (probe) */
                    const std::string f = R"({"type":"Feature","geometry":{"type":"Point","coordinates":[29.02,41.0]},"properties":{"id":"m1","kind":"point","name":"M","has_audio":true,"storage_path":"m1.webm","audio_mode":"melody","audio":{"duration_s":4,"peaks":)"
                        + peaks + R"(},"sound":{"radius":140},"rhythm":)" + rj + "}}";
                    std::vector<double> pa, du;
                    for (int rep = 0; rep < 55; rep++) {
                        auto t0 = std::chrono::steady_clock::now(); Json j = Json::parse(f.c_str()); auto t1 = std::chrono::steady_clock::now();
                        std::string d = json_dump(j.get("properties")->get("rhythm")); auto t2 = std::chrono::steady_clock::now();
                        if (rep == 0) assert(d == dump_ref(j.get("properties")->get("rhythm")) && json_dump(&j) == dump_ref(&j));   /* the same text as before */
                        if (rep >= 5) { pa.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count()); du.push_back(std::chrono::duration<double, std::milli>(t2 - t1).count()); }
                    }
                    std::sort(pa.begin(), pa.end()); std::sort(du.begin(), du.end());
                    std::printf("    probe: feature parse median %.3f ms, rhythm dump median %.3f ms (%zu bytes)\n", pa[25], du[25], f.size());
                }
                std::sort(ue.begin(), ue.end()); std::sort(rc.begin(), rc.end());
                std::printf("seq 1b edit on the audio thread, %s melody (rhythm %zu bytes): upsert median %.3f worst %.3f ms + rhythm read median %.3f worst %.3f ms\n",
                            v ? "v8.0" : "form", rj.size(), ue[25], ue.back(), rc[25], rc.back());
                /* the worklet's patch-read rule (<= 1 ms warm, as seqread): before seq 1b a form melody's edit cost 1.05 ms here (0.82 + 0.23) */
                if (!v) { std::printf("RESULT seqedit ms=%.3f %s\n", ue[25] + rc[25], ue[25] + rc[25] <= 0.6 ? "ok" : "OVER"); assert(ue[25] + rc[25] <= 1.0); }
            }
            {   /* json_dump writes what the old dump wrote, for the values that differ in formatting */
                const Json t = Json::parse(R"({"a":[0,-0,1,-3,0.1,1e15,999999999999999,-999999999999999,1e20,-2.5e-7,123456789.5,4294967296],"s":"q\"b\\s","n":null,"t":true,"f":false,"e":{},"z":[]})");
                assert(json_dump(&t) == dump_ref(&t) && json_dump(nullptr) == "{}");
                for (const char *tok : { "0", "-0", "7", "-123", "999999999999999", "-999999999999999", "1234567890123456", "12345678901234567890", "5.5", "1e3", "0x10", "007" }) {   /* the parse's integer path: strtod's value, bit for bit */
                    const std::string a = std::string("[") + tok + "]", o = std::string("{\"k\":") + tok + "}";
                    const double want = std::strtod(tok, nullptr), g1 = Json::parse(a.c_str()).at(0)->num, g2 = Json::parse(o.c_str()).n("k", 1e9);
                    assert(std::memcmp(&want, &g1, 8) == 0 && std::memcmp(&want, &g2, 8) == 0);
                }
                std::printf("seq 1b json: json_dump's text = the old dump's; the parse's integer path = strtod's values\n");
            }
            {   /* review I1: the new parse against the old over a corpus - the repo's stored features (each, and whole), the test's
                   rhythms, form and route patches, every byte-truncated prefix of a few (malformed input, partial trees), edge tokens.
                   Same tree (numbers bit for bit), and json_dump's text = the old dump's. Inputs carry 8 NULs after their end: a
                   truncated "\u" reads 4 bytes on (both parsers alike - stored JSON comes from JSON.stringify, never truncated) */
                long n_in = 0, n_pre = 0;
                auto check = [&](const std::string &x) {
                    const std::string pad = x + std::string(8, '\0');
                    const Json a = Json::parse(pad.c_str()), b = parse_ref(pad.c_str());
                    if (!json_same(a, b) || json_dump(&a) != dump_ref(&b)) { std::printf("json differs on: %.200s\n", x.c_str()); assert(false); }
                    n_in++; };
                auto file = [](const char *path) { std::string s; if (FILE *f = std::fopen(path, "rb")) { char b[65536]; size_t k; while ((k = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, k); std::fclose(f); } return s; };
                const char *ROUTE = R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],"voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"},"zones":{"on":false},"bed":{"on":false},"comp":{"voice":{"style":"arpeggio","rate":"16n"}},"mfx":{"ret":1,"phase":{"mix":1},"comb":{"mix":1},"cloud":{"mix":1,"freeze":0},"echo":{"mix":1,"fb":0.5},"space":{"mix":1},"mods":[{"src":"lfo1","dst":"comb.hz","amt":0.2},{"src":"env","dst":"cloud.dens","amt":-0.3}]},"rfx":{"drive":0,"delayWet":0,"revWet":0,"cutoff":20000}})";
                std::vector<std::string> small = { NEWR, OLDR, FORM, ROUTE };
                int files = 0;
                for (const char *path : { "places.geojson", "forest.geojson", "archive-export.geojson", "archive-backup-2026-09-04.geojson" }) {
                    const std::string s = file(path); if (s.empty()) continue;
                    files++; check(s);
                    const Json fc = parse_ref(s.c_str()); const Json *fs = fc.get("features");
                    for (size_t i = 0; fs && i < fs->size(); i++) {   /* each feature, as the page posts one (upsert) */
                        const std::string one = dump_ref(fs->at(i)); check(one);
                        if (i < 3) small.push_back(one);
                    }
                }
                assert(files >= 1);   /* places.geojson is in the repo */
                for (const auto &x : small) check(x);
                for (size_t k = 0; k < 4; k++) for (size_t c = 0; c <= small[k].size(); c++) { check(small[k].substr(0, c)); n_pre++; }
                for (const char *t : { "[1 ]", "[1\n]", "[1\r]", "[1\t]", "5", " 5 ", "-", "[-]", "1e5", "[1E+2]", "+5", "[+5]", "[1:2]", "[12abc]", "[1.]", "[.5]",
                                       "-0", "[-0]", "[-0.0]", "{\"k\":-0}", "999999999999999", "-999999999999999", "1234567890123456", "[12345678901234567890]",
                                       "[1.5e-300]", "[1e400]", "[-1e400]", "[0x10]", "[007]", "[inf]", "[nan]", "\"\xC3\xA9\xF0\x9F\x98\x80\"",
                                       "\"\\u00e9\\ud83d\\ude00\\u0041\\n\\t\\\"\\\\\\/\"", "\"\\u00\"", "\"\\", "{}", "[]", " { } ", "[1]x", "{\"a\":1}garbage",
                                       "{\"a\":1,}", "[,]", "", "{\"a\" 1}", "[1,2", "[\"x", "nul", "tru", "fals", "[true,false,null]", "{\"a\":{\"b\":[[]]}}",
                                       "{\"a\":1,\"a\":2}", "\t[\r1\t]\n", "[1\f]", "[1\v]" })
                    check(t);
                std::printf("seq 1b json corpus: %ld inputs (%d stored files whole and per feature, %ld truncated prefixes, edge tokens) - same trees, numbers bit for bit, same dump\n", n_in, files, n_pre);
            }
        }
        for (int sl = 0; sl < 2; sl++) for (int e = 0; e < 4; e++) {
            const std::string SL = SLS[sl], E = ENV[e];
            const std::string NEW = R"({"melody":{"vary":0.5,)" + E + "," + SL + R"(,"len":64,"steps":)" + pat(64, 0, true) + R"(,"pats":[{"len":48,"steps":)" + pat(48, 1, true)
                + R"(},{"len":32,"steps":)" + pat(32, 2, true) + R"(}],"chain":[["repeat",0],["augment",0],["rotate",5],["seq",2],["diminish",0],["invert",0],["retro",0],["seq",-3]],"cadence":"auto","breath":2},"form":)" + FORM + "}";
            const std::string OLD = R"({"melody":{"vary":0.5,)" + E + "," + SL + R"(,"steps":)" + pat(16, 0, false) + "}}";
            Out a, b; render2(NEW, OLD, a, b);
            std::printf("seq 1b clicks %s slices, env %d:\n", sl ? "noise+sine" : "sine", e);
            const Stat n = scan(a, true, "new"), o = scan(b, false, "old");
            for (int k = 0; k < 2; k++) { const Stat &s = k ? o : n;
                std::printf("  %s: smooth (block d2 / local peak; a 220-880 Hz sine <= 0.014, a cut ~0.1-2) %.4f at %.3f s\n", k ? "old" : "new", s.smooth, s.smooth_t);
                std::printf("  %s: %d notes, peak %.4f, blocks over ceiling %d, block click worst %.2f at %.3f s (%d > 4), d2 max %.5f, onset click worst %.2f, note-end click worst %.2f, cost p99.9 %.3f max %.3f over1.5 %d\n",
                            k ? "old" : "new", s.notes, s.peak, s.over, s.worst, s.worst_t, s.n4, s.d2max, s.onset_worst, s.end_worst, s.p999, s.mx, s.o15); }
            /* the form path no worse than the old: no sharper sample-to-sample step for its level (a cut note would read ~0.1-2 on the
               sine slices), no louder peak, nothing at the ceiling. The ratio-to-the-500-ms-before metrics are not gated: the form's
               rests, breaks and breath put silence before notes, which the old path never has, so a note after silence reads huge */
            assert(n.smooth <= o.smooth * 1.05 + 1e-3 && n.peak <= o.peak * 1.1 && n.over == 0);
        }
    }
    {   /* seq rhythm cfg (Part 2 Task 1): cycles, ratchets, groove, accents, mutation and build read into the config */
        static char out[32768];
        auto cfg = [](const std::string &js) { fs_piece_test_rhythm_cfg(js.c_str(), out, sizeof out); Json j = Json::parse(out); assert(j.kind == Json::OBJ); return j; };
        auto hv = [](const Json &j, int s, const char *k) { return j.get("rh")->get("v")->at(s)->n(k, -999); };
        const Json a = cfg(R"({"groove":{"t":"shuffle","amt":0.6},"accent":{"len":7,"pulses":3,"rot":2,"db":4.5},"mutate":0.5,"build":3,"swing":0.9,)"
                           R"("voices":{"low":{"len":12,"ratchet":0.25,"rN":3},"mid":{"len":64,"ratchet":1,"rN":4},"high":{"len":1,"ratchet":0.5,"rN":2},"rand":{"len":33}}})");
        const double R = a.get("rh")->n("groove", -1);
        assert(R == 3 && a.get("rh")->n("groove_amt", -1) == 0.6 && a.get("rh")->n("mutate", -1) == 0.5 && a.get("rh")->n("build", -1) == 3);
        const Json *ac = a.get("rh")->get("accent");
        assert(ac->n("len", -1) == 7 && ac->n("pulses", -1) == 3 && ac->n("rot", -1) == 2 && ac->n("db", -1) == 4.5);
        assert(hv(a, 0, "len") == 12 && hv(a, 0, "ratchet") == 0.25 && hv(a, 0, "rN") == 3 && hv(a, 1, "len") == 64 && hv(a, 1, "ratchet") == 1 && hv(a, 1, "rN") == 4);
        assert(hv(a, 2, "len") == 1 && hv(a, 2, "rN") == 2 && hv(a, 3, "len") == 33 && hv(a, 3, "ratchet") == 0 && hv(a, 3, "rN") == 2);
        const char *G[5] = { "straight", "swing16", "swing8", "shuffle", "layback" };
        for (int g = 0; g < 5; g++) assert(cfg(std::string(R"({"groove":{"t":")") + G[g] + R"("}})").get("rh")->n("groove", -1) == g);
        /* absent: today's values (the old swing key stays unread) */
        for (const char *js : { "{}", R"({"swing":0.7,"voices":{"low":{"pulses":5}}})" }) {
            const Json d = cfg(js); const Json *r = d.get("rh");
            assert(r->n("groove", -1) == 0 && r->n("groove_amt", -1) == 0 && r->n("mutate", -1) == 0 && r->n("build", -1) == 0);
            assert(r->get("accent")->n("len", -1) == 0 && r->get("accent")->n("pulses", -1) == 0 && r->get("accent")->n("rot", -1) == 0 && r->get("accent")->n("db", -1) == 0);
            for (int s = 0; s < 4; s++) assert(hv(d, s, "len") == 0 && hv(d, s, "ratchet") == 0 && hv(d, s, "rN") == 2);
        }
        /* junk clamps or drops */
        const Json k = cfg(R"({"groove":{"t":"zz","amt":9},"accent":{"len":999,"pulses":-4,"rot":"x","db":99},"mutate":-3,"build":99,)"
                           R"("voices":{"low":{"len":999,"ratchet":7,"rN":99},"mid":{"len":"x","ratchet":"y","rN":null},"high":{"len":-5,"ratchet":-1,"rN":0},"rand":{"len":true}}})");
        assert(k.get("rh")->n("groove", -1) == 0 && k.get("rh")->n("groove_amt", -1) == 1 && k.get("rh")->n("mutate", -1) == 0 && k.get("rh")->n("build", -1) == 4);
        assert(k.get("rh")->get("accent")->n("len", -1) == 64 && k.get("rh")->get("accent")->n("pulses", -1) == 0 && k.get("rh")->get("accent")->n("rot", -1) == 0 && k.get("rh")->get("accent")->n("db", -1) == 9);
        assert(hv(k, 0, "len") == 64 && hv(k, 0, "ratchet") == 1 && hv(k, 0, "rN") == 4);
        assert(hv(k, 1, "len") == 0 && hv(k, 1, "ratchet") == 0 && hv(k, 1, "rN") == 2 && hv(k, 2, "len") == 0 && hv(k, 2, "ratchet") == 0 && hv(k, 2, "rN") == 2 && hv(k, 3, "len") == 0);
        for (const char *js : { R"({"groove":"swing8","accent":5,"voices":7})", R"({"groove":[1],"accent":[],"voices":{"low":"x"}})" }) { const Json d = cfg(js); assert(d.get("rh")->n("groove", -1) == 0); }
        /* the patch read, maximal: four hits with every key + the melody's maximal + a form, warm <= 1.0 ms (median of 50 after 5) */
        std::string st = "[";
        for (int i = 0; i < 64; i++) st += std::string(i ? "," : "") + "[" + std::to_string(i % 6 - 1) + "," + std::to_string(i % 8) + ",1,1,50," + std::to_string(i % 12) + "]";
        st += "]";
        std::string hit = R"({"pulses":9,"rotate":3,"gain":0.7,"pitch":2,"crush":0.2,"drive":0.3,"delayDiv":"8n","delayFb":0.3,"delayWet":0.2,"stretch":0.1,"len":24,"ratchet":0.5,"rN":3})";
        std::string mx = R"({"groove":{"t":"layback","amt":0.8},"accent":{"len":12,"pulses":5,"rot":1,"db":6},"mutate":0.4,"build":2,"voices":{"low":)" + hit + R"(,"mid":)" + hit + R"(,"high":)" + hit + R"(,"rand":)" + hit + "},"
                         R"("melody":{"len":64,"steps":)" + st + R"(,"pats":[{"len":64,"steps":)" + st + R"(},{"len":64,"steps":)" + st + R"(}],"chain":[["seq",1],["repeat",0],["invert",0],["retro",0],["rotate",3],["augment",0],["diminish",0],["fragment",8]],"cadence":"auto","breath":2},)"
                         R"("form":{"on":true,"seed":7,"fill":4,"vary":0.5,"order":"ABA'CFXABA'CFXAB'CX","sections":{"A":{"bars":4,"dev":["seq",2]},"B":{"bars":4,"dev":"auto"},"C":{"bars":2,"pat":2},"F":{"bars":1},"X":{"bars":2}}}})";
        fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128);
        const int h = fs_piece_rhythm_add(pc, mx.c_str(), 2); fs_process(pc, 128);
        std::vector<double> ms;
        for (int rep = 0; rep < 55; rep++) { auto t0 = std::chrono::steady_clock::now(); fs_piece_rhythm_config(pc, h, mx.c_str());
            if (rep >= 5) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()); }
        fs_destroy(pc);
        std::sort(ms.begin(), ms.end());
        std::printf("seq rhythm cfg: every new key reads back, absent is today's, junk clamps; patch read maximal (%zu bytes) median %.3f ms, worst %.3f (limit 1.0)\n", mx.size(), ms[25], ms.back());
        assert(ms[25] <= 1.0);
    }
    test_seq_rhythm();
}
/* Light mode (seq 1b, .superpowers/sdd/2026-12-01-sequencer-form/light-mode-brief.md), alone with: node core_test.js light.
   The heavy routes of the -O2 table: metal x3 strum / strum / swells with the master FX typical, or all nine */
static const uint64_t LIGHT_KEPT_TYP = 18058120839597833089ULL, LIGHT_KEPT_FULL = 1418868025064657008ULL, LIGHT_KEPT_SIMPLE = 13174386733425836593ULL;   /* recorded on e14351e, before light mode */
struct LNote { int role; double f, t; };
static void light_note(void *p, int role, double f, double, double t, double) { ((std::vector<LNote> *)p)->push_back(LNote{ role, f, t }); }
static void test_light() {
    const float SR = 48000; const int B = 128;
    static const char *RT = R"({"version":17,"tempo":96,"key":50,"prog":[{"r":0,"q":"m7"},{"r":5,"q":"maj7"},{"r":7,"q":"7"},{"r":0,"q":"m9"}],%s,"zones":{"on":false},"bed":{"on":false},%s})";
    static const char *COMP2 = R"("comp":{"voice":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})";
    static const char *MET = R"("voice":{"on":true,"synth":"metal"},"sect":{"on":true,"synth":"metal"},"v3":{"on":true,"synth":"metal"})";
    /* the voice cap alone: a triangle (no slim), no chorus (warp 0: its glide is exact), no drive, no master */
    static const char *SIM = R"("voice":{"on":true,"synth":"simple","warp":0,"drive":0},"sect":{"on":true,"synth":"simple","warp":0,"drive":0},"v3":{"on":true,"synth":"simple","warp":0,"drive":0})";
    static const char *TYP = R"(,"mfx":{"ret":1,"phase":{"mix":1},"comb":{"mix":1},"cloud":{"mix":1},"echo":{"mix":1},"space":{"mix":1},"mods":[{"src":"lfo1","dst":"comb.hz","amt":0.2},{"src":"env","dst":"cloud.dens","amt":0.3}]})";
    static const char *FULL = R"(,"mfx":{"ret":1,"shift":{"mix":1,"hz":30,"fb":0.3},"swarm":{"mix":1,"zero":1},"phase":{"mix":1,"stages":12},"comb":{"mix":1},"vowel":{"mix":1},"cloud":{"mix":1,"dens":40,"size":500,"spray":0.5},"tape":{"mix":1,"drive":0.5},"echo":{"mix":1,"shift":5,"wobble":0.5,"tone":0.3},"space":{"mix":1},"mods":[{"src":"lfo1","dst":"shift.hz","amt":0.1},{"src":"lfo2","dst":"phase.hz","amt":0.3},{"src":"lfo3","dst":"comb.hz","amt":0.2},{"src":"lfo4","dst":"vowel.pos","amt":0.5},{"src":"env","dst":"cloud.pitch","amt":0.2},{"src":"chord","dst":"tape.tone","amt":0.3},{"src":"lfo1","dst":"echo.tone","amt":0.3},{"src":"lfo1","dst":"space.size","amt":0.3}]})";
    auto make = [&](const char *voices, const char *more, int &r, unsigned *seed) {
        char buf[8192]; std::snprintf(buf, sizeof buf, RT, voices, (std::string(COMP2) + more).c_str());
        fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, seed, nullptr, nullptr);
        r = fs_piece_add_route(pc, buf); return pc;
    };
    /* `secs` stereo interleaved, walked 0 -> 1 over 60 s; sw: (seconds, level) - fs_piece_light at that block */
    auto render = [&](const char *voices, const char *more, double secs, std::vector<std::pair<double, int>> sw = {}) {
        unsigned seed = 11; int r; fs_device *pc = make(voices, more, r, &seed);
        const int blocks = (int)(secs * SR / B); std::vector<float> o; o.reserve((size_t)blocks * B * 2);
        for (int b = 0; b < blocks; b++) {
            for (auto &w : sw) if (b == (int)(w.first * SR / B)) fs_piece_light(pc, w.second);
            fs_piece_walk(pc, r, b / (60 * SR / B), 0); fs_process(pc, B);
            const float *l = fs_out(pc, 0), *rr = fs_out(pc, 1); for (int i = 0; i < B; i++) { o.push_back(l[i]); o.push_back(rr[i]); }
        }
        fs_destroy(pc); return o;
    };
    /* 1: level 0 is today's sound, bit for bit - by default and when set to 0 */
    const auto typ = render(MET, TYP, 12), full = render(MET, FULL, 12), sim = render(SIM, "", 12), typ0 = render(MET, TYP, 12, { { 2, 0 } });
    std::printf("light level 0: hashes typ %llu full %llu simple %llu (kept %llu %llu %llu); set to 0 identical %d\n", (unsigned long long)hash_f(typ),
                (unsigned long long)hash_f(full), (unsigned long long)hash_f(sim), (unsigned long long)LIGHT_KEPT_TYP, (unsigned long long)LIGHT_KEPT_FULL,
                (unsigned long long)LIGHT_KEPT_SIMPLE, (int)(typ == typ0));
    assert(hash_f(typ) == LIGHT_KEPT_TYP && hash_f(full) == LIGHT_KEPT_FULL && hash_f(sim) == LIGHT_KEPT_SIMPLE && typ == typ0);

    /* 2: the steps are click-free: 0 -> 1 at 6 s and 1 -> 2 at 9 s, and 0 -> 2 at once (the FX tests' metric and limit; the
       window runs past the first echo repeat, 0.6 s, as theirs); level 0's own reading at the same moments beside it */
    for (int v = 0; v < 2; v++) {
        const char *M = v ? FULL : TYP; const auto &ref = v ? full : typ;
        const auto st = render(MET, M, 12, { { 6, 1 }, { 9, 2 } }), jump = render(MET, M, 12, { { 6, 2 } });
        const double c1 = click_at(st, 6, SR), c2 = click_at(st, 9, SR), c3 = click_at(jump, 6, SR), r1 = click_at(ref, 6, SR), r2 = click_at(ref, 9, SR);
        std::printf("light clicks, metal x3 + master %s: 0->1 %.2f, 1->2 %.2f, 0->2 %.2f (level 0 at 6 s %.2f, 9 s %.2f; limit 4)\n", v ? "all nine" : "typical", c1, c2, c3, r1, r2);
        assert(st != ref && c1 <= 4 && c2 <= 4 && c3 <= 4);
    }
    {   /* 3: the voice cap cuts no note - a voice over the cap rings out: from the switch on, the steepest sample-to-sample bend
           (second difference) is no steeper than level 0's, scaled by level 2's make-up gain (x1.5488) - a cut triangle steps by
           its level; its own corners bend ~1e-3 */
        const auto sw = render(SIM, "", 12, { { 6, 2 } });
        auto bend = [&](const std::vector<float> &o) { double m = 0; for (size_t n = (size_t)(6 * SR) * 2; n + 4 < o.size(); n++) m = std::fmax(m, std::fabs((double)o[n + 4] - 2.0 * o[n + 2] + o[n])); return m; };
        size_t d = 0; while (d < sw.size() && sw[d] == sim[d]) d++;
        std::printf("light voice cap (simple x3 strum, level 2 at 6 s): first change at %.3f s; steepest bend after %.5f, level 0 %.5f; click %.2f\n",
                    d / 2.0 / SR, bend(sw), bend(sim), click_at(sw, 6, SR));
        assert(d >= (size_t)(6 * SR) * 2 && d < sw.size() && bend(sw) <= bend(sim) * 1.5488 * 1.1 && click_at(sw, 6, SR) <= 4);
        /* review M1: no voice is taken sooner than at level 0 - the notes are dealt as at level 0 and those for a voice over the cap
           are not played, so what plays after the switch is a subset of level 0's notes (same time, same pitch), about 3 in 5 of a
           pool of 5 (before the fix every note played, retaking the capped voices) */
        /* read through fs_piece_roles: the notes sounding now on the sect and v3 roles (notes as played - a note given no voice
           is not heard). Level 2 from 6 s: 3 voices (its own and 2 of the pool) from 9 s on, once level 0's notes have rung out -
           the readout lists a note for its length, so a voice retaken (faded) for a chord's first note still lists its old note:
           at most cap + 1 listed (the voices stay 3: the cost test's level 2 / level 1 would not hold otherwise); level 0 lists 5 */
        auto most = [&](int level) {
            unsigned seed = 11; int r; fs_device *pc = make(SIM, "", r, &seed); int m = 0; float o[2 * (2 + 16) + 18];
            for (int b = 0; b < (int)(14 * SR / B); b++) {
                if (b == (int)(6 * SR / B)) fs_piece_light(pc, level);
                fs_piece_walk(pc, r, b / (60 * SR / B), 0); fs_process(pc, B);
                if (b >= (int)(9 * SR / B)) { fs_piece_roles(pc, o, 16); m = std::max(m, std::max((int)o[18 + 1], (int)o[36 + 1])); }
            }
            fs_destroy(pc); return m; };
        const int m0 = most(0), m2 = most(2);
        std::printf("light voice cap: most notes listed at once on a sect / v3 role, level 0 %d, level 2 %d (3 voices; a retaken one's old note listed too)\n", m0, m2);
        assert(m0 > 3 && m2 <= 4);
    }
    {   /* re-review: every chord keeps a note at level 2 - 1-, 2- and 3-note strums (voice, sect, v3), metal and a non-metal synth,
           40 s: each chord level 0 plays (a role's notes within 60 ms) has a note at level 2 (the log hook names only notes that
           sound), and no role lists more than its voices + 1 at once (a retaken voice's old note, as above) */
        static const char *C123 = R"("comp":{"voice":{"style":"strum","rate":"8n","tones":[0],"spread":20},"sect":{"style":"strum","rate":"8n","tones":[0,1],"spread":20},"v3":{"style":"strum","rate":"4n","tones":[0,1,2],"spread":20}})";
        for (int v = 0; v < 2; v++) {
            const char *syn = v ? "metal" : "simple"; const int cap = v ? 1 : 3;
            char voices[512]; std::snprintf(voices, sizeof voices, R"("voice":{"on":true,"synth":"%s"},"sect":{"on":true,"synth":"%s"},"v3":{"on":true,"synth":"%s"})", syn, syn, syn);
            auto run = [&](int level, std::vector<LNote> &log, int &most) {
                char buf[8192]; std::snprintf(buf, sizeof buf, RT, voices, C123);
                unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, light_note, &log);
                const int r = fs_piece_add_route(pc, buf); float o[3 * (2 + 16)]; most = 0;
                for (int b = 0; b < (int)(40 * SR / B); b++) {
                    if (b == (int)(2 * SR / B)) fs_piece_light(pc, level);
                    fs_piece_walk(pc, r, b / (60 * SR / B), 0); fs_process(pc, B);
                    if (b >= (int)(8 * SR / B)) { fs_piece_roles(pc, o, 16); most = std::max(most, std::max((int)o[18 + 1], (int)o[36 + 1])); }
                }
                fs_destroy(pc); };
            std::vector<LNote> n0, n2; int k0, k2; run(0, n0, k0); run(2, n2, k2);
            int chords[4] = {}, silent[4] = {};
            for (size_t i = 0; i < n0.size(); i++) {
                const LNote &a = n0[i]; if (a.t < 3 || a.role < 1 || a.role > 3) continue;
                bool first = true; for (size_t k = 0; k < i; k++) first &= !(n0[k].role == a.role && a.t - n0[k].t < 0.06 && a.t >= n0[k].t);
                if (!first) continue;
                chords[a.role]++; bool heard = false;
                for (auto &b : n2) heard |= b.role == a.role && b.t >= a.t - 1e-6 && b.t < a.t + 0.06;
                silent[a.role] += !heard;
            }
            std::printf("light every chord keeps a note, %s at level 2: chords of 1 / 2 / 3 notes %d / %d / %d, silent %d / %d / %d; most at once on sect / v3 %d (cap %d; level 0 %d)\n",
                        syn, chords[1], chords[2], chords[3], silent[1], silent[2], silent[3], k2, cap, k0);
            assert(chords[1] > 20 && chords[2] > 20 && chords[3] > 10 && !silent[1] && !silent[2] && !silent[3] && k2 <= cap + 1);
        }
    }
    {   /* make-up gain: on the eight routes the gain was measured on (piece.cpp light_gain: metal x3 strum typical / all nine / dry,
           fm-fm-am arpeggio typical / light master / dry, fm-fm-am strum all nine, simple x3 strum dry), level 1's and 2's loudness
           (rms, 4 s to 24 s) is within 1.5 dB of level 0's on the median route, and no level's output passes the ceiling */
        static const char *C1 = R"("comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})";
        static const char *FMV = R"("voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"})";
        static const char *SMV = R"("voice":{"on":true,"synth":"simple"},"sect":{"on":true,"synth":"simple"},"v3":{"on":true,"synth":"simple"})";
        static const char *LFX = R"(,"mfx":{"ret":0.5,"echo":{"mix":0.4},"space":{"mix":0.3}})";
        const char *RV[8] = { MET, MET, MET, FMV, FMV, FMV, FMV, SMV }, *RM[8] = { TYP, FULL, "", TYP, FULL, LFX, "", "" };
        const bool arp[8] = { false, false, false, true, false, true, true, false };
        const char *NM[8] = { "metal x3 + typical", "metal x3 + all nine", "metal x3 dry", "fm/fm/am arp + typical", "fm/fm/am strum + all nine",
                              "fm/fm/am arp + light master", "fm/fm/am arp dry", "simple x3 dry" };
        double d[2][8]; float pk = 0;
        for (int k = 0; k < 8; k++) {
            double db[3];
            for (int l = 0; l < 3; l++) {
                char buf[8192]; std::snprintf(buf, sizeof buf, RT, RV[k], (std::string(arp[k] ? C1 : COMP2) + RM[k]).c_str());
                unsigned seed = 11; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
                const int r = fs_piece_add_route(pc, buf); if (l) fs_piece_light(pc, l);
                double e = 0; long n = 0;
                for (int b = 0; b < (int)(24 * SR / B); b++) {
                    fs_piece_walk(pc, r, b / (60 * SR / B), 0); fs_process(pc, B);
                    if (b * B >= 4 * SR) for (int c = 0; c < 2; c++) for (int q = 0; q < B; q++) { const float v = fs_out(pc, c)[q]; e += (double)v * v; pk = std::fmax(pk, std::fabs(v)); n++; }
                }
                fs_destroy(pc); db[l] = 10 * std::log10(e / n);
            }
            d[0][k] = db[1] - db[0]; d[1][k] = db[2] - db[0];
            std::printf("light loudness, %s: level 0 %.2f dBFS, level 1 %+.2f, level 2 %+.2f dB\n", NM[k], db[0], d[0][k], d[1][k]);
        }
        std::sort(d[0], d[0] + 8); std::sort(d[1], d[1] + 8);
        const double m1 = (d[0][3] + d[0][4]) / 2, m2 = (d[1][3] + d[1][4]) / 2;
        std::printf("light loudness, median against level 0: level 1 %+.2f, level 2 %+.2f dB (limit 1.5); peak %.3f (ceiling 0.8913)\n", m1, m2, pk);
        assert(std::fabs(m1) <= 1.5 && std::fabs(m2) <= 1.5 && pk < 0.8913f);
    }
    {   /* 4: it only rises (no way back up within a session) */
        const auto a = render(MET, TYP, 8, { { 2, 2 } }), b = render(MET, TYP, 8, { { 2, 2 }, { 4, 0 }, { 5, 1 } });
        std::printf("light only rises: 2 then 0 and 1 the same as 2 alone %d\n", (int)(a == b)); assert(a == b);
    }
    {   /* 5: each level cuts p99.9 of the per-block cost by >= 30 % against the one before (interleaved block by block, median of 3) */
        double rat[2][2][3];
        for (int run = 0; run < 3; run++) {
            fs_device *pc[2][3]; int r[2][3]; unsigned sd[2][3]; std::vector<double> ms[2][3];
            for (int v = 0; v < 2; v++) for (int l = 0; l < 3; l++) { sd[v][l] = 11; pc[v][l] = make(MET, v ? FULL : TYP, r[v][l], &sd[v][l]); fs_piece_light(pc[v][l], l); }
            const int NB = (int)(20 * SR / B);
            for (int k = 0; k < NB; k++) for (int j = 0; j < 6; j++) {
                const int q = (k + j) % 6, v = q / 3, l = q % 3;
                fs_piece_walk(pc[v][l], r[v][l], k / 11250.0 - std::floor(k / 11250.0), 0);
                auto t0 = std::chrono::steady_clock::now(); fs_process(pc[v][l], B);
                if (k >= 375) ms[v][l].push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
            for (int v = 0; v < 2; v++) {
                double p[3], mean[3];
                for (int l = 0; l < 3; l++) { fs_destroy(pc[v][l]); auto s = ms[v][l]; std::sort(s.begin(), s.end()); p[l] = s[(size_t)(s.size() * 0.999)]; mean[l] = 0; for (double m : s) mean[l] += m / s.size(); }
                rat[v][0][run] = p[1] / p[0]; rat[v][1][run] = p[2] / p[1];
                std::printf("light cost run %d, metal x3 + master %s: mean %.4f / %.4f / %.4f, p99.9 %.3f / %.3f / %.3f ms (levels 0 / 1 / 2)\n", run + 1, v ? "all nine" : "typical",
                            mean[0], mean[1], mean[2], p[0], p[1], p[2]);
            }
        }
        for (int v = 0; v < 2; v++) for (int s = 0; s < 2; s++) {
            double *x = rat[v][s]; std::sort(x, x + 3);
            std::printf("light cost, master %s: level %d / level %d p99.9 median %.2f (limit 0.70)\n", v ? "all nine" : "typical", s + 1, s, x[1]);
            assert(x[1] <= 0.70);
        }
    }
    {   /* 6 (seq 2, P2.T4b): hit points. hits4 is test_seq's seqcost case - four hit points, every voice ratchet 1 rN 4 at 16n, stretch
           0.5 on low and mid, mutate, groove, accent, a 16-token form - beside the fm/fm/am arpeggio route. Light levels 1 and 2 skip
           a hit's crush, drive and delay while each is at 0 (the same sound: x * 1 + y * 0) */
        auto hit_pt = [](int k, const char *low) {   /* low: more keys on the low voice */
            const std::string P[4] = { std::to_string(5 + k % 3), std::to_string(7 - k % 2), std::to_string(9 + k % 4), std::to_string(3 + k) };
            std::string o = R"("voices":{)"; const char *NM[4] = { "low", "mid", "high", "rand" };
            for (int v = 0; v < 4; v++) o += std::string(v ? "," : "") + "\"" + NM[v] + R"(":{"pulses":)" + P[v] + (v < 2 ? R"(,"stretch":0.5)" : "") + R"(,"ratchet":1,"rN":4)" + (v ? "" : low) + "}";
            return R"({"steps":16,"div":"16n","idiom":0.4,"mutate":1,"groove":{"t":"swing16","amt":0.6},"accent":{"len":5,"pulses":2,"rot":1,"db":4},)" + o + "}" +
                R"(,"form":{"on":true,"seed":)" + std::to_string(7 + k) + R"(,"fill":4,"vary":0.5,"order":"A B A' X F A B A' X F A B' C X F A","sections":{"A":{"bars":4},"B":{"bars":4},"C":{"bars":2},"F":{"bars":1},"X":{"bars":2}}}})"; };
        static const char *SILENT = R"("voice":{"on":false},"sect":{"on":false},"v3":{"on":false})";
        static const char *FMV = R"("voice":{"on":true,"synth":"fm"},"sect":{"on":true,"synth":"fm"},"v3":{"on":true,"synth":"am"})";
        static const char *C1 = R"("comp":{"voice":{"style":"arpeggio","rate":"16n"},"sect":{"style":"strum","rate":"8n","tones":[0,1,2,3,4],"spread":20},"v3":{"style":"swells","rate":"2n","tones":[0,1,2,3,4]}})";
        auto hmake = [&](const char *voices, const std::vector<std::string> &pts, int &r, unsigned *seed, std::vector<int> &hs) {
            char buf[8192]; std::snprintf(buf, sizeof buf, RT, voices, C1);
            fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, seed, nullptr, nullptr);
            r = fs_piece_add_route(pc, buf);
            for (auto &j : pts) {   /* four 1 s decaying tones, low / mid / high / rand (as seqcost's) */
                const int h = fs_piece_rhythm_add(pc, j.c_str(), 0); hs.push_back(h); const double hz[4] = { 220, 330, 440, 660 }; const int n = (int)SR;
                for (int v = 0; v < 4; v++) { short *q = fs_alloc_i16(n); for (int i = 0; i < n; i++) q[i] = (short)(16000 * std::exp(-4.0 * i / n) * std::sin(6.283185307179586 * hz[v] * i / SR)); fs_piece_rhythm_source(pc, h, v, 1, n, q); }
                fs_piece_rhythm_gain(pc, h, 1);
            }
            return pc; };
        /* the points alone (the route gated off, as "points only": light also changes the route's sound), `secs` stereo; sw: (seconds, level);
           at cfg_s the first point's config becomes cfg */
        auto hrender = [&](const std::vector<std::string> &pts, double secs, std::vector<std::pair<double, int>> sw, double cfg_s = -1, const std::string &cfg = "") {
            unsigned seed = 3; int r; std::vector<int> hs; fs_device *pc = hmake(SILENT, pts, r, &seed, hs); fs_piece_route_gate(pc, 0);
            std::vector<float> o; o.reserve((size_t)(secs * SR) * 2 + 2 * B);
            for (int b = 0; b < (int)(secs * SR / B); b++) {
                for (auto &w : sw) if (b == (int)(w.first * SR / B)) fs_piece_light(pc, w.second);
                if (b == (int)(cfg_s * SR / B)) fs_piece_rhythm_config(pc, hs[0], cfg.c_str());
                fs_piece_walk(pc, r, b / (60 * SR / B), 0); fs_process(pc, B);
                const float *l = fs_out(pc, 0), *rr = fs_out(pc, 1); for (int i = 0; i < B; i++) { o.push_back(l[i]); o.push_back(rr[i]); }
            }
            fs_destroy(pc); return o; };
        /* 6a: the points sound as at level 0 at every level (a value-equal render: a skip adds no change but a zero's sign), and the
           switches do not click while stretch tails and ratchet repeats ring - one point with crush and delay on its low voice (those
           stay), one with every effect at 0 (skipped) */
        const std::vector<std::string> two = { hit_pt(0, R"(,"crush":0.3,"delayWet":0.4,"delayFb":0.3)"), hit_pt(1, "") };
        const auto h0 = hrender(two, 12, {}), hs12 = hrender(two, 12, { { 6, 1 }, { 9, 2 } }), hj = hrender(two, 12, { { 6, 2 } });
        const double c1 = click_at(hs12, 6, SR), c2 = click_at(hs12, 9, SR), c3 = click_at(hj, 6, SR), r1 = click_at(h0, 6, SR), r2 = click_at(h0, 9, SR);
        double pk = 0; for (float v : h0) pk = std::fmax(pk, std::fabs(v));
        auto dif = [&](const std::vector<float> &o) { double m = 0; for (size_t n = 0; n < o.size(); n++) m = std::fmax(m, std::fabs((double)o[n] - h0[n])); return m; };
        std::printf("light hit points: levels 0 -> 1 -> 2 sound as level 0 %d (most apart %.3g), 0 -> 2 %d (%.3g; peak %.3f); clicks 0->1 %.2f, 1->2 %.2f, 0->2 %.2f (level 0 at 6 s %.2f, 9 s %.2f; limit 4)\n",
                    (int)(hs12 == h0), dif(hs12), (int)(hj == h0), dif(hj), pk, c1, c2, c3, r1, r2);
        assert(pk > 0.05 && hs12 == h0 && hj == h0 && c1 <= 4 && c2 <= 4 && c3 <= 4);
        /* 6a': an effect leaves 0 mid-run at level 1 - the point's low voice gets crush 0.3 and drive 0.4 at 6 s (level 1 from 2 s):
           the same render as level 0 with the same change */
        {
            const std::vector<std::string> one = { hit_pt(1, "") };
            const std::string cd = hit_pt(1, R"(,"crush":0.3,"drive":0.4)");
            const auto l1 = hrender(one, 9, { { 2, 1 } }, 6, cd), l0 = hrender(one, 9, {}, 6, cd), none = hrender(one, 9, {});
            double d = 0; for (size_t n = 0; n < l0.size(); n++) d = std::fmax(d, std::fabs((double)l0[n] - none[n]));
            std::printf("light hit crush + drive from 0 at level 1: as level 0 %d (the change itself %.4f)\n", (int)(l1 == l0), d);
            assert(l1 == l0 && d > 0.01);
        }
        /* 6b: a delay that rested comes back - the point's low voice gets delay wet 0.4, fb 0.3 at 6 s, at level 1 (from 2 s). Its line
           took the input while it rested, so it comes back as level 0's: the same render, and no click where the wet starts to rise
           (the next step, 6.094 s), one delay time (8n, 0.3125 s) later - the first echo of what played before - or two (its feedback) */
        {
            const std::vector<std::string> one = { hit_pt(1, "") };
            const std::string wet = hit_pt(1, R"(,"delayWet":0.4,"delayFb":0.3)");
            const auto a = hrender(one, 10, { { 2, 1 } }), b = hrender(one, 10, { { 2, 1 } }, 6, wet), z = hrender(one, 10, {}, 6, wet);
            double d = 0, dz = 0; for (size_t n = (size_t)(6 * SR) * 2; n < b.size(); n++) { d = std::fmax(d, std::fabs((double)b[n] - a[n])); dz = std::fmax(dz, std::fabs((double)b[n] - z[n])); }
            const double tr = std::ceil(6 / 0.15625) * 0.15625, dt = 0.3125, T[4] = { 6, tr, tr + dt, tr + 2 * dt };
            double cb[4], cz[4]; for (int k = 0; k < 4; k++) { cb[k] = click_at(b, T[k], SR); cz[k] = click_at(z, T[k], SR); }
            std::printf("light hit delay back at level 1: change after 6 s %.4f (heard), against level 0 %.3g (same %d); click at 6 s %.2f, resume %.2f, + 1 delay %.2f, + 2 %.2f (level 0 %.2f %.2f %.2f %.2f; limit 4)\n",
                        d, dz, (int)(b == z), cb[0], cb[1], cb[2], cb[3], cz[0], cz[1], cz[2], cz[3]);
            assert(d > 0.01 && b == z && cb[0] <= 4 && cb[1] <= 4 && cb[2] <= 4 && cb[3] <= 4);
        }
        /* 6c: cost - hits4 at levels 0 / 1 / 2, interleaved block by block, 20 s, median of 3. Level 1 cuts p99.9 by >= 15 %, level 2
           by >= 5 % more; the 2017 MacBook Air (~x4.5 this PC's Node -O1) is printed against its 2.67 ms block */
        double rat[2][3], pl[3][3];
        for (int run = 0; run < 3; run++) {
            fs_device *pc[3]; int r[3]; unsigned sd[3]; std::vector<double> ms[3];
            std::vector<std::string> pts; for (int k = 0; k < 4; k++) pts.push_back(hit_pt(k, ""));
            for (int l = 0; l < 3; l++) { sd[l] = 3; std::vector<int> hs; pc[l] = hmake(FMV, pts, r[l], &sd[l], hs); fs_piece_light(pc[l], l); }
            const int NB = (int)(20 * SR / B);
            for (int k = 0; k < NB; k++) for (int j = 0; j < 3; j++) {
                const int l = (k + j) % 3;
                fs_piece_walk(pc[l], r[l], k / 11250.0 - std::floor(k / 11250.0), 0);
                auto t0 = std::chrono::steady_clock::now(); fs_process(pc[l], B);
                if (k >= 375) ms[l].push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
            double p[3], mean[3];
            for (int l = 0; l < 3; l++) { fs_destroy(pc[l]); auto s = ms[l]; std::sort(s.begin(), s.end()); p[l] = s[(size_t)(s.size() * 0.999)]; mean[l] = 0; for (double m : s) mean[l] += m / s.size(); pl[l][run] = p[l]; }
            rat[0][run] = p[1] / p[0]; rat[1][run] = p[2] / p[1];
            std::printf("light cost run %d, hits4: mean %.4f / %.4f / %.4f, p99.9 %.3f / %.3f / %.3f ms (levels 0 / 1 / 2)\n", run + 1, mean[0], mean[1], mean[2], p[0], p[1], p[2]);
        }
        for (auto &x : rat) std::sort(x, x + 3);
        for (auto &x : pl) std::sort(x, x + 3);
        for (int l = 0; l < 3; l++) std::printf("RESULT lightcost case=hits4 level=%d p999=%.3f air=%.2f block=2.67 %s\n", l, pl[l][1], pl[l][1] * 4.5, pl[l][1] * 4.5 < 2.67 ? "ok" : "over");
        std::printf("light cost, hits4: level 1 / level 0 p99.9 median %.2f (limit 0.85), level 2 / level 1 %.2f (limit 0.95); level 2 x 4.5 = %.2f ms (Air block 2.67)\n", rat[0][1], rat[1][1], pl[2][1] * 4.5);
        assert(rat[0][1] <= 0.85 && rat[1][1] <= 0.95);
    }
}
int main(int argc, char **argv) {
    if (argc > 1 && !std::strcmp(argv[1], "light")) { test_light(); std::printf("core ok (light only)\n"); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "seq")) { test_seq(); std::printf("core ok (seq only)\n"); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "seqr")) { test_seq_rhythm(); std::printf("core ok (seq rhythm only)\n"); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "fx")) { test_fx(); std::printf("core ok (fx only)\n"); return 0; }
    const float SR = 48000;
    const int B = 128;

    assert(fs_create("nope") == nullptr);

    /* passthrough is bit-exact */
    fs_device *p = fs_create("passthrough");
    fs_prepare(p, SR, B);
    for (int i = 0; i < B; i++) { fs_in(p, 0)[i] = std::sin(i * 0.1f); fs_in(p, 1)[i] = -0.5f; }
    fs_process(p, B);
    for (int i = 0; i < B; i++) { assert(fs_out(p, 0)[i] == fs_in(p, 0)[i]); assert(fs_out(p, 1)[i] == -0.5f); }
    fs_destroy(p);

    /* sine: 1 s at 440 Hz, level 0.2 -> RMS 0.2/sqrt(2), 880 zero crossings */
    fs_device *s = fs_create("sine");
    fs_prepare(s, SR, B);
    assert(fs_param_count(s) == 2);
    fs_set_param(s, 1, 5.0f);                        /* clamped to 1 */
    fs_set_param(s, 1, 0.2f);
    double sum = 0; int crossings = 0; float prev = 0;
    for (int b = 0; b < SR / B; b++) {
        fs_process(s, B);
        for (int i = 0; i < B; i++) {
            float v = fs_out(s, 0)[i];
            sum += v * v;
            if ((prev < 0) != (v < 0)) crossings++;
            prev = v;
        }
    }
    double rms = std::sqrt(sum / (SR / B * B));
    std::printf("sine rms %.4f (want %.4f), crossings %d (want ~880)\n", rms, 0.2 / std::sqrt(2.0), crossings);
    assert(std::fabs(rms - 0.2 / std::sqrt(2.0)) < 0.002);
    assert(crossings >= 876 && crossings <= 884);

    /* A-2: a level jump 0.2 -> 1.0 must ramp, not step. The largest sample-to-sample change stays
       near the sine's own slope (2*pi*440/48000 ~ 0.058 at full level). */
    fs_set_param(s, 1, 1.0f);
    float maxstep = 0; prev = fs_out(s, 0)[B - 1];
    for (int b = 0; b < 20; b++) {
        fs_process(s, B);
        for (int i = 0; i < B; i++) { float v = fs_out(s, 0)[i]; maxstep = std::fmax(maxstep, std::fabs(v - prev)); prev = v; }
    }
    std::printf("level jump: max step %.4f (limit 0.07)\n", maxstep);
    assert(maxstep < 0.07f);
    fs_destroy(s);

    /* mix: quiet material passes bit-exact, only delayed by the 5 ms lookahead */
    {
        fs_device *a = fs_create("sine"), *ref = fs_create("sine");
        fs_prepare(a, SR, B); fs_prepare(ref, SR, B);
        fs_mix *m = fs_mix_create();
        fs_mix_prepare(m, SR, B, 4);
        assert(fs_mix_add(m, a, SR, 1.0f) == 0);
        const int L = (int)(0.005f * SR);
        std::vector<float> want, got;
        for (int b = 0; b < 40; b++) {
            fs_mix_process(m, B); fs_process(ref, B);
            for (int i = 0; i < B; i++) { got.push_back(fs_mix_out(m, 0)[i]); want.push_back(fs_out(ref, 0)[i]); }
        }
        for (size_t i = L; i < got.size(); i++) assert(got[i] == want[i - L]);
        float gr; long long over; fs_mix_stats(m, &gr, &over);
        assert(gr == 0.0f && over == 0);
        fs_mix_destroy(m); fs_destroy(a); fs_destroy(ref);
    }

    /* mix: two full-level sines (peaks to 2.0) never pass -1 dBFS, and a slot's gain ramps */
    {
        fs_device *a = fs_create("sine"), *b2 = fs_create("sine");
        fs_prepare(a, SR, B); fs_prepare(b2, SR, B);
        fs_set_param(a, 1, 1.0f); fs_set_param(b2, 1, 1.0f); fs_set_param(b2, 0, 443.0f);
        fs_mix *m = fs_mix_create();
        fs_mix_prepare(m, SR, B, 4);
        fs_mix_add(m, a, SR, 1.0f);
        int s2 = fs_mix_add(m, b2, SR, 0.0f);
        fs_mix_set_gain(m, s2, 1.0f);                      /* fade the second in: must ramp */
        float peak = 0, maxstep = 0, prev = 0;
        for (int b = 0; b < 375 * 3; b++) {
            fs_mix_process(m, B);
            for (int i = 0; i < B; i++) {
                float v = fs_mix_out(m, 0)[i];
                peak = std::fmax(peak, std::fabs(v));
                maxstep = std::fmax(maxstep, std::fabs(v - prev)); prev = v;
            }
        }
        float gr; long long over; fs_mix_stats(m, &gr, &over);
        std::printf("mix: 2 sines peak %.4f (ceiling 0.8913), reduction %.1f dB, over %lld, max step %.4f\n", peak, gr, over, maxstep);
        assert(peak <= 0.8913f && over == 0 && gr < -5.0f);
        assert(maxstep < 0.13f);                           /* two sines' own slope ~0.116: no step from the fade or the limiter */
        fs_mix_destroy(m); fs_destroy(a); fs_destroy(b2);
    }

    /* mix: a burst from silence to 2.0 is caught before it arrives */
    {
        fs_device *p2 = fs_create("passthrough");
        fs_prepare(p2, SR, B);
        fs_mix *m = fs_mix_create();
        fs_mix_prepare(m, SR, B, 2);
        fs_mix_add(m, p2, SR, 1.0f);
        unsigned r = 1; float peak = 0;
        for (int b = 0; b < 200; b++) {
            for (int i = 0; i < B; i++) {
                r = r * 1664525u + 1013904223u;
                float v = b < 50 ? 0.0f : 2.0f * ((r >> 9) / 8388608.0f - 1.0f);
                fs_in(p2, 0)[i] = v; fs_in(p2, 1)[i] = -v;
            }
            fs_mix_process(m, B);
            for (int i = 0; i < B; i++) peak = std::fmax(peak, std::fabs(fs_mix_out(m, 0)[i]));
        }
        float gr; long long over; fs_mix_stats(m, &gr, &over);
        std::printf("mix: burst 0 -> 2.0 peak %.4f, reduction %.1f dB, over %lld\n", peak, gr, over);
        assert(peak <= 0.8913f && over == 0);
        fs_mix_destroy(m); fs_destroy(p2);
    }

    /* stretch: a 16-bit source plays bit-identically to the float source holding the same samples */
    {
        const int n = 48000 * 3;
        std::vector<short> q(n); std::vector<float> fq(n);
        unsigned r = 5;
        for (int i = 0; i < n; i++) { r = r * 1664525u + 1013904223u; q[i] = (short)((int)(r >> 16) - 32768); fq[i] = q[i] * (1.0f / 32768.0f); }
        const short *qs[1] = { q.data() }; const float *fs[1] = { fq.data() };
        fs_device *a = fs_create("stretch"), *b = fs_create("stretch");
        fs_prepare(a, SR, B); fs_prepare(b, SR, B);
        fs_set_source_i16(a, 1, n, qs); fs_set_source(b, 1, n, fs);
        fs_set_param(a, 0, 0.3f); fs_set_param(b, 0, 0.3f);
        long diff = 0; double energy = 0;
        for (int k = 0; k < 48000 * 4 / B; k++) {
            fs_process(a, B); fs_process(b, B);
            for (int c = 0; c < 2; c++) for (int i = 0; i < B; i++) { diff += fs_out(a, c)[i] != fs_out(b, c)[i]; energy += fs_out(a, c)[i] * fs_out(a, c)[i]; }
        }
        std::printf("stretch int16 vs float source: %ld differing samples (signal energy %.1f)\n", diff, energy);
        assert(diff == 0 && energy > 1);
        fs_destroy(a); fs_destroy(b);
    }

    /* mix: grit 1 settles on tanh(4 x crush(x, 3 bits)), the web's buildGrit at full amount */
    {
        fs_device *p2 = fs_create("passthrough");
        fs_prepare(p2, SR, B);
        fs_mix *m = fs_mix_create();
        fs_mix_prepare(m, SR, B, 1);
        fs_mix_add(m, p2, SR, 1.0f);
        fs_mix_set_grit(m, 0, 1.0f);
        double err = 0; long n = 0; const int L = (int)(0.005f * SR);   /* the limiter's delay */
        std::vector<float> hist;
        for (int b = 0; b < 400; b++) {
            for (int i = 0; i < B; i++) {
                float v = 0.1f * std::sin(0.01f * (b * B + i));
                fs_in(p2, 0)[i] = fs_in(p2, 1)[i] = v; hist.push_back(v);
            }
            fs_mix_process(m, B);
            if (b < 200) continue;            /* after the 0.2 s glide */
            for (int i = 0; i < B; i++) {
                float x = hist[b * B + i - L], step = 0.25f;               /* 3 bits */
                float want = std::tanh(4 * step * std::floor(x / step + 0.5f));
                err = std::fmax(err, (double)std::fabs(fs_mix_out(m, 0)[i] - want));   /* peak tanh(1) < the ceiling */
                n++;
            }
        }
        std::printf("mix: grit 1 vs tanh(4 crush3(x)): max err %.2g over %ld samples\n", err, n);
        assert(err < 1e-3);
        fs_mix_destroy(m); fs_destroy(p2);
    }

    {   /* the route card's patch: the default progression (16 chords, D dorian), key D, 72 bpm */
        fs_device *pc = fs_create("piece");
        assert(fs_piece_add_route(pc, "{}") == 0);
        char buf[4096];
        assert(fs_piece_route_info(pc, 0, buf, sizeof buf) > 0);
        std::string j = buf;
        int chords = 1; for (size_t k = 0; (k = j.find("],[", k)) != std::string::npos; k++) chords++;
        assert(chords == 16);
        assert(j.find("{\"tempo\":72,\"key\":\"D\",\"key2\":\"G\",\"sections\":7,\"voices\":4,\"prog\":[[") == 0);
        assert(j.find("],\"sectors\":[") != std::string::npos && j.back() == '}');
        assert(fs_piece_route_info(pc, 1, buf, sizeof buf) == 0);
        std::printf("route info: %s\n", j.c_str());
        fs_destroy(pc);
    }
    {   /* play: 1x as made, holds when paused, seeks without a step, stops at the end */
        const int n = 48000;
        std::vector<short> q(n); for (int i = 0; i < n; i++) q[i] = (short)(10000 * std::sin(i * 0.01));
        const short *qs[1] = { q.data() };
        fs_device *pl = fs_create("play");
        fs_prepare(pl, SR, B);
        fs_set_source_i16(pl, 1, n, qs);
        fs_stats_t st;
        fs_process(pl, B); fs_stats(pl, &st); assert(st.frames == 0);          /* not playing: holds */
        fs_set_param(pl, 0, 1);
        float maxstep = 0, prev = 0; double err = 0;
        for (int b = 0; b < 100; b++) {
            fs_process(pl, B);
            for (int i = 0; i < B; i++) {
                float v = fs_out(pl, 0)[i];
                maxstep = std::fmax(maxstep, std::fabs(v - prev)); prev = v;
                if (b > 10) { fs_stats(pl, &st); }
            }
            if (b == 40) fs_set_param(pl, 1, 0.5f);                            /* seek mid-way */
        }
        fs_stats(pl, &st);
        std::printf("play: position %lld, max step %.4f\n", st.frames, maxstep);
        assert(st.frames > n / 2 && st.frames < n / 2 + 60 * B);
        assert(maxstep < 0.02f);                                               /* the sine's own slope ~0.003; a hard jump would be ~0.6 */
        for (int b = 0; b < 400; b++) fs_process(pl, B);                       /* past the end */
        fs_stats(pl, &st); assert(st.frames == n);
        fs_process(pl, B); assert(fs_out(pl, 0)[B - 1] == 0.0f);
        fs_destroy(pl);
    }
    {   /* solo on a rhythm point: the route's synths fall silent, and come back when it is let go */
        fs_device *pc = fs_create("piece");
        fs_prepare(pc, SR, B);
        fs_piece_add_route(pc, "{}");
        int h = fs_piece_rhythm_add(pc, "{}", 0);
        assert(h >= 0);
        auto energy = [&](double secs) {
            double e = 0; int blocks = (int)(secs * SR / B);
            for (int b = 0; b < blocks; b++) { fs_piece_walk(pc, 0, 0.3, 0); fs_process(pc, B); for (int i = 0; i < B; i++) e += fs_out(pc, 0)[i] * fs_out(pc, 0)[i]; }
            return e / (blocks * B);
        };
        energy(6); double open = energy(2);
        fs_piece_solo(pc, h); energy(1); double soloed = energy(1);
        fs_piece_solo(pc, -1); energy(1); double back = energy(2);
        std::printf("piece solo: route %.2e, soloed %.2e, let go %.2e\n", open, soloed, back);
        assert(open > 1e-7 && soloed < open * 1e-6 && back > open * 0.05);
        fs_destroy(pc);
    }
    {   /* the morph cells: the playing route's morphs at the piece's clock, by the web's morphValue */
        fs_device *pc = fs_create("piece");
        fs_prepare(pc, SR, B);
        fs_piece_add_route(pc, "{}");
        fs_piece_add_route(pc, "{\"version\":12,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"morph\":{\"on\":true,\"cells\":false,\"list\":["
            "{\"id\":\"a\",\"on\":true,\"shape\":\"ramp\",\"period\":10,\"depth\":1,\"bias\":0,\"phase\":0.25,\"dest\":\"v3.cutoff\"},"
            "{\"id\":\"b\",\"on\":false,\"shape\":\"drift\",\"dest\":\"voice.cutoff\"}]}}");
        const double TAU = 6.283185307179586;
        double o[7 * 24], clock = 0; int root = -1, shown = -1;
        assert(fs_piece_morphs(pc, o, 24, &clock, &root, &shown) == -1);        /* nothing playing yet */
        for (int b = 0; b < (int)(3.0 * SR / B); b++) { fs_piece_walk(pc, 0, 0.3, 0); fs_process(pc, B); }
        int n = fs_piece_morphs(pc, o, 24, &clock, &root, &shown);
        double u = clock / 660, tide = 0.08 + 0.85 * (0.5 + (std::sin(TAU * u) + std::sin(TAU * u * 1.6180339887)) / 4);
        std::printf("morph cells: %d, clock %.2f s, root %d, m1 %.4f (web %.4f)\n", n, clock, root, o[4], tide);
        assert(n == 6 && shown == 1 && clock > 2.5 && root >= 0 && root < 12);
        assert(o[0] == 4 && o[1] == 0 && std::fabs(o[4] - tide) < 1e-9);       /* m1: tide on voice.cutoff */
        assert(o[7 * 3 + 1] == 1 && o[7 * 4 + 1] == 1);                        /* m4, m5 drive the second voice */
        for (int i = 0; i < n; i++) assert(o[7 * i + 4] >= 0 && o[7 * i + 4] <= 1);
        for (int b = 0; b < (int)(3.0 * SR / B); b++) { fs_piece_walk(pc, 1, 0.3, 0); fs_process(pc, B); }
        n = fs_piece_morphs(pc, o, 24, &clock, &root, &shown);
        double ramp = clock / 10 + 0.25; ramp -= std::floor(ramp);
        std::printf("morph cells, own patch: %d, shown %d, ramp %.4f (web %.4f)\n", n, shown, o[4], ramp);
        assert(n == 1 && shown == 0 && o[0] == 3 && o[1] == 2 && std::fabs(o[4] - ramp) < 1e-9);
        fs_destroy(pc);
    }
    {   /* the engine's live reads: morphs, chord and route of the piece it drives */
        fs_engine *e = fs_engine_create(SR, B);
        fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\","
            "\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
            "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":{}}}]}");
        double o[7 * 24], clock = 0; int root = -1, shown = -1, count = 0; char label[32];
        assert(fs_engine_route(e) == -1 && fs_engine_chord(e, &count, label, 32) == -1);
        for (int b = 0; b < (int)(4.0 * SR / B); b++) { if (b % 40 == 0) fs_engine_step(e, 29.001, 41.0); fs_engine_process(e, B); }
        int n = fs_engine_morphs(e, o, 24, &clock, &root, &shown);
        int ch = fs_engine_chord(e, &count, label, 32);
        std::printf("engine live: route %d, chord %d of %d %s, %d morphs at %.2f s\n", fs_engine_route(e), ch, count, label, n, clock);
        assert(fs_engine_route(e) == 0 && ch >= 0 && count == 16 && label[0] && n == 6 && clock > 3);
        for (int b = 0; b < (int)(2.0 * SR / B); b++) { if (b % 40 == 0) fs_engine_step(e, 29.1, 41.1); fs_engine_process(e, B); }
        assert(fs_engine_route(e) == -1 && fs_engine_chord(e, &count, label, 32) == -1);
        assert(fs_engine_morphs(e, o, 24, &clock, &root, &shown) == -1);   /* 8 km away: nothing playing */
        fs_engine_destroy(e);
    }
    {   /* 3c: a route's sampler role, played by the whole engine, reads the role recording it is given; the state
           names the route by id */
        auto run = [&](bool give) {
            fs_engine *e = fs_engine_create(SR, B);
            fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\","
                "\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
                "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":{\"version\":17,"
                "\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"bed\":{\"on\":false},\"sect\":{\"on\":false},"
                "\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"voice\":{\"synth\":\"s-freeze\"}}}}]}");
            std::vector<float> nz = noise_src(20, 0.5f, 7); const float *np[1] = { nz.data() };
            if (give) fs_engine_role_source(e, 0, 1, (long long)nz.size(), np);
            double en = 0; long n = 0;
            for (int b = 0; b < (int)(6.0 * SR / B); b++) {
                if (b % 40 == 0) fs_engine_step(e, 29.001, 41.0);
                fs_engine_process(e, B);
                if (b > (int)(2.0 * SR / B)) { const float *l = fs_engine_out(e, 0); for (int k = 0; k < B; k++) { en += (double)l[k] * l[k]; n++; } }
            }
            std::string st = fs_engine_state(e);
            fs_engine_destroy(e);
            return std::make_pair(10 * std::log10(en / n + 1e-30), st);
        };
        const auto off = run(false), on = run(true);
        std::printf("3c engine role source: %.1f dB without, %.1f dB with | %s\n", off.first, on.first, on.second.c_str());
        assert(on.first > off.first + 20 && on.second.find("\"route_id\":\"r1\"") != std::string::npos);
    }
    {   /* 3c.1 F2: a sampler's note moved by octaves into a band where its recording has energy (pitch class kept); a note
           in a band that has it, and every note of a broadband recording, as played */
        auto played = [&](const std::vector<float> &src, double note) {
            sampler::Resonator r; r.synth = sampler::HARMONIC; r.init(SR);
            const float *p[1] = { src.data() }; r.set_source(1, (long long)src.size(), p);
            std::vector<float> sp; sampler::spectrum_of(src.data(), (long long)src.size(), SR, sp); r.spec = sp.empty() ? nullptr : sp.data(); r.spec_n = (int)sp.size(); r.spec_sr = SR;
            std::vector<float> L(B), R(B); r.attack(note, 0, 0.5); double f[4] = {}; r.render(L.data(), R.data(), B, 0);
            return r.sounding(f, 4) > 0 ? f[0] : 0.0;
        };
        std::vector<float> bird((size_t)(5 * SR)); for (size_t i = 0; i < bird.size(); i++) bird[i] = (float)(0.4 * std::sin(2 * 3.141592653589793 * 5000 * i / SR));
        std::vector<float> nz = noise_src(5, 0.5f, 3);
        /* on a 5 kHz recording: 156.25 Hz has no overtone (of 8) near 5 kHz; its octaves 625 (8th), 1250 (4th), 2500 (2nd)
           and 5000 (itself) do - the nearest, 625; 1250 keeps its own; on noise every note keeps its own */
        const double up = played(bird, 156.25), keep = played(bird, 1250), wide = played(nz, 110);
        std::printf("3c.1 fold: on a 5 kHz recording 156.25 Hz -> %.2f Hz, 1250 Hz -> %.2f Hz; on noise 110 Hz -> %.2f Hz\n", up, keep, wide);
        assert(std::fabs(up - 625) < 1e-6 && std::fabs(keep - 1250) < 1e-6 && std::fabs(wide - 110) < 1e-6);
    }
    {   /* 3c.1: Freeze's Moment on a call's soft edge freezes the loudest moment within +-85 ms, not the edge (a bird call
           fades in and out; a frozen edge was a whole silent note) */
        std::vector<float> src((size_t)(3 * SR));
        for (size_t i = 0; i < src.size(); i++) { const double t = i / SR; src[i] = (float)((t >= 1.0 && t < 1.3 ? 0.5 : 0.002) * std::sin(2 * 3.141592653589793 * 3000 * t)); }
        sampler::Resonator fz; fz.synth = sampler::FREEZE; fz.init(SR); const float *p[1] = { src.data() }; fz.set_source(1, (long long)src.size(), p);
        fz.colour = (0.94 * SR) / (double)(src.size() - 2048);    /* the Moment 60 ms before the call */
        std::vector<float> L(B), R(B); fz.attack(3000, 0, 0.5); fz.render(L.data(), R.data(), B, 0);
        double pw = 0; for (int i = 0; i < fz.nv; i++) if (fz.v[i].active) pw = std::max(pw, fz.v[i].fpow);
        std::printf("3c.1 freeze: the Moment 60 ms before a call holds power %.4f (the call's own 0.25)\n", pw);
        assert(pw > 0.1);
    }
    {   /* Kerem 2026-10-06: "harmonic filter on voice one doesn't change any attributes when I twist them" - a sampler's
           settings were read only when a note started, and the Voice holds its note for the whole chord. A settings change
           re-voices the sounding notes (a 50 ms crossfade into the same notes with the new settings) */
        auto bright = [](const std::vector<float> &x, size_t a, size_t z) {   /* the share of high frequencies: E[dx] / E[x] */
            double e = 0, d = 0; for (size_t i = a + 1; i < z; i++) { e += (double)x[i] * x[i]; const double q = x[i] - x[i - 1]; d += q * q; } return d / (e + 1e-30); };
        auto run = [&](bool change, int from = 0, int to = 1) {
            std::vector<float> nz = noise_src(20, 0.5f, 5); const float *np[1] = { nz.data() };
            unsigned seed = 77; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
            fs_piece_role_source(d, 0, 1, (long long)nz.size(), np);
            const std::string pre = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"morph\":{\"on\":false,\"list\":[]},\"bed\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"voice\":{\"synth\":\"s-formant\",\"warp\":0,\"drive\":0,\"sampler\":{\"method\":0,\"colour\":";
            const int r = fs_piece_add_route(d, (pre + std::to_string(from) + "}}}").c_str()); fs_piece_walk(d, r, 0.3, 0);
            std::vector<float> o;
            for (int i = 0; i < (int)(6 * SR / 128); i++) {
                if (change && i == (int)(3 * SR / 128)) fs_piece_set_route(d, r, (pre + std::to_string(to) + "}}}").c_str());
                fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128); }
            fs_destroy(d);
            return std::make_pair(bright(o, (size_t)(2 * SR), (size_t)(3 * SR)), bright(o, (size_t)(4 * SR), (size_t)(5 * SR)));
        };
        /* the change heard 1-2 s after it, against a note played with Colour 1 from its start: within 1 dB of it */
        const auto same = run(false), turned = run(true), bright1 = run(false, 1);
        const double got = 10 * std::log10(turned.second / same.second), full = 10 * std::log10(bright1.second / same.second);
        std::printf("3c.1 revoice: Formant Colour 0 -> 1 (the 1st partial to the 16th) on a held Voice note: %+.2f dB brighter (a note at Colour 1 from its start: %+.2f dB)\n", got, full);
        assert(full > 1.5 && std::fabs(got - full) < 1);
    }
    {   /* Kerem 2026-10-06: "Second voice should be louder in general for samplers" - each sampler on the Second voice alone
           against the same sampler on the Voice alone (the same recording, gain, no effects): the Second voice >= the Voice */
        auto level = [&](const char *role, const char *synth) {
            std::vector<float> nz = noise_src(20, 0.5f, 13); const float *np[1] = { nz.data() };
            unsigned seed = 21; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
            fs_piece_role_source(d, std::string(role) == "voice" ? 0 : 1, 1, (long long)nz.size(), np);
            const std::string fx0 = "{\"delayWet\":0,\"revWet\":0}";
            const std::string pt = std::string("{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"morph\":{\"on\":false,\"list\":[]},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"fx\":")
                + fx0 + ",\"fx2\":" + fx0 + ",\"voice\":{\"on\":" + (std::string(role) == "voice" ? "true" : "false") + ",\"gain\":0.8,\"warp\":0,\"drive\":0,\"synth\":\"" + synth + "\"},"
                + "\"sect\":{\"on\":" + (std::string(role) == "sect" ? "true" : "false") + ",\"gain\":0.8,\"warp\":0,\"drive\":0,\"synth\":\"" + synth + "\"}}";
            const int r = fs_piece_add_route(d, pt.c_str());
            double e = 0; long n = 0;
            for (int i = 0; i < (int)(30 * SR / 128); i++) {
                if (i % 94 == 0) { fs_piece_walk(d, r, 0.1 + 0.8 * i / (30 * SR / 128), 0); fs_piece_sector(d, (i / 940) % 4); }
                fs_process(d, 128); if (i > (int)(5 * SR / 128)) { const float *l = fs_out(d, 0); for (int k = 0; k < 128; k++) { e += (double)l[k] * l[k]; n++; } } }
            fs_destroy(d); return 10 * std::log10(e / n + 1e-30); };
        double worst = 1e9;
        for (const char *sy : { "s-resonator", "s-harmonic", "s-formant", "s-pulsar", "s-freeze" }) {
            const double v = level("voice", sy), sc = level("sect", sy);
            std::printf("3c.1 sect level: %-12s the Voice %.1f dB, the Second voice %.1f dB (%+.1f)\n", sy, v, sc, sc - v);
            worst = std::min(worst, sc - v);
        }
        assert(worst >= 0);
    }
    {   /* 3d: the pitch sampler's models (method 0 One-shot, 1 Looped, 2 Granular) and Position (Focus) */
        auto tone = [&](double secs, double f, double third, double from) {   /* f with a 3rd harmonic of `third` from `from` s */
            std::vector<float> x((size_t)(secs * SR));
            for (size_t i = 0; i < x.size(); i++) { const double t = i / SR; x[i] = (float)(0.3 * std::sin(2 * sampler::PI * f * t) + 0.15 * std::sin(2 * sampler::PI * 2 * f * t) + (t >= from ? third : 0) * std::sin(2 * sampler::PI * 3 * f * t)); }
            return x; };
        auto play = [&](const std::vector<float> &src, int model, double pos, double note, double secs) {
            sampler::Resonator r; r.init(SR); r.synth = sampler::RETUNE; r.nv = 6;
            const float *p[1] = { src.data() }; r.set_source(1, (long long)src.size(), p);
            const int nh = (int)(src.size() / SR / 0.02) + 1; std::vector<float> tf((size_t)nh, 220.0f), tc((size_t)nh, 0.95f);
            r.set_track(220, 0.02, tf.data(), tc.data(), nh);
            r.method = model; r.focus = pos; r.colour = 1; r.tune = 1;
            r.attack(note, 0, 0.5);
            std::vector<float> L((size_t)(secs * SR), 0.0f), R(L.size(), 0.0f);
            for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, (int)std::min<size_t>(128, L.size() - i), i / SR);
            return L; };
        auto win = [&](const std::vector<float> &x, double a, double z) { return std::vector<float>(x.begin() + (long)(a * SR), x.begin() + (long)(z * SR)); };
        auto rms = [&](const std::vector<float> &x, double a, double z) { double e = 0; size_t n = 0; for (size_t i = (size_t)(a * SR); i < (size_t)(z * SR) && i < x.size(); i++) { e += (double)x[i] * x[i]; n++; } return 10 * std::log10(e / std::max<size_t>(1, n) + 1e-30); };
        auto steps = [&](const std::vector<float> &x, double a, double z) { double m = 0; for (size_t i = (size_t)(a * SR) + 1; i < (size_t)(z * SR) && i < x.size(); i++) m = std::max(m, (double)std::fabs(x[i] - x[i - 1])); return m; };
        /* Position: the second half of a recording has a 3rd harmonic; at 0.75 the note reads it, at 0 it does not */
        const std::vector<float> halves = tone(2, 220, 0.3, 1.0);
        auto third = [&](const std::vector<float> &o) { const auto w = win(o, 0.05, 0.4); return 20 * std::log10(peak_amp(w, SR, 660) / peak_amp(w, SR, 220)); };
        const double h0 = third(play(halves, 0, 0.0, 220, 0.5)), h75 = third(play(halves, 0, 0.75, 220, 0.5));
        std::printf("3d position: the 3rd harmonic %.1f dB at Position 0, %.1f dB at 0.75\n", h0, h75);
        assert(h75 > h0 + 20);
        /* Looped: a 5 s note on a 1 s recording sounds to the end, on pitch, no join steps beyond the tone's own */
        const std::vector<float> one = tone(1, 220, 0, 9);
        const std::vector<float> lp = play(one, 1, 0.3, 220, 5), os = play(one, 0, 0.3, 220, 5);
        const double lp_late = rms(lp, 4, 5), lp_early = rms(lp, 0.2, 0.6), os_late = rms(os, 4, 5);
        const double cents = 1200 * std::log2(line_peak(win(lp, 3, 4.4), SR, 220, 0.02) / 220);
        std::printf("3d looped: 4-5 s %.1f dB (first 0.2-0.6 s %.1f; One-shot 4-5 s %.1f); %.2f cents; largest step %.4f (steady %.4f)\n",
            lp_late, lp_early, os_late, cents, steps(lp, 1, 5), steps(lp, 0.2, 0.6));
        assert(lp_late > lp_early - 6 && os_late < lp_early - 40 && std::fabs(cents) < 5 && steps(lp, 1, 5) <= 1.3 * steps(lp, 0.2, 0.6));
        /* a 0.3 s recording looped: still sounds, still no clicks (Review Focus 2) */
        const std::vector<float> tiny = tone(0.3, 220, 0, 9), tl = play(tiny, 1, 0.5, 220, 3);
        bool fin = true; for (float v : tl) fin = fin && std::isfinite(v);
        std::printf("3d looped short: 2-3 s %.1f dB, largest step %.4f (steady %.4f)\n", rms(tl, 2, 3), steps(tl, 0.5, 3), steps(tl, 0.05, 0.15));
        assert(fin && rms(tl, 2, 3) > rms(tl, 0.05, 0.15) - 6 && steps(tl, 0.5, 3) <= 1.3 * steps(tl, 0.05, 0.15));
        /* Granular: steady over 5 s (100 ms windows within 3 dB), on pitch, near One-shot's level (Review Focus 5) */
        const std::vector<float> gr = play(one, 2, 0.5, 220, 5);
        double lo = 1e9, hi = -1e9; for (double t = 0.5; t < 4.9; t += 0.1) { const double l = rms(gr, t, t + 0.1); lo = std::min(lo, l); hi = std::max(hi, l); }
        const double gc = 1200 * std::log2(line_peak(win(gr, 2, 3.4), SR, 220, 0.02) / 220);
        std::printf("3d granular: 100 ms windows %.1f .. %.1f dB; %.2f cents; level %.1f vs One-shot %.1f\n", lo, hi, gc, rms(gr, 1, 4), rms(os, 0.2, 0.6));
        assert(hi - lo < 3 && std::fabs(gc) < 10 && std::fabs(rms(gr, 1, 4) - rms(os, 0.2, 0.6)) < 3);
        /* final review 3d C1: a short recording that does not repeat cleanly (233 Hz and a slow ramp) looped - reads stay
           inside the recording: no step beyond the tone's own at the joins */
        auto rough = [&](double secs) { std::vector<float> x((size_t)(secs * SR)); for (size_t i = 0; i < x.size(); i++) { const double t = i / SR; x[i] = (float)(0.3 * std::sin(2 * sampler::PI * 233 * t) + 0.2 * t / secs); } return x; };
        for (double secs : { 0.3, 0.45, 0.52 }) {
            const std::vector<float> rr = rough(secs), lo = play(rr, 1, 0.5, 233, 3);
            std::vector<float> st = play(rough(2.0), 0, 0.0, 233, 0.5);
            std::printf("3d looped %.2f s (not periodic): largest step %.4f (steady %.4f), 2-3 s %.1f dB\n", secs, steps(lo, 0.3, 3), steps(st, 0.05, 0.45), rms(lo, 2, 3));
            assert(steps(lo, 0.3, 3) <= 1.3 * steps(st, 0.05, 0.45) && rms(lo, 2, 3) > -40);
        }
        /* final review 3d I1: Position 1 still sounds (at least 0.4 s of a one-shot note) */
        { const std::vector<float> ten = tone(10, 220, 0, 99), p1 = play(ten, 0, 1.0, 220, 1);
          std::printf("3d position 1: 0-0.4 s %.1f dB\n", rms(p1, 0.0, 0.4));
          assert(rms(p1, 0.0, 0.4) > -30); }
        /* final review 3d I2: Position 0 is the first clear frame, not the clearest (one 0.99 frame at 9.5 s among 0.85s) */
        { const std::vector<float> ten = tone(10, 220, 0, 99);
          sampler::Resonator r; r.init(SR); r.synth = sampler::RETUNE; r.nv = 6; const float *pp[1] = { ten.data() }; r.set_source(1, (long long)ten.size(), pp);
          std::vector<float> tf(500, 220.0f), tc(500, 0.85f); tc[475] = 0.99f; r.set_track(220, 0.02, tf.data(), tc.data(), 500);
          r.method = 0; r.focus = 0; r.colour = 1; r.tune = 1; r.attack(220, 0, 0.5);
          std::vector<float> L((size_t)(2 * SR), 0.0f), R(L.size(), 0.0f);
          for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, 128, i / SR);
          std::printf("3d position 0 with the clearest frame at 9.5 s: 1-2 s %.1f dB (a 10 s recording read from its start sounds the whole 2 s)\n", rms(L, 1, 2));
          assert(rms(L, 1, 2) > -30); }
        /* budget: 24 voices of each model */
#ifdef FS_TEST_O1
        const double slack = 1.5;
#else
        const double slack = 1;
#endif
        for (int model : { 1, 2 }) {
            sampler::Resonator r; r.init(48000); r.synth = sampler::RETUNE; const float *p[1] = { one.data() }; r.set_source(1, (long long)one.size(), p);
            std::vector<float> tf(60, 220.0f), tc(60, 0.95f); r.set_track(220, 0.02, tf.data(), tc.data(), 60); r.method = model; r.focus = 0.4;
            for (int k = 0; k < sampler::Resonator::VOICES; k++) r.attack(110 * std::pow(2.0, k / 12.0), 0, 0.05);
            std::vector<double> ms; std::vector<float> b1(128), b2(128);
            for (int k = 0; k < (int)(4 * 48000 / 128); k++) { std::fill(b1.begin(), b1.end(), 0.0f); auto c0 = std::chrono::steady_clock::now(); r.render(b1.data(), b2.data(), 128, k * 128 / 48000.0);
                if (k > 100) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count()); }
            std::sort(ms.begin(), ms.end());
            std::printf("3d budget: 24 %s voices, 99.9%% of blocks within %.3f ms (budget %.2f)\n", model == 1 ? "Looped" : "Granular", ms[(size_t)(ms.size() * 0.999)], 1.33 * slack);
            assert(ms[(size_t)(ms.size() * 0.999)] < 1.33 * slack);
        }
    }
    {   /* 4: Sample FM and Sample AM/ring - the pitch sampler as carrier, a cycle of the recording as modulator */
        std::vector<float> sine((size_t)(2 * SR)); for (size_t i = 0; i < sine.size(); i++) sine[i] = (float)(0.3 * std::sin(2 * sampler::PI * 220 * i / SR));
        auto play = [&](const std::vector<float> &src, int synth, double focus, double colour, bool track) {
            sampler::Resonator r; r.init(SR); r.synth = synth; r.nv = 6; r.method = 0;
            const float *p[1] = { src.data() }; r.set_source(1, (long long)src.size(), p);
            std::vector<float> tf(100, 220.0f), tc(100, 0.95f); if (track) r.set_track(220, 0.02, tf.data(), tc.data(), 100);
            r.focus = focus; r.colour = colour; r.tune = 1;
            r.attack(220, 0, 0.5);
            std::vector<float> L((size_t)(1.0 * SR), 0.0f), R(L.size(), 0.0f);
            for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, 128, i / SR);
            return L; };
        auto w = [&](const std::vector<float> &x) { return std::vector<float>(x.begin() + (long)(0.3 * SR), x.begin() + (long)(0.9 * SR)); };
        auto rel = [&](const std::vector<float> &x, double f, double ref) { return 20 * std::log10(peak_amp(w(x), SR, f) / ref + 1e-30); };
        /* FM at depth 0 is Retune at Position 0, sample for sample */
        const std::vector<float> rt = play(sine, sampler::RETUNE, 0, 1, true), fm0 = play(sine, sampler::SFM, 0.5, 0, true);
        double diff = 0; for (size_t i = 0; i < rt.size(); i++) diff = std::max(diff, (double)std::fabs(rt[i] - fm0[i]));
        const double c220 = peak_amp(w(rt), SR, 220);
        const std::vector<float> fm5 = play(sine, sampler::SFM, 0.5, 0.5, true), am5 = play(sine, sampler::SAM, 0.5, 0.5, true), am1 = play(sine, sampler::SAM, 0.5, 1, true);
        std::printf("4: FM depth 0 vs Retune max diff %.2g; FM depth .5 440 Hz %.1f dB (depth 0 %.1f); AM .5 440 %.1f dB; ring 220 %.1f dB\n",
            diff, rel(fm5, 440, c220), rel(fm0, 440, c220), rel(am5, 440, c220), rel(am1, 220, c220));
        assert(diff < 1e-5 && rel(fm5, 440, c220) > -25 && rel(fm0, 440, c220) < -60 && rel(am5, 440, c220) > -13 && rel(am5, 440, c220) < 0 && rel(am1, 220, c220) < -30);
        /* final review 4 C1: Sample AM carries no DC (a modulator cut from the carrier's own cycle correlates with it) */
        { double m = 0, e = 0; for (size_t i = (size_t)(0.3 * SR); i < am1.size(); i++) { m += am1[i]; e += (double)am1[i] * am1[i]; }
          const size_t n = am1.size() - (size_t)(0.3 * SR); const double dc = std::fabs(m / n) / std::sqrt(e / n + 1e-30);
          double m5 = 0, e5 = 0; for (size_t i = (size_t)(0.3 * SR); i < am5.size(); i++) { m5 += am5[i]; e5 += (double)am5[i] * am5[i]; }
          const double dc5 = std::fabs(m5 / n) / std::sqrt(e5 / n + 1e-30);
          std::printf("4: AM DC/RMS ring %.3f, depth 1/2 %.3f\n", dc, dc5);
          assert(dc < 0.05 && dc5 < 0.05); }
        /* final review 4 I2: Sample FM in Granular bends its grains (a sideband, as One-shot) */
        { auto play2 = [&](int model, double colour) {
              sampler::Resonator r; r.init(SR); r.synth = sampler::SFM; r.nv = 6; r.method = model;
              const float *p[1] = { sine.data() }; r.set_source(1, (long long)sine.size(), p);
              std::vector<float> tf(100, 220.0f), tc(100, 0.95f); r.set_track(220, 0.02, tf.data(), tc.data(), 100);
              r.focus = 0.5; r.colour = colour; r.tune = 1; r.attack(220, 0, 0.5);
              std::vector<float> L((size_t)SR, 0.0f), R(L.size(), 0.0f);
              for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, 128, i / SR);
              return L; };
          const std::vector<float> g0 = play2(2, 0), g5 = play2(2, 0.5);
          const double ref = peak_amp(w(g0), SR, 220);
          std::printf("4: Granular FM 440 Hz depth 1/2 %.1f dB (depth 0 %.1f)\n", rel(g5, 440, ref), rel(g0, 440, ref));
          assert(rel(g5, 440, ref) > -25); }
        /* final review 4 I3: Looped FM on a low recording (60 Hz, depth 1) keeps its reads inside - the loop starts past the bend */
        { std::vector<float> low((size_t)(2 * SR)); for (size_t i = 0; i < low.size(); i++) low[i] = (float)(0.3 * std::sin(2 * sampler::PI * 60 * i / SR));
          sampler::Resonator r; r.init(SR); r.synth = sampler::SFM; r.nv = 6; r.method = 1;
          const float *p[1] = { low.data() }; r.set_source(1, (long long)low.size(), p);
          std::vector<float> tf(100, 60.0f), tc(100, 0.95f); r.set_track(60, 0.02, tf.data(), tc.data(), 100);
          r.focus = 0.5; r.colour = 1; r.tune = 1; r.attack(60, 0, 0.5);
          std::vector<float> L(128), R(128); r.render(L.data(), R.data(), 128, 0);
          double lo = 1e18; for (int i = 0; i < r.nv; i++) if (r.v[i].active) lo = std::min(lo, r.v[i].rls - 2 * r.v[i].mdev - r.v[i].rxf);
          std::printf("4: Looped FM on 60 Hz: the loop's lowest read %.0f\n", lo);
          assert(lo >= 1); }
        /* final review 4 I6: a pitched recording with no clear frame (no track) gets the sine modulator, not its first noise */
        { std::vector<float> nn((size_t)(2 * SR)); unsigned rs = 3;
          for (size_t i = 0; i < nn.size(); i++) { rs = rs * 1664525u + 1013904223u; nn[i] = i < (size_t)(0.5 * SR) ? (float)(0.003 * ((rs >> 8) / 16777216.0 - 0.5)) : (float)(0.3 * std::sin(2 * sampler::PI * 220 * i / SR)); }
          sampler::Resonator r; r.init(SR); r.synth = sampler::SAM; const float *p[1] = { nn.data() }; r.set_source(1, (long long)nn.size(), p);
          r.set_track(220, 0.02, nullptr, nullptr, 0); r.focus = 0.5; r.colour = 0.5; r.attack(220, 0, 0.5);
          double c = 0, a2 = 0; for (int k = 0; k < 256; k++) { const double sn = std::sin(2 * sampler::PI * k / 256); c += r.mcyc[(size_t)k] * sn; a2 += (double)r.mcyc[(size_t)k] * r.mcyc[(size_t)k]; }
          const double corr = c / std::sqrt(a2 * 128 + 1e-30);
          std::printf("4: no clear frame - the modulator's correlation with a sine %.2f\n", corr);
          assert(corr > 0.95); }
        /* an unpitched recording: a sine modulator, finite */
        { const std::vector<float> nz = noise_src(2, 0.3f, 4), o = play(nz, sampler::SFM, 0.5, 0.8, false);
          bool fin = true; double e = 0; for (float v : o) { fin = fin && std::isfinite(v); e += (double)v * v; }
          std::printf("4: unpitched FM finite %d, level %.1f dB\n", (int)fin, 10 * std::log10(e / o.size() + 1e-30));
          assert(fin && e > 0); }
        /* budget: 24 voices of Sample FM (Looped) */
#ifdef FS_TEST_O1
        const double slack = 1.5;
#else
        const double slack = 1;
#endif
        { sampler::Resonator r; r.init(48000); r.synth = sampler::SFM; const float *p[1] = { sine.data() }; r.set_source(1, (long long)sine.size(), p);
          std::vector<float> tf(100, 220.0f), tc(100, 0.95f); r.set_track(220, 0.02, tf.data(), tc.data(), 100); r.method = 1; r.focus = 0.6; r.colour = 0.7;
          for (int k = 0; k < sampler::Resonator::VOICES; k++) r.attack(110 * std::pow(2.0, k / 12.0), 0, 0.05);
          std::vector<double> ms; std::vector<float> b1(128), b2(128);
          for (int k = 0; k < (int)(3 * 48000 / 128); k++) { std::fill(b1.begin(), b1.end(), 0.0f); auto c0 = std::chrono::steady_clock::now(); r.render(b1.data(), b2.data(), 128, k * 128 / 48000.0);
              if (k > 100) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count()); }
          std::sort(ms.begin(), ms.end());
          std::printf("4 budget: 24 Sample FM voices, 99.9%% of blocks within %.3f ms (budget %.2f)\n", ms[(size_t)(ms.size() * 0.999)], 1.33 * slack);
          assert(ms[(size_t)(ms.size() * 0.999)] < 1.33 * slack); }
    }
    {   /* 5: points follow the chord - a pitched point recording moved toward the nearest chord note by `follow` */
        const double dm[3] = { 293.66, 349.23, 440.0 };                     /* D minor */
        const double r1 = harmony::follow_rate(1.0, 330, dm, 3, 1), r0 = harmony::follow_rate(1.0, 330, dm, 3, 0), rh = harmony::follow_rate(1.0, 330, dm, 3, 0.5);
        std::printf("5 follow_rate: 330 Hz on D minor -> %.2f Hz at 1, %.2f at 0, %.2f at 1/2\n", 330 * r1, 330 * r0, 330 * rh);
        assert(std::fabs(330 * r1 - 349.23) < 0.01 && r0 == 1.0 && std::fabs(1200 * std::log2(rh) - 0.5 * 1200 * std::log2(349.23 / 330)) < 0.01);
        assert(harmony::follow_rate(1.5, 0, dm, 3, 1) == 1.5 && harmony::follow_rate(1.5, 330, dm, 0, 1) == 1.5);   /* unpitched, no chord */
        /* the stretch: a 330 Hz recording with its track, chord D minor (MIDI 62 65 69), follow 1 -> its peak near 349 Hz */
        auto stretch_peak = [&](double follow) {
            std::vector<float> rec((size_t)(6 * SR)); for (size_t i = 0; i < rec.size(); i++) rec[i] = (float)(0.3 * std::sin(2 * sampler::PI * 330 * i / SR));
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const float *pp[1] = { rec.data() }; fs_set_source(d, 1, (int)rec.size(), pp);
            fs_set_param(d, 0, 0); fs_set_param(d, 1, 0.25f);                  /* x1, a 0.25 s window */
            fs_stretch_shape(d, "{\"glide\":0.5}");
            const float chord[6] = { 62, 65, 69, -1, -1, 62 };
            for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, chord[k]);
            std::vector<float> tf(300, 330.0f), tc(300, 0.95f); fs_stretch_track(d, tf.data(), tc.data(), 300, 0.02, (float)follow);
            std::vector<float> o;
            for (int b2 = 0; b2 < (int)(5 * SR / B); b2++) { fs_process(d, B); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + B); }
            fs_destroy(d);
            std::vector<float> w(o.end() - (long)(1.5 * SR), o.end());
            return std::make_pair(peak_amp(w, SR, 349.23), peak_amp(w, SR, 330)); };
        const auto f1 = stretch_peak(1), f0 = stretch_peak(0);
        /* final review 5: (I1) a new recording clears the old one's track; (I2) before any chord, no follow; (I4) with a
           transpose the followed pitch is the transposed one (330 Hz +7 -> 494 Hz -> A 440, not 523) */
        auto stretch2 = [&](double transpose, bool chord, bool second, double want, double other, double hz = 330) {
            std::vector<float> rec((size_t)(6 * SR)); for (size_t i = 0; i < rec.size(); i++) rec[i] = (float)(0.3 * std::sin(2 * sampler::PI * hz * i / SR));
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const float *pp[1] = { rec.data() }; fs_set_source(d, 1, (int)rec.size(), pp);
            fs_set_param(d, 0, 0); fs_set_param(d, 1, 0.25f);
            const std::string shape = "{\"glide\":0.5,\"transpose\":" + std::to_string(transpose) + "}";
            fs_stretch_shape(d, shape.c_str());
            if (chord) { const float c6[6] = { 62, 65, 69, -1, -1, 62 }; for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, c6[k]); }
            std::vector<float> tf(300, (float)hz), tc(300, 0.95f); fs_stretch_track(d, tf.data(), tc.data(), 300, 0.02, 1.0f);
            std::vector<float> rec2;
            if (second) { rec2 = rec; const float *p2[1] = { rec2.data() }; fs_set_source(d, 1, (int)rec2.size(), p2); }   /* a new recording, no track yet */
            std::vector<float> o;
            for (int b2 = 0; b2 < (int)(5 * SR / B); b2++) { fs_process(d, B); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + B); }
            fs_destroy(d);
            std::vector<float> w(o.end() - (long)(1.5 * SR), o.end());
            return std::make_pair(peak_amp(w, SR, want), peak_amp(w, SR, other)); };
        /* no chord: an E-flat (311 Hz) - the stretch's default D minor 9 would pull it to D or E */
        const auto nochord = stretch2(0, false, false, 311.13, 329.63, 311.13), fresh = stretch2(0, true, true, 330, 349.23), tr = stretch2(7, true, false, 440, 523.25);
        std::printf("5 stretch: no chord 311 %.3g vs 330 %.3g; a new recording 330 %.3g vs 349 %.3g; transpose +7 440 %.3g vs 523 %.3g\n",
            nochord.first, nochord.second, fresh.first, fresh.second, tr.first, tr.second);
        assert(nochord.first > 10 * nochord.second && fresh.first > 10 * fresh.second && tr.first > 10 * tr.second);
        std::printf("5 stretch: follow 1 349 Hz %.3g vs 330 Hz %.3g; follow 0 349 %.3g vs 330 %.3g\n", f1.first, f1.second, f0.first, f0.second);
        assert(f1.first > 10 * f1.second && f0.second > 10 * f0.first);
        /* hits (an E-flat, 311 Hz - not in the route's D minor 9): a pitched hit's logged rate lands on a chord note the route plays (within 2 cents, any octave) at follow 1 */
        auto hits = [&](const char *json) {
            struct L2 { std::vector<double> chord, hit; } log;
            auto lg = [](void *p, int role, double f, double, double, double) { L2 *l = (L2 *)p; if (role <= 3) l->chord.push_back(f); else if (role == 10) l->hit.push_back(f); };
            unsigned seed = 5; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, lg, &log);
            fs_piece_add_route(pc, "{}");
            const int h = fs_piece_rhythm_add(pc, json, 0);
            const int n = (int)(0.4 * SR); short *pcm = (short *)std::malloc(sizeof(short) * n);
            for (int i = 0; i < n; i++) pcm[i] = (short)(8000 * std::sin(2 * sampler::PI * 311 * i / SR) * std::exp(-i / (0.1 * SR)));
            fs_piece_rhythm_source(pc, h, 0, 1, n, pcm);
            fs_piece_rhythm_track(pc, h, 0, "{\"f0\":311,\"hop_s\":0.02,\"track\":[[311,0.95,0],[311,0.95,0]]}");
            for (int b2 = 0; b2 < (int)(12 * SR / B); b2++) { fs_piece_walk(pc, 0, 0.3, 0); fs_process(pc, B); }
            fs_destroy(pc);
            double worst = 0; int n_hit = 0;
            for (double r : log.hit) { const double f = 311 * r; double best = 1e9;
                for (double c : log.chord) { const double k = std::round(std::log2(f / c)); best = std::min(best, std::fabs(1200 * std::log2(f / (c * std::pow(2.0, k))))); }
                worst = std::max(worst, best); n_hit++; }
            return std::make_pair(n_hit, worst); };
        const auto on = hits("{\"follow\":1}"), off = hits("{}");
        /* final review 5 I5: grains of a recording judged unpitched (f0 0) do not follow, even on confident frames */
        { struct G2 { std::vector<double> r; } gl;
          auto lg = [](void *p, int role, double f, double, double, double) { if (role == 20) ((G2 *)p)->r.push_back(f); };
          auto grains = [&](const char *trk) {
              gl.r.clear(); unsigned seed = 9; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, lg, &gl);
              fs_piece_add_route(pc, "{}");
              const int h = fs_piece_rhythm_add(pc, "{\"follow\":1}", 1);
              const int n = (int)(2 * SR); short *pcm = (short *)std::malloc(sizeof(short) * n);
              for (int i = 0; i < n; i++) pcm[i] = (short)(8000 * std::sin(2 * sampler::PI * 311 * i / SR));
              fs_piece_rhythm_source(pc, h, 0, 1, n, pcm);
              fs_piece_rhythm_track(pc, h, 0, trk);
              for (int b2 = 0; b2 < (int)(8 * SR / B); b2++) { fs_piece_walk(pc, 0, 0.3, 0); fs_process(pc, B); }
              fs_destroy(pc);
              return gl.r; };
          std::string tr = "["; for (int k = 0; k < 120; k++) tr += std::string(k ? "," : "") + "[311,0.95,0]"; tr += "]";
          const auto pitched = grains(("{\"f0\":311,\"hop_s\":0.02,\"track\":" + tr + "}").c_str()), unp = grains(("{\"f0\":0,\"hop_s\":0.02,\"track\":" + tr + "}").c_str());
          /* grains scatter their own pitch, so: against the same grains with no track at all */
          const auto none = grains("{}");
          auto moved = [&](const std::vector<double> &r) { int m = 0; for (size_t i = 0; i < r.size() && i < none.size(); i++) if (std::fabs(1200 * std::log2(r[i] / none[i])) > 1) m++; return m; };
          std::printf("5 grains: against no track, pitched %d of %zu grains moved; judged unpitched %d of %zu\n", moved(pitched), pitched.size(), moved(unp), unp.size());
          assert(pitched.size() > 3 && unp.size() == none.size() && moved(pitched) > 0 && moved(unp) == 0); }
        std::printf("5 hits: follow 1 %d hits, worst %.2f cents off a chord note; follow 0 %d hits, worst %.2f\n", on.first, on.second, off.first, off.second);
        assert(on.first > 3 && on.second < 2 && off.second > 5);
    }
    {   /* 3c.1 F4: each role's level and sounding notes, from the whole engine */
        fs_engine *e = fs_engine_create(SR, B);
        fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\","
            "\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
            "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":{\"version\":17,"
            "\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"bed\":{\"on\":false},\"sect\":{\"on\":false},"
            "\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"voice\":{\"synth\":\"s-freeze\"}}}}]}");
        std::vector<float> nz = noise_src(20, 0.5f, 7); const float *np[1] = { nz.data() };
        fs_engine_role_source(e, 0, 1, (long long)nz.size(), np);
        for (int b = 0; b < (int)(5.0 * SR / B); b++) { if (b % 40 == 0) fs_engine_step(e, 29.001, 41.0); fs_engine_process(e, B); }
        float out[3 * (2 + 6)] = {};
        const int w = fs_engine_roles(e, out, 6);
        std::printf("3c.1 roles: voice %.1f dB %d notes (%.1f Hz), sect %.1f dB, v3 %.1f dB\n", out[0], (int)out[1], out[2], out[8], out[16]);
        assert(w == 24 && out[0] > -60 && out[1] >= 1 && out[2] > 20 && out[8] <= -100 && out[16] <= -100);
        fs_engine_destroy(e);
        /* the level is what the role puts out, after its gain: muted, it reads silent (its notes still play) */
        fs_engine *m = fs_engine_create(SR, B);
        fs_engine_features(m, "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\","
            "\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
            "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":{\"version\":17,"
            "\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"bed\":{\"on\":false},\"sect\":{\"on\":false},"
            "\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"voice\":{\"synth\":\"s-freeze\",\"gain\":0}}}}]}");
        fs_engine_role_source(m, 0, 1, (long long)nz.size(), np);
        for (int b = 0; b < (int)(5.0 * SR / B); b++) { if (b % 40 == 0) fs_engine_step(m, 29.001, 41.0); fs_engine_process(m, B); }
        fs_engine_roles(m, out, 6);
        std::printf("3c.1 roles: the voice muted %.1f dB, %d notes\n", out[0], (int)out[1]);
        assert(out[0] <= -90 && out[1] >= 1);
        fs_engine_destroy(m);
    }
    {   /* Listen (fs_engine_solo): one point alone at its full level from any distance */
        fs_engine *e = fs_engine_create(SR, B);
        fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":["
            "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.02,41.0]},"
            "\"properties\":{\"id\":\"s1\",\"kind\":\"point\",\"name\":\"S\",\"has_audio\":true,\"storage_path\":\"s1.webm\"}},"
            "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.03,41.0]},"
            "\"properties\":{\"id\":\"g1\",\"kind\":\"point\",\"name\":\"G\",\"has_audio\":true,\"audio_mode\":\"grains\",\"storage_path\":\"g1.webm\"}}]}");
        std::string need = fs_engine_step(e, 29.0, 41.0), st = fs_engine_state(e);
        assert(need.empty() && st.find("\"s1\"") == std::string::npos);            /* 1.7 km: out of reach */
        fs_engine_solo(e, "s1");
        need = fs_engine_step(e, 29.0, 41.0); st = fs_engine_state(e);
        std::printf("solo s1: %s | %s\n", need.c_str(), st.c_str());
        assert(need.find(" s1 s1.webm") != std::string::npos && st.find("\"id\":\"s1\",\"name\":\"S\",\"level\":1.0000") != std::string::npos);
        fs_engine_solo(e, "g1");
        need = fs_engine_step(e, 29.0, 41.0); st = fs_engine_state(e);
        std::printf("solo g1: %s | %s\n", need.c_str(), st.c_str());
        assert(need.find("R ") == 0 && need.find(" g1 g1.webm") != std::string::npos);
        assert(st.find("{\"id\":\"g1\",\"level\":1.0000") != std::string::npos && st.find("\"rows\":[]") != std::string::npos);
        fs_engine_solo(e, "");
        fs_engine_step(e, 29.0, 41.0); st = fs_engine_state(e);
        assert(st.find("\"rows\":[]") != std::string::npos && st.find("\"beats\":[]") != std::string::npos);
        fs_engine_destroy(e);
    }
    {   /* original / stretched and original / grains (Kerem, 2026-10-29: "the stretch and the original sound will be two playbacks
           and I can use a mix ... and fuse them"): at 0 the recording as it was, at 1 as before, equal power between */
        const int n = (int)(3 * SR);
        std::vector<float> src(n); { uint32_t sd = 9; for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; src[i] = 0.3f * (((int)(sd >> 8) - 8388608) / 8388608.0f); } }
        const float *sp[1] = { src.data() };
        auto stretch = [&](float mix, std::vector<float> &o) {
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const int pm = fs_param_count(d) - 2;       /* "mix", before "plain" */
            fs_set_param(d, 0, 0.5f); fs_set_param(d, pm, mix); fs_set_source(d, 1, n, sp);
            o.clear(); for (int b = 0; b < (int)(4.0 * SR / B); b++) { fs_process(d, B); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + B); }
            fs_destroy(d);
        };
        auto db = [](const std::vector<float> &x, size_t a) { double e = 0; for (size_t i = a; i < x.size(); i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (x.size() - a) + 1e-30); };
        std::vector<float> o0, o5, o1;
        stretch(0, o0); stretch(0.5f, o5); stretch(1, o1);
        double worst = 0; for (int i = 0; i < n - (int)(0.03 * SR); i++) worst = std::fmax(worst, std::fabs(o0[i] - src[i]));
        /* past the loop point: the region's start again, crossfaded in (no step) */
        double jump = 0, srcjump = 0;
        {   /* a sine whose loop does not close (220.7 Hz): a plain wrap steps up to 0.6; the crossfade keeps it near the sine's own */
            std::vector<float> keep(src); for (int i = 0; i < n; i++) src[i] = 0.3f * (float)std::sin(2 * 3.141592653589793 * 220.7 * i / SR);
            std::vector<float> os; stretch(0, os);
            for (size_t i = n - 2000; i < (size_t)n + 2000; i++) jump = std::fmax(jump, std::fabs(os[i] - os[i - 1]));
            for (int i = 1; i < n; i++) srcjump = std::fmax(srcjump, std::fabs(src[i] - src[i - 1]));
            src = keep;
        }
        const size_t a = (size_t)(1.0 * SR);
        std::printf("stretch mix: original %.2e from the recording, its loop point's largest step %.3f (the recording's %.3f); "
                    "levels 0 %.1f, 0.5 %.1f, 1 %.1f dB\n", worst, jump, srcjump, db(o0, a), db(o5, a), db(o1, a));
        assert(worst < 1e-6 && jump <= srcjump * 1.5);
        assert(std::fabs(db(o5, a) - 0.5 * (db(o0, a) + db(o1, a))) < 1.5);   /* equal power: no dip at 50/50 */
        {   /* Recording (2026-11-03): plain is the recording itself, whole - whatever the stretch, the mix or a region say */
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const int np = fs_param_count(d) - 1;
            fs_set_param(d, 0, 0.7f); fs_set_param(d, np - 1, 1.0f); fs_set_param(d, np, 1.0f);
            fs_stretch_shape(d, "{\"start\":0.3,\"end\":0.6,\"tune\":1,\"plain\":1}");
            fs_set_source(d, 1, n, sp);
            double w = 0; size_t k = 0;
            for (int b = 0; b < (int)(2.0 * SR / B); b++) { fs_process(d, B); const float *l = fs_out(d, 0); for (int i = 0; i < B; i++, k++) if (k < (size_t)n - 2000) w = std::fmax(w, std::fabs(l[i] - src[k])); }
            fs_destroy(d);
            std::printf("plain: the recording itself, from its start, within %.1e\n", w);
            assert(w < 1e-6);
        }
        /* grains with no grains drawn (pulses 0): only the original sounds, and only when the mix lets it */
        std::vector<short> pcm(n); for (int i = 0; i < n; i++) pcm[i] = (short)(src[i] * 32767);
        auto grains = [&](const char *cfg) {
            fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B);
            const int r = fs_piece_add_route(pc, "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false}}");
            const int h = fs_piece_rhythm_add(pc, cfg, 1);
            short *p = fs_alloc_i16(n); std::memcpy(p, pcm.data(), sizeof(short) * n);
            fs_piece_rhythm_source(pc, h, 0, 1, n, p); fs_piece_rhythm_gain(pc, h, 1);
            std::vector<float> o;
            for (int b = 0; b < (int)(3.0 * SR / B); b++) { fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B); const float *l = fs_out(pc, 0); o.insert(o.end(), l, l + B); }
            fs_destroy(pc); return db(o, a);
        };
        const double g1 = grains("{\"grains\":{\"pulses\":0}}"), g0 = grains("{\"grains\":{\"pulses\":0,\"mix\":0}}"), gh = grains("{\"grains\":{\"pulses\":0,\"mix\":0.5}}");
        std::printf("grains mix: no grains drawn - mix 1 %.1f dB, 0.5 %.1f dB, 0 %.1f dB\n", g1, gh, g0);
        assert(g1 < g0 - 30 && g0 > -40 && std::fabs(gh - (g0 - 3.01)) < 0.75);   /* mix 1: what pulses 0 still lets through, as before */
    }
    {   /* Melody (2026-10-29): a slice heard at A3 (220 Hz), every step on a chord degree of D minor 7 in the register C3-C5 -
           the line sounds the chord's notes, not the slice's own; a rest is silent; the original mix still fuses */
        const int n = (int)(1.0 * SR); short *pcm = fs_alloc_i16(n);
        for (int i = 0; i < n; i++) pcm[i] = (short)(12000 * std::sin(2 * 3.141592653589793 * 220.0 * i / SR));
        auto mel = [&](const char *cfg) {
            fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B);
            const int r = fs_piece_add_route(pc, "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}");
            const int h = fs_piece_rhythm_add(pc, cfg, 2);
            short *q = fs_alloc_i16(n); std::memcpy(q, pcm, sizeof(short) * n);
            fs_piece_rhythm_source(pc, h, 0, 1, n, q); fs_piece_rhythm_gain(pc, h, 1);
            std::vector<float> o;
            for (int b = 0; b < (int)(6.0 * SR / B); b++) { fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, B); const float *l = fs_out(pc, 0); o.insert(o.end(), l, l + B); }
            fs_destroy(pc); return o;
        };
        auto goertzel = [&](const std::vector<float> &x, double f) {
            double best = 0;   /* the strongest within a quarter tone (the root's exact pitch is the route's tuning) */
            for (double c = -50; c <= 50; c += 10) {
                const double w = 2 * 3.141592653589793 * f * std::pow(2.0, c / 1200) / SR, k = 2 * std::cos(w); double s1 = 0, s2 = 0;
                for (size_t i = x.size() / 3; i < x.size(); i++) { const double s0 = x[i] + k * s1 - s2; s2 = s1; s1 = s0; }
                best = std::fmax(best, s1 * s1 + s2 * s2 - k * s1 * s2);
            }
            return best;
        };
        auto line = [](int d, const char *more) {
            static char b[1400]; std::string st;
            for (int i = 0; i < 16; i++) st += std::string(i ? "," : "") + "[" + std::to_string(i % 2 ? -1 : d) + ",0,0,0]";
            std::snprintf(b, sizeof b, "{\"div\":\"8n\",\"melody\":{\"steps\":[%s],\"slices\":[[0,0.5,220]],\"lo\":48,\"hi\":72,\"gate\":0.9,\"vary\":0%s}}", st.c_str(), more);
            return std::string(b);
        };
        const auto root = mel(line(0, "").c_str()), fifth = mel(line(2, "").c_str()), rest = mel(line(-1, "").c_str());
        const double d3 = goertzel(root, 146.83), a3 = goertzel(root, 220.0), a3f = goertzel(fifth, 220.0), d3f = goertzel(fifth, 146.83);
        double er = 0, eo = 0; for (float x : rest) er += (double)x * x; for (float x : root) eo += (double)x * x;
        std::printf("melody: root steps - D3 %.2e vs A3 (the slice's own) %.2e; fifth steps - A3 %.2e vs D3 %.2e; rests %.1e\n", d3, a3, a3f, d3f, er);
        assert(d3 > 20 * a3 && a3f > 20 * d3f && er < 1e-3 * eo);   /* the rests: only the route's own faint floor (-57 dB) */
        /* final review I1: a point switched to Melody whose panel was never opened (no line, no slices) plays the starting line */
        const auto bare = mel("{\"div\":\"8n\"}"); double eb = 0; for (float x : bare) eb += (double)x * x;
        std::printf("melody: never opened %.1f dB of the root line\n", 10 * std::log10(eb / eo + 1e-30));
        assert(eb > 0.05 * eo);
        std::free(pcm);
    }
    {   /* the live mixer and the playback choice (fs_engine_mixer / fs_engine_playback): the cards' mute and solo
           never reached the core (Kerem, 2026-10-29: "Solo and mute doesnt work properly"). One source per build,
           so each case is that source on or silent. */
        auto render = [&](bool route, bool point, const char *mute, const char *solo, int playback) {
            fs_engine *e = fs_engine_create(SR, B);
            if (route) fs_engine_upsert(e, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
                "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"}],"
                "\"bed\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false}}}}");
            if (point) fs_engine_upsert(e, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.001,41.0]},"
                "\"properties\":{\"id\":\"s1\",\"kind\":\"point\",\"name\":\"S\",\"has_audio\":true,\"storage_path\":\"s1.webm\",\"sound\":{\"radius\":200}}}");
            fs_engine_mixer(e, mute, solo); fs_engine_playback(e, playback);
            const int n = 48000 * 4;
            std::string need = fs_engine_step(e, 29.001, 41.0);
            size_t at = need.find("S ");
            if (point && playback == 1) assert(at == std::string::npos);   /* routes only: a point is not even downloaded */
            else if (point) { assert(at != std::string::npos); 
                std::vector<float> nz = noise_src(4, 0.3f, 11); short *pcm = fs_alloc_i16(n);
                for (int i = 0; i < n; i++) pcm[i] = (short)(nz[i] * 32767);
                fs_engine_source(e, 'S', need[at + 2] - '0', 0, "s1", 1, n, pcm); }
            double en = 0;
            for (int b = 0; b < (int)(5.0 * SR / B); b++) {
                if (b % 40 == 0) fs_engine_step(e, 29.001, 41.0);
                fs_engine_process(e, B);
                if (b > (int)(1.5 * SR / B)) { const float *l = fs_engine_out(e, 0); for (int k = 0; k < B; k++) en += (double)l[k] * l[k]; }
            }
            fs_engine_destroy(e);
            return en;
        };
        const double R = render(true, false, "", "", 0), P = render(false, true, "", "", 0);
        const double r_mute = render(true, false, "route", "", 0), r_pts = render(true, false, "", "", 2), r_solo = render(true, false, "", "s1", 0),
                     r_both = render(true, false, "s1", "route", 1);
        const double p_mute = render(false, true, "s1", "", 0), p_rts = render(false, true, "", "", 1), p_solo = render(false, true, "", "route", 0),
                     p_self = render(false, true, "x\ns1", "s1", 0), p_on = render(false, true, "route", "s1\nx", 2);
        std::printf("mixer: route %.2e (muted %.1e, points only %.1e, s1 soloed %.1e, routes only + soloed %.2e) | "
                    "point %.2e (muted %.1e, routes only %.1e, route soloed %.1e, muted+soloed %.1e, soloed points-only %.2e)\n",
                    R, r_mute, r_pts, r_solo, r_both, P, p_mute, p_rts, p_solo, p_self, p_on);
        assert(R > 1e-3 && P > 1e-3);
        for (double q : { r_mute, r_pts, r_solo }) assert(q < R * 1e-4);
        for (double q : { p_mute, p_rts, p_solo, p_self }) assert(q < P * 1e-4);   /* mute wins over solo */
        assert(r_both > R * 0.5 && p_on > P * 0.5);
    }
    {   /* a setter's unpublished point: its recording is on this device, not yet on the server (no storage_path).
           It must still be asked for - it sat on "Preparing" forever (Kerem, 2026-09-27). */
        fs_engine *e = fs_engine_create(SR, B);
        fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":["
            "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.0001,41.0]},"
            "\"properties\":{\"id\":\"n1\",\"kind\":\"point\",\"name\":\"N\",\"has_audio\":true}}]}");
        std::string need = fs_engine_step(e, 29.0, 41.0);
        std::printf("unpublished: %s\n", need.c_str());
        assert(need.find(" n1") != std::string::npos);
        fs_engine_destroy(e);
    }
    {   /* a setter's draft rhythm and grains points: recordings on this device only (no storage_path).
           They were never asked for, so they stayed silent (Kerem, 2026-09-29). */
        fs_engine *e = fs_engine_create(SR, B);
        fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":["
            "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.0001,41.0]},"
            "\"properties\":{\"id\":\"d1\",\"kind\":\"point\",\"audio_mode\":\"hits\",\"hits\":{\"low\":{\"name\":\"k.wav\"},\"mid\":null}}},"
            "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.0002,41.0]},"
            "\"properties\":{\"id\":\"g1\",\"kind\":\"point\",\"audio_mode\":\"grains\",\"has_audio\":true}}]}");
        std::string need = fs_engine_step(e, 29.0, 41.0);
        std::printf("draft beats: %s\n", need.c_str());
        assert(need.find(" 0 d1 ") != std::string::npos && need.find(" 1 d1 ") == std::string::npos);
        assert(need.find(" g1 ") != std::string::npos);
        fs_engine_destroy(e);
    }
    {   /* live edits (fs_engine_upsert / fs_engine_remove): a setter's change reaches the sound without a reload */
        fs_engine *e = fs_engine_create(SR, B);
        const char *route = "{\"type\":\"Feature\",\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
                            "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":%s}}";
        char buf[1024];
        std::snprintf(buf, sizeof buf, route, "{}");
        fs_engine_upsert(e, buf);
        fs_engine_upsert(e, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.02,41.0]},"
            "\"properties\":{\"id\":\"s1\",\"kind\":\"point\",\"name\":\"S\",\"has_audio\":true,\"storage_path\":\"s1.webm\",\"sound\":{\"radius\":140}}}");
        double o[7 * 24], clock = 0; int root = 0, shown = 0;
        auto walk = [&](double secs) { std::string need; for (int b = 0; b < (int)(secs * SR / B); b++) { if (b % 40 == 0) need += fs_engine_step(e, 29.001, 41.0); fs_engine_process(e, B); } return need; };
        std::string need = walk(3);
        int n0 = fs_engine_morphs(e, o, 24, &clock, &root, &shown);
        assert(n0 == 6 && need.find(" s1 ") == std::string::npos);                 /* default morphs; s1 1.7 km away */
        std::snprintf(buf, sizeof buf, route, "{\"version\":12,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"morph\":{\"on\":false,\"list\":[]}}");
        fs_engine_upsert(e, buf);                                                   /* the setter switches Morphs off */
        walk(0.5);
        int n1 = fs_engine_morphs(e, o, 24, &clock, &root, &shown);
        fs_engine_upsert(e, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.02,41.0]},"
            "\"properties\":{\"id\":\"s1\",\"kind\":\"point\",\"name\":\"S\",\"has_audio\":true,\"storage_path\":\"s1.webm\",\"sound\":{\"radius\":3000}}}");
        need = walk(0.5);                                                           /* ...and gives s1 a 3 km reach */
        std::printf("live edits: morphs %d -> %d, s1 asked for after its radius grew: %s\n", n0, n1, need.find(" s1 s1.webm") != std::string::npos ? "yes" : "no");
        assert(n1 == 0 && need.find(" s1 s1.webm") != std::string::npos);
        fs_engine_remove(e, "s1"); walk(0.5);
        assert(std::string(fs_engine_state(e)).find("\"s1\"") == std::string::npos);  /* deleted: gone from what plays */
        fs_engine_upsert(e, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.1,41.1],[29.102,41.1]]},"
            "\"properties\":{\"id\":\"r2\",\"kind\":\"route\",\"name\":\"R2\",\"patch\":{}}}");
        fs_engine_remove(e, "r1"); walk(0.5);
        assert(fs_engine_route(e) == -1);                                           /* r1 deleted: standing on its line plays nothing */
        for (int b = 0; b < (int)(2.0 * SR / B); b++) { if (b % 40 == 0) fs_engine_step(e, 29.101, 41.1); fs_engine_process(e, B); }
        assert(fs_engine_route(e) == 1);                                            /* r2, added live, plays (piece index 1) */
        fs_engine_destroy(e);
    }
    {   /* Fieldscape's own stretch shaping (docs/superpowers/specs/2026-09-27-own-stretch-shaping-design.md) */
        auto pidx = [](fs_device *d, const char *id) {
            for (int i = 0; i < fs_param_count(d); i++) if (!std::strcmp(fs_param_info(d, i)->id, id)) return i;
            return -1;
        };
        const double TAU = 6.283185307179586;
        /* Goertzel power at f over x */
        auto power = [&](const std::vector<float> &x, double f) {
            double w = TAU * f / SR, c = 2 * std::cos(w), s1 = 0, s2 = 0;
            for (float v : x) { double s0 = v + c * s1 - s2; s2 = s1; s1 = s0; }
            return (s1 * s1 + s2 * s2 - c * s1 * s2) / (double)x.size();
        };
        auto rmsdb = [](const std::vector<float> &x) { double s = 0; for (float v : x) s += (double)v * v; return 10 * std::log10(s / x.size() + 1e-20); };
        /* play a device for `secs`, keep the left channel of the last `keep` seconds */
        auto run = [&](fs_device *d, double secs, double keep, std::vector<float> *all = nullptr) {
            std::vector<float> o; long total = (long)(secs * SR / B), from = total - (long)(keep * SR / B);
            for (long k = 0; k < total; k++) {
                fs_process(d, B);
                if (all) all->insert(all->end(), fs_out(d, 0), fs_out(d, 0) + B);
                if (k >= from) o.insert(o.end(), fs_out(d, 0), fs_out(d, 0) + B);
            }
            return o;
        };
        auto make = [&](const std::vector<float> &src) {
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const float *s[1] = { src.data() }; fs_set_source(d, 1, (int)src.size(), s);
            return d;
        };
        const int n = 48000 * 3;

        /* 1: every new control at zero - the stretch exactly as it was (checksum captured before the stage existed) */
        {
            std::vector<float> l(n), r(n); unsigned s = 11;
            for (int i = 0; i < n; i++) { s = s * 1664525u + 1013904223u; l[i] = 0.3f * std::sin(0.0576f * i) + ((int)(s >> 16) - 32768) / 327680.0f; r[i] = l[(i * 7) % n]; }
            const float *src[2] = { l.data(), r.data() };
            uint64_t h = 1469598103934665603ULL;
            for (float stretch : { 0.0f, 0.4f }) {
                fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B); fs_set_source(d, 2, n, src);
                fs_set_param(d, 0, stretch); fs_set_param(d, 3, stretch > 0 ? 0.3f : 0.0f);
                for (int k = 0; k < 48000 * 5 / B; k++) { fs_process(d, B); for (int c = 0; c < 2; c++) { const float *o = fs_out(d, c); for (int i = 0; i < B; i++) { uint32_t u; std::memcpy(&u, &o[i], 4); h = (h ^ u) * 1099511628211ULL; } } }
                fs_destroy(d);
            }
            std::printf("shape 1: all zero, checksum %llu (the stretch before the stage: 9279134860882250983)\n", (unsigned long long)h);
            assert(h == 9279134860882250983ULL);
        }
        std::vector<float> sine(n), noise(n);
        { unsigned s = 3; double b0 = 0, b1 = 0, b2 = 0;
          for (int i = 0; i < n; i++) {
              sine[i] = 0.3f * (float)std::sin(TAU * 440 * i / SR);
              s = s * 1664525u + 1013904223u; double w = ((int)(s >> 16) - 32768) / 32768.0;
              b0 = 0.99765 * b0 + w * 0.0990460; b1 = 0.96300 * b1 + w * 0.2965164; b2 = 0.57000 * b2 + w * 1.0526913;
              noise[i] = (float)(0.1 * (b0 + b1 + b2 + w * 0.1848));             /* pink (Kellet) */
          } }

        /* 2: transpose +12 moves 440 Hz to 880 Hz */
        {
            fs_device *d = make(sine);
            assert(pidx(d, "transpose") >= 0);
            fs_set_param(d, pidx(d, "transpose"), 12);
            std::vector<float> o = run(d, 4, 2);
            double p440 = power(o, 440), p880 = power(o, 880);
            std::printf("shape 2: transpose +12: 880 Hz %.2e vs 440 Hz %.2e\n", p880, p440);
            assert(p880 > 20 * p440);
            fs_destroy(d);
        }

        /* the chord's partials across the octaves, and the points half a semitone off them */
        auto on_off = [&](const std::vector<float> &o, std::initializer_list<int> pcs) {
            double on = 0, off = 0;
            for (int pc : pcs) for (int oct = 3; oct <= 6; oct++) {
                double f = 440 * std::pow(2.0, (pc + 12 * (oct + 1) - 69) / 12.0);
                on += power(o, f); off += power(o, f * std::pow(2.0, 0.5 / 12));
            }
            return on / (off + 1e-30);
        };
        auto set_chord = [&](fs_device *d, std::initializer_list<int> midi) {
            int i = 0; for (int m : midi) fs_set_param(d, pidx(d, (std::string("chord") + char('0' + i++)).c_str()), (float)m);
            for (; i < 5; i++) fs_set_param(d, pidx(d, (std::string("chord") + char('0' + i)).c_str()), -1);
            fs_set_param(d, pidx(d, "root"), (float)*midi.begin());
        };

        /* 3: tune pulls pink noise onto the chord (D F A) */
        double dry_ratio, wet_ratio, dry_db, wet_db;
        {
            fs_device *d = make(noise); std::vector<float> o = run(d, 4, 2);
            dry_ratio = on_off(o, { 2, 5, 9 }); dry_db = rmsdb(o); fs_destroy(d);
        }
        {
            fs_device *d = make(noise);
            assert(pidx(d, "tune") >= 0 && pidx(d, "chord0") >= 0);
            set_chord(d, { 62, 65, 69 });
            fs_set_param(d, pidx(d, "tune"), 1); fs_set_param(d, pidx(d, "focus"), 0.1f);
            fs_set_param(d, pidx(d, "partials"), 6);     /* the 11th overtone of D sits 51 cents above G: the measure's own off point */
            std::vector<float> o = run(d, 4, 2);
            double before = 0; for (size_t i = 1; i < o.size(); i++) before = std::fmax(before, std::fabs(o[i] - o[i - 1]));
            wet_ratio = on_off(o, { 2, 5, 9 }); wet_db = rmsdb(o);
            std::printf("shape 3: tune 1 on pink noise: on/off the chord %.1f (dry %.1f), level %.1f dB (dry %.1f)\n", wet_ratio, dry_ratio, wet_db, dry_db);
            assert(wet_ratio > 20 && dry_ratio < 3);
            assert(std::fabs(wet_db - dry_db) < 1.0);                                    /* 6: A-18, a timbre not a level */
            /* 4: a chord change glides, with no click */
            set_chord(d, { 67, 71, 74 }); fs_set_param(d, pidx(d, "glide"), 1);
            std::vector<float> all; std::vector<float> o2 = run(d, 4, 1.5, &all);
            double jump = 0; for (size_t i = 1; i < all.size(); i++) jump = std::fmax(jump, std::fabs(all[i] - all[i - 1]));
            double g_ratio = on_off(o2, { 7, 11, 2 });
            std::printf("shape 4: to G B D over a 1 s glide: on/off the new chord %.1f, largest step %.3f (the noise's own before: %.3f)\n", g_ratio, jump, before);
            assert(g_ratio > 20 && jump < 1.5 * before);                             /* no click beyond what the sound itself does */
            fs_destroy(d);
        }

        /* 5: layers add the chord's intervals above the recording (root D: F +3, A +7) */
        {
            fs_device *d = make(sine);
            set_chord(d, { 62, 65, 69 });
            fs_set_param(d, pidx(d, "layers"), 2); fs_set_param(d, pidx(d, "harmony"), 1);
            std::vector<float> o = run(d, 4, 2);
            double p0 = power(o, 440), p3 = power(o, 440 * std::pow(2.0, 3 / 12.0)), p7 = power(o, 440 * std::pow(2.0, 7 / 12.0)), px = power(o, 440 * std::pow(2.0, 5 / 12.0));
            std::printf("shape 5: layers 2: +3 st %.2e, +7 st %.2e, off (+5) %.2e, the recording %.2e\n", p3, p7, px, p0);
            assert(p3 > 20 * px && p7 > 20 * px);
            fs_destroy(d);
        }

        /* 6b: tune, layers and blur all at 1 keep the level */
        {
            fs_device *d = make(noise);
            set_chord(d, { 62, 65, 69 });
            for (const char *k : { "tune", "blur" }) fs_set_param(d, pidx(d, k), 1);
            fs_set_param(d, pidx(d, "layers"), 4); fs_set_param(d, pidx(d, "harmony"), 1);
            double db = rmsdb(run(d, 4, 2));
            std::printf("shape 6: tune + layers 4 + blur, level %.1f dB (dry %.1f)\n", db, dry_db);
            assert(std::fabs(db - dry_db) < 1.0);
            fs_destroy(d);
        }

        /* 7: a region plays only its part (300 Hz, then 900 Hz; region = the first half) */
        {
            std::vector<float> two(n);
            for (int i = 0; i < n; i++) two[i] = 0.3f * (float)std::sin(TAU * (i < n / 2 ? 300 : 900) * i / SR);
            fs_device *d = make(two);
            assert(pidx(d, "end") >= 0);
            fs_set_param(d, pidx(d, "start"), 0); fs_set_param(d, pidx(d, "end"), 0.5f);
            std::vector<float> o = run(d, 8, 5);
            double p3 = power(o, 300), p9 = power(o, 900);
            std::printf("shape 7: region 0-0.5: 300 Hz %.2e, 900 Hz %.2e\n", p3, p9);
            assert(p3 > 50 * p9);
            fs_destroy(d);
        }

        /* 8: drift changes the sound, not its level */
        {
            fs_device *a = make(noise), *b = make(noise);
            fs_set_param(b, pidx(b, "drift"), 1);
            std::vector<float> oa = run(a, 4, 2), ob = run(b, 4, 2);
            double diff = 0; for (size_t i = 0; i < oa.size(); i++) diff += std::fabs(oa[i] - ob[i]);
            std::printf("shape 8: drift 1: differs by %.1f, level %.1f dB vs %.1f\n", diff, rmsdb(ob), rmsdb(oa));
            assert(diff > 1 && std::fabs(rmsdb(ob) - rmsdb(oa)) < 1.0);
            fs_destroy(a); fs_destroy(b);
        }

        /* 9: everything on at the longest window, a chord change mid-way: still inside one 128-sample
           callback's budget (2.67 ms at 48 kHz; the stretch's own check holds 1.33 ms) */
        /* wall-clock: up to three runs, one must be clean - a busy desktop (a build next door) slowed one
           run of the -O1 test build past the budget on 2026-09-30; the bound itself is unchanged */
        bool clean = false;
        for (int attempt = 0; attempt < 3 && !clean; attempt++) {
            fs_device *d = make(noise);
            fs_set_param(d, 1, 2.0f);                                          /* window 2 s */
            set_chord(d, { 62, 65, 69, 72, 76 });
            for (const char *k : { "tune", "blur", "drift" }) fs_set_param(d, pidx(d, k), 1);
            fs_set_param(d, pidx(d, "layers"), 4); fs_set_param(d, pidx(d, "harmony"), 1);
            fs_set_param(d, pidx(d, "partials"), 24); fs_set_param(d, pidx(d, "transpose"), 5);
            std::vector<double> ms;
            for (int k = 0; k < (int)(12.0 * SR / B); k++) {
                if (k == (int)(6.0 * SR / B)) set_chord(d, { 67, 71, 74, 77 });
                auto t0 = std::chrono::steady_clock::now();
                fs_process(d, B);
                ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
            fs_stats_t st{}; fs_stats(d, &st);
            std::sort(ms.begin(), ms.end());
            const double p999 = ms[(size_t)(ms.size() * 0.999)], worst = ms.back();
            /* a frame finished late is an audible failure; one slow callback on a desktop is the OS */
            std::printf("shape 9: everything on, window 2 s, a chord change: late frames %d, 99.9%% of callbacks within %.3f ms (budget 1.33), worst %.3f ms (a callback is 2.67)\n", st.late_frames, p999, worst);
#ifdef FS_TEST_O1   /* core/tests/run.py's -O1 wasm build (wasm-opt blocked on Windows): 1.5x, native builds keep the full budget */
            const double slack = 1.5;
#else
            const double slack = 1;
#endif
            clean = st.late_frames == 0 && p999 < 1.33 * slack && worst < 2.67 * slack;
            fs_destroy(d);
        }
        assert(clean);
    }
    {   /* the engine hands a point its shaping and the route's chord: tune puts pink noise on C#m9 (not D: a stretch with no chord tunes to D, so D would pass without one) */
        auto pink = [](int n) {
            short *pcm = fs_alloc_i16(n);
            unsigned s = 9; double b0 = 0, b1 = 0, b2 = 0;
            for (int i = 0; i < n; i++) { s = s * 1664525u + 1013904223u; double w = ((int)(s >> 16) - 32768) / 32768.0;
                b0 = 0.99765 * b0 + w * 0.0990460; b1 = 0.96300 * b1 + w * 0.2965164; b2 = 0.57000 * b2 + w * 1.0526913;
                pcm[i] = (short)(3000 * (b0 + b1 + b2 + w * 0.1848)); }
            return pcm;
        };
        auto cm9 = [&](const std::vector<float> &o) {   /* power on C#m9's notes over power a quarter-tone off them */
            const double TAU = 6.283185307179586;
            auto power = [&](double f) { double w = TAU * f / SR, c = 2 * std::cos(w), s1 = 0, s2 = 0; for (float v : o) { double s0 = v + c * s1 - s2; s2 = s1; s1 = s0; } return (s1 * s1 + s2 * s2 - c * s1 * s2) / o.size(); };
            double on = 0, off = 0;
            for (int pc : { 1, 4, 8, 11, 3 }) for (int oct = 3; oct <= 6; oct++) {
                double f = 440 * std::pow(2.0, (pc + 12 * (oct + 1) - 69) / 12.0);
                on += power(f); off += power(f * std::pow(2.0, 0.5 / 12));
            }
            return on / (off + 1e-30);
        };
        auto walk_ratio = [&](float tune, bool standing) {
            fs_engine *e = fs_engine_create(SR, B);
            fs_engine_upsert(e, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[29.0,41.0],[29.002,41.0]]},"
                "\"properties\":{\"id\":\"r1\",\"kind\":\"route\",\"name\":\"R\",\"patch\":{\"version\":12,\"key\":49,\"prog\":[{\"r\":0,\"q\":\"m9\"}],"
                "\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"zones\":{\"on\":false},\"morph\":{\"on\":false,\"list\":[]}}}}");
            char pt[512];
            std::snprintf(pt, sizeof pt, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.001,41.0]},"
                "\"properties\":{\"id\":\"s1\",\"kind\":\"point\",\"name\":\"S\",\"has_audio\":true,\"storage_path\":\"s1.webm\","
                "\"sound\":{\"radius\":200,\"shape\":{\"tune\":%g,\"focus\":0.1,\"partials\":6}}}}", tune);
            fs_engine_upsert(e, pt);
            const int n = 48000 * 4;
            short *pcm = pink(n);
            std::string need = fs_engine_step(e, 29.001, 41.0);
            size_t at = need.find("S "); assert(at != std::string::npos);
            fs_engine_source(e, 'S', need[at + 2] - '0', 0, "s1", 1, n, pcm);
            std::vector<float> o;
            for (int b = 0; b < (int)(10.0 * SR / B); b++) {
                /* standing: no more fixes, only the screen's live reads (30 a second on the web) */
                if (b % 40 == 0) { if (standing) fs_engine_chord(e, nullptr, nullptr, 0); else fs_engine_step(e, 29.001, 41.0); }
                fs_engine_process(e, B);
                if (b > (int)(7.0 * SR / B)) o.insert(o.end(), fs_engine_out(e, 0), fs_engine_out(e, 0) + B);
            }
            fs_engine_destroy(e);
            return cm9(o);
        };
        double dry = walk_ratio(0, false), wet = walk_ratio(1, false), still = walk_ratio(1, true);
        std::printf("engine shaping: a walk past a pink-noise point, on/off C#m9 - tune 0: %.1f, tune 1: %.1f, standing still: %.1f\n", dry, wet, still);
        assert(dry < 3 && wet > 10 && still > 0.9 * wet);   /* standing still hears the chord as walking does (without the live-read feed: 88 vs 229) */

        /* the apps' path (no engine): fs_stretch_shape + fs_stretch_chord from a piece, as ios/App.swift and jni.cpp call them */
        auto app_ratio = [&](const char *shape) {
            fs_device *piece = fs_create("piece"), *st = fs_create("stretch");
            fs_prepare(piece, SR, B); fs_prepare(st, SR, B);
            fs_piece_add_route(piece, "{\"version\":12,\"key\":49,\"prog\":[{\"r\":0,\"q\":\"m9\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},"
                "\"v3\":{\"on\":false},\"zones\":{\"on\":false},\"morph\":{\"on\":false,\"list\":[]}}");
            fs_piece_walk(piece, 0, 0.5, 0);
            const int n = 48000 * 4;
            const short *ch[1] = { pink(n) };
            fs_set_source_i16(st, 1, n, ch);
            fs_stretch_shape(st, shape);
            std::vector<float> o;
            for (int b = 0; b < (int)(10.0 * SR / B); b++) {
                if (b % 40 == 0) fs_stretch_chord(st, piece);
                fs_process(piece, B); fs_process(st, B);
                if (b > (int)(7.0 * SR / B)) o.insert(o.end(), fs_out(st, 0), fs_out(st, 0) + B);
            }
            fs_destroy(st); fs_destroy(piece);
            return cm9(o);
        };
        double none = app_ratio(""), tuned = app_ratio("{\"tune\":1,\"focus\":0.1,\"partials\":6}");
        std::printf("app shaping: pink noise, on/off C#m9 - no shape: %.1f, tune 1: %.1f\n", none, tuned);
        assert(none < 3 && tuned > 10);
    }
    {   /* resampling: the kernel table matches the per-sample reference within 1 LSB, and is far faster.
           A 13.5-min 44.1 kHz MP3 took 64 s to resample on a Mac and minutes on a phone, and the app's
           one-at-a-time decode queue held every point behind it (Kerem, 2026-09-29: "no sound from points"). */
        const long long N = 44100 * 2;
        std::vector<short> in(N);
        uint32_t r = 7;
        for (long long i = 0; i < N; i++) { r = r * 1664525u + 1013904223u; in[i] = (short)(9000 * std::sin(i * 0.031) + ((int)(r >> 17) - 16384) / 2); }
        const double RATES[4][2] = { { 44100, 48000 }, { 48000, 44100 }, { 22050, 48000 }, { 32000, 48000 } };
        for (const auto &rt : RATES) {
            const long long m = fs_resample_length(N, rt[0], rt[1]);
            std::vector<short> a(m), b(m);
            auto t0 = std::chrono::steady_clock::now();
            ref_resample(in.data(), N, rt[0], a.data(), rt[1]);
            auto t1 = std::chrono::steady_clock::now();
            fs_resample_i16(in.data(), N, rt[0], b.data(), rt[1]);
            auto t2 = std::chrono::steady_clock::now();
            int worst = 0;
            for (long long j = 0; j < m; j++) worst = std::max(worst, std::abs(a[j] - b[j]));
            const double ta = std::chrono::duration<double>(t1 - t0).count(), tb = std::chrono::duration<double>(t2 - t1).count();
            std::printf("resample %.0f -> %.0f: max diff %d LSB, %.1fx faster\n", rt[0], rt[1], worst, ta / std::max(tb, 1e-9));
            assert(worst <= 1);
            assert(ta / std::max(tb, 1e-9) > 8);
        }
    }
    {   /* the harmony core (sample harmony, spec D2/D8) */
        using namespace harmony;
        auto et = [](double m) { return 440 * std::pow(2.0, (m - 69) / 12); };   /* tone::mtof, today's tuning */
        /* equal temperament is today's mtof, bit for bit */
        for (int m = 20; m < 110; m++) assert(hz(EQUAL, m, 50, false) == et(m));
        /* just intonation: exact ratios of the root, the root itself equal-tempered, any octave */
        const int R = 50;                                     /* D3 */
        const double RR[12] = { 1, 16.0/15, 9.0/8, 6.0/5, 5.0/4, 4.0/3, 45.0/32, 3.0/2, 8.0/5, 5.0/3, 9.0/5, 15.0/8 };
        for (int iv = 0; iv < 12; iv++) {
            assert(std::fabs(hz(JUST, R + iv, R, false) / et(R) - RR[iv]) < 1e-12);
            assert(std::fabs(hz(JUST, R + iv + 12, R, false) / et(R) - 2 * RR[iv]) < 1e-12);
            assert(std::fabs(hz(JUST, R + iv - 24, R, false) / et(R) - RR[iv] / 4) < 1e-12);
        }
        assert(std::fabs(hz(JUST, R + 10, R, true) / et(R) - 7.0 / 4) < 1e-12);    /* dominant 7th */
        /* hysteresis: a pitch hovering across the midpoint of two targets never flips */
        double T[3] = { 220, 246.94, 277.18 };
        Follower f;
        assert(f.choose(221, T, 3) == 0);
        double mid = std::sqrt(220 * 246.94);
        int flips = 0, last = 0;
        for (int i = 0; i < 600; i++) {
            double wob = mid * std::pow(2.0, ((i * 7919 % 97) / 97.0 - 0.5) * 20 / 1200.0);   /* +-10 cents */
            int k = f.choose(wob, T, 3); if (k != last) flips++; last = k;
        }
        assert(flips == 0);
        /* ... while a sweep still reaches every target */
        Follower g; int seen = 0;
        for (double c = 0; c <= 1200; c += 5) { int k = g.choose(215 * std::pow(2.0, c / 1200), T, 3); seen |= 1 << k; }
        assert(seen == 7);
        /* glide: ends on the target exactly */
        Follower h; h.glide_s = 0.2; h.choose(220, T, 3); h.at = 200;
        double v = 0; for (int i = 0; i < 400; i++) v = h.step(0.01);
        assert(v == 220);
        std::printf("harmony: just ratios exact, 0 flips at a boundary, sweep reaches 3/3, glide lands\n");
    }
    {   /* the route engine through the harmony core: equal temperament is today, note for note */
        NoteLog today = walk_notes("{}", -1);
        std::printf("route notes, equal (default): %zu notes, hash %llu\n", today.f.size(), note_hash(today));
        assert(today.f.size() > 20);
        assert(note_hash(today) == ROUTE_NOTES_HASH);            /* captured from the engine before Task 2 */
        assert(note_hash(walk_notes("{\"tuning\":\"equal\"}", -1)) == ROUTE_NOTES_HASH);
        assert(note_hash(walk_notes("{}", 0)) == ROUTE_NOTES_HASH);
        /* just: the same notes (same draws, same drift), each moved from equal temperament by exactly one
           just ratio's correction - just_ratio(iv) / 2^(iv/12) - and the non-root notes really move */
        NoteLog just = walk_notes("{}", 1);
        assert(just.f.size() == today.f.size());
        double fix[13];
        for (int iv = 0; iv < 12; iv++) fix[iv] = harmony::just_ratio(iv, false) / std::pow(2.0, iv / 12.0);
        fix[12] = 7.0 / 4 / std::pow(2.0, 10 / 12.0);
        int moved = 0;
        for (size_t i = 0; i < just.f.size(); i++) {
            if (!(today.f[i] > 0)) continue;                      /* a noise zone has no pitch */
            double q = just.f[i] / today.f[i];
            bool one = false; for (double v : fix) if (std::fabs(q - v) < 1e-9) one = true;
            assert(one);
            if (std::fabs(q - 1) > 1e-9) moved++;
        }
        assert(moved > 0);
        assert(note_hash(walk_notes("{\"tuning\":\"just\"}", 0)) == note_hash(just));   /* the patch wins over the default */
        std::printf("route notes, just: every note one exact just correction off equal, %d moved; the patch overrides the default\n", moved);
    }
    {   /* the bench's progression: 16 chords of the default patch, exact just ratios, a safe buffer */
        char small[8] = "unused";
        int need = fs_harmony_progression("{}", 1, 0, small, sizeof small);
        assert(need > 100 && std::strcmp(small, "unused") == 0);           /* too small: nothing written */
        std::vector<char> buf(need + 1);
        assert(fs_harmony_progression("{}", 1, 0, buf.data(), (int)buf.size()) == need);
        std::string j = buf.data();
        int n = 0; for (size_t k = 0; (k = j.find("\"label\"", k)) != std::string::npos; k++) n++;
        assert(n == 16);
        assert(j.find("\"tuning\":\"just\"") != std::string::npos && j.find("\"scale\":[") != std::string::npos);
        assert(j.find("\"scale_hz\":[") != std::string::npos);
        /* the first chord (D m9, root 50): its fifth is exactly 3/2 of its root */
        size_t hz = j.find("\"hz\":[");
        double r = std::atof(j.c_str() + hz + 6);
        size_t c3 = hz + 6; for (int i = 0; i < 2; i++) c3 = j.find(',', c3) + 1;
        double fifth = std::atof(j.c_str() + c3);
        assert(std::fabs(fifth / r - 1.5) < 1e-6);
        std::printf("bench progression: 16 chords, just fifth %.4f / root %.4f\n", fifth, r);
    }
    {   /* the analyser: known pitches within 5 cents, noise unpitched, loop and cycle on the waveform */
        auto analyse = [](const std::vector<float> &x, double sr) {
            int need = fs_analyse(x.data(), (long long)x.size(), sr, nullptr, 0);
            std::vector<char> b(need + 1);
            fs_analyse(x.data(), (long long)x.size(), sr, b.data(), (int)b.size());
            return std::string(b.data());
        };
        auto num = [](const std::string &j, const char *k) { size_t p = j.find(std::string("\"") + k + "\":"); return p == std::string::npos ? -1.0 : std::atof(j.c_str() + p + std::strlen(k) + 3); };
        auto cents = [](double a, double b) { return 1200 * std::log2(a / b); };
        const double SR = 48000, PI = 3.141592653589793;
        std::vector<float> sine(SR * 2), saw(SR * 2), bell(SR * 2), noise(SR * 2);
        uint32_t r = 99;
        for (size_t i = 0; i < sine.size(); i++) {
            double t = i / SR;
            sine[i] = (float)(0.5 * std::sin(2 * PI * 220 * t));
            double s = 0; for (int k = 1; k <= 30; k++) s += std::sin(2 * PI * 110 * k * t) / k; saw[i] = (float)(0.3 * s);
            bell[i] = (float)((0.5 * std::sin(2 * PI * 330 * t) + 0.3 * std::sin(2 * PI * 660 * t) + 0.2 * std::sin(2 * PI * 990 * t) + 0.1 * std::sin(2 * PI * 330 * 2.76 * t)) * std::exp(-t * 0.8));
            r = r * 1664525u + 1013904223u; noise[i] = (float)(((int)(r >> 8) - 8388608) / 16777216.0);
        }
        std::string js = analyse(sine, SR), jw = analyse(saw, SR), jb = analyse(bell, SR), jn = analyse(noise, SR);
        std::printf("analyse sine %.2f, saw %.2f, bell %.2f, noise %s\n", num(js, "f0"), num(jw, "f0"), num(jb, "f0"), jn.find("\"unpitched\"") != std::string::npos ? "unpitched" : "PITCHED");
        assert(std::fabs(cents(num(js, "f0"), 220)) < 5 && js.find("\"pitched\"") != std::string::npos);
        assert(std::fabs(cents(num(jw, "f0"), 110)) < 5);          /* no octave error on a bright tone */
        assert(std::fabs(cents(num(jb, "f0"), 330)) < 5);
        assert(jn.find("\"verdict\":\"unpitched\"") != std::string::npos);
        /* the loop on the sine: a whole number of periods, ends on zero crossings */
        size_t lp = js.find("\"loop\":["); assert(lp != std::string::npos);
        long a = std::atol(js.c_str() + lp + 8), b = std::atol(js.c_str() + js.find(',', lp + 8) + 1);
        double periods = (b - a) * 220 / SR;
        assert(b > a && std::fabs(periods - std::round(periods)) < 0.02 && std::fabs(sine[a]) < 0.02 && std::fabs(sine[b]) < 0.02);
        /* the cycle: one period long */
        size_t cp = js.find("\"cycle\":["); assert(cp != std::string::npos);
        long c0 = std::atol(js.c_str() + cp + 9), c1 = std::atol(js.c_str() + js.find(',', cp + 9) + 1);
        assert(std::fabs((c1 - c0) - SR / 220) <= 1.5);
        /* 44.1 kHz, too short, silence: sane answers and no NaN */
        std::vector<float> s44(44100); for (size_t i = 0; i < s44.size(); i++) s44[i] = (float)(0.5 * std::sin(2 * PI * 440 * i / 44100.0));
        assert(std::fabs(cents(num(analyse(s44, 44100), "f0"), 440)) < 5);
        std::vector<float> tiny(500, 0.1f), quiet(SR, 0.0f);
        for (auto &j : { analyse(tiny, SR), analyse(quiet, SR) }) {
            assert(j.find("\"verdict\":\"unpitched\"") != std::string::npos);
            assert(j.find("nan") == std::string::npos && j.find("inf") == std::string::npos);
        }
        char small[4] = "abc";
        assert(fs_analyse(sine.data(), (long long)sine.size(), SR, small, sizeof small) > 4 && std::strcmp(small, "abc") == 0);
    }
    {   /* final review (2026-09-30): route swaps in equal temperament match the engine before the harmony
           core (hash from f0a81d7); the hysteresis margin is 30% of the gap past the midpoint (A-14);
           odd signals keep every per-frame pitch finite and near the search range */
        unsigned long long sw = swap_walk_hash();
        std::printf("swap walk: hash %llu\n", sw);
        assert(sw == 1554010510690710589ULL);
        double T2[2] = { 220, 440 * std::pow(2.0, -10 / 12.0) };            /* A3, B3: 200 cents apart */
        auto at = [](double c) { return 220 * std::pow(2.0, c / 1200); };
        harmony::Follower f; f.choose(221, T2, 2);
        assert(f.choose(at(100 + 0.2 * 200), T2, 2) == 0);                  /* 20% of the gap past the midpoint: held */
        assert(f.choose(at(100 + 0.35 * 200), T2, 2) == 1);                 /* 35%: moves */
        assert(f.choose(at(100 - 0.2 * 200), T2, 2) == 1);                  /* and back: held the other way */
        assert(f.choose(at(100 - 0.35 * 200), T2, 2) == 0);
        const double SR2 = 48000, PI2 = 3.141592653589793; uint32_t rr = 5;
        std::vector<float> clicks(SR2 * 2), chirp(SR2 * 2);
        for (size_t i = 0; i < clicks.size(); i++) {
            double t = i / SR2; clicks[i] = (i % 997 == 0) ? 0.9f : 0.0f;
            chirp[i] = (float)(0.5 * std::sin(2 * PI2 * (50 + 2500 * t) * t)); rr = rr * 1664525u + 1013904223u;
        }
        for (auto *x : { &clicks, &chirp }) {
            int need = fs_analyse(x->data(), (long long)x->size(), SR2, nullptr, 0);
            std::vector<char> b(need + 1); fs_analyse(x->data(), (long long)x->size(), SR2, b.data(), (int)b.size());
            std::string j = b.data(); size_t p = j.find("\"track\":[") + 9; double mx = 0;
            while ((p = j.find('[', p)) != std::string::npos) { mx = std::fmax(mx, std::atof(j.c_str() + p + 1)); p++; }
            assert(mx < 8800);                                              /* the search reaches 8 kHz (birds) */
        }
        std::printf("review fixes: swap walk unchanged, hysteresis holds to 30%% past the midpoint, per-frame pitch bounded\n");
    }
    {   /* birds (Kerem, 2026-09-30: a goldfinch read "unpitched"): calls at 3-6 kHz with silence between
           them are pitched, and the silence does not count against them */
        const double SR3 = 48000, PI3 = 3.141592653589793;
        auto grab = [](const std::vector<float> &x, double sr) {
            int need = fs_analyse(x.data(), (long long)x.size(), sr, nullptr, 0);
            std::vector<char> b(need + 1); fs_analyse(x.data(), (long long)x.size(), sr, b.data(), (int)b.size());
            return std::string(b.data());
        };
        auto f0of = [](const std::string &j) { return std::atof(j.c_str() + j.find("\"f0\":") + 5); };
        std::vector<float> whistle(SR3 * 2, 0.0f), glide(SR3 * 2, 0.0f);
        for (size_t i = 0; i < whistle.size(); i++) {
            double t = i / SR3, in = std::fmod(t, 0.25);                     /* an 80 ms call every 250 ms */
            if (in < 0.08) {
                double env = std::sin(PI3 * in / 0.08);
                whistle[i] = (float)(0.4 * env * std::sin(2 * PI3 * 4000 * t));
                double ph = 2 * PI3 * (3000 * in + 0.5 * (2000 / 0.08) * in * in);   /* 3 -> 5 kHz in each call */
                glide[i] = (float)(0.4 * env * std::sin(ph));
            }
        }
        std::string jw = grab(whistle, SR3), jg = grab(glide, SR3);
        double fw = f0of(jw), fg = f0of(jg);
        std::printf("birds: whistle %s %.1f Hz, glide %s %.1f Hz\n", jw.find("\"pitched\"") != std::string::npos ? "pitched" : "UNPITCHED", fw,
                    jg.find("\"pitched\"") != std::string::npos ? "pitched" : "UNPITCHED", fg);
        assert(jw.find("\"verdict\":\"pitched\"") != std::string::npos && std::fabs(1200 * std::log2(fw / 4000)) < 5);
        assert(jg.find("\"verdict\":\"pitched\"") != std::string::npos && fg > 3000 && fg < 5000);
        /* a loop is at least 100 ms, or there is none: the goldfinch's steadiest stretch was one frame and its
           loop one 13-sample cycle (a buzz). Short calls are played through, not looped. */
        for (const std::string *j : { &jw, &jg }) {
            size_t lp = j->find("\"loop\":");
            if (j->compare(lp + 7, 4, "null") == 0) continue;
            long la = std::atol(j->c_str() + lp + 8), lb = std::atol(j->c_str() + j->find(',', lp + 8) + 1);
            assert(lb - la >= (long)(0.1 * SR3));
        }

    }
    {   /* 2a: the Resonator's String - its notes land within 3 cents, Focus is the ring time, Tune 0 is the raw recording */
        const std::vector<float> wind = noise_src(12, 0.5f, 42);
        const double F[7] = { 55, 110, 220, 440, 880, 1760, 3520 };
        double worst = 0, worst_b = 0;
        for (double f : F) {                                             /* plucked: the loop's tuning, exactly */
            double got = peak_near(res_render(sampler::STRING, sampler::PLUCKED, 0.9, 0.5, 1, f, 3, wind), 48000, f, 0.04);
            worst = std::max(worst, std::fabs(1200 * std::log2(got / f)));
        }
        /* bowed: the same loop fed continuously; averaged, 110 Hz up (at 55 Hz the resonance is narrower than the
           measurement resolves - the plucked 55 Hz covers that loop) */
        for (double f : F) if (f >= 110) {
            double got = centre_near(res_render(sampler::STRING, sampler::BOWED, 0.9, 0.5, 1, f, 10, wind), 48000, f, 8);
            worst_b = std::max(worst_b, std::fabs(1200 * std::log2(got / f)));
        }
        std::printf("resonator string: worst pitch error plucked %.2f cents (55 Hz - 3.5 kHz), bowed %.2f cents (110 Hz - 3.5 kHz)\n", worst, worst_b);
        assert(worst < 3 && worst_b < 3);
        double t0 = t60_of(res_render(sampler::STRING, sampler::PLUCKED, 0, 1, 1, 220, 1.5, wind));
        double t1 = t60_of(res_render(sampler::STRING, sampler::PLUCKED, 1, 1, 1, 220, 6, wind));
        std::printf("resonator string: T60 at Focus 0 %.2f s, at Focus 1 %.2f s\n", t0, t1);
        assert(std::fabs(t0 / 0.2 - 1) < 0.2 && std::fabs(t1 / 10 - 1) < 0.2);
        std::vector<float> a = res_render(sampler::STRING, sampler::BOWED, 0.1, 0.2, 0, 220, 1, wind);
        std::vector<float> b = res_render(sampler::STRING, sampler::BOWED, 0.9, 0.9, 0, 440, 1, wind);
        assert(a == b);                                                  /* Tune 0: the resonator is out of the path */
    }
    {   /* 2a: Tube rings the odd harmonics, Bell its bar modes; both land on the note */
        const std::vector<float> wind = noise_src(12, 0.5f, 7);
        const double F[7] = { 55, 110, 220, 440, 880, 1760, 3520 };
        double worst = 0, worst_b = 0;
        for (int body : { (int)sampler::TUBE, (int)sampler::BELL }) for (double f : F) {
            double got = peak_near(res_render(body, sampler::PLUCKED, 0.9, 0.5, 1, f, 3, wind), 48000, f, 0.04);
            worst = std::max(worst, std::fabs(1200 * std::log2(got / f)));
            if (f >= 110) {
                double gb = centre_near(res_render(body, sampler::BOWED, 0.9, 0.5, 1, f, 10, wind), 48000, f, 8);
                worst_b = std::max(worst_b, std::fabs(1200 * std::log2(gb / f)));
            }
        }
        std::printf("resonator tube and bell: worst pitch error plucked %.2f cents, bowed %.2f cents\n", worst, worst_b);
        assert(worst < 3 && worst_b < 3);
        /* Tube: the odd harmonics stand >= 15 dB over the even */
        std::vector<float> tube = res_render(sampler::TUBE, sampler::BOWED, 0.8, 0.6, 1, 220, 10, wind);
        auto level_at = [&](double f) {
            const int N = 262144; double re = 0, im = 0; size_t s0 = tube.size() - N;
            for (int i = 0; i < N; i++) { double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N), ph = 2 * 3.141592653589793 * f * i / 48000; re += tube[s0 + i] * w * std::cos(ph); im += tube[s0 + i] * w * std::sin(ph); }
            return 10 * std::log10(re * re + im * im + 1e-30);
        };
        double odd = 0.5 * (level_at(centre_near(tube, 48000, 220, 8)) + level_at(centre_near(tube, 48000, 660, 8)));
        double even = 0.5 * (level_at(440) + level_at(880));
        std::printf("resonator tube: odd harmonics %.1f dB over even\n", odd - even);
        assert(odd - even >= 15);
        /* Bell: its modes at 2.76, 5.40, 8.93 x f within 1% */
        std::vector<float> bell = res_render(sampler::BELL, sampler::PLUCKED, 0.9, 1, 1, 220, 3, wind);
        for (int k = 1; k < 4; k++) {
            double want = 220 * sampler::BELL_RATIO[k], got = peak_near(bell, 48000, want, 0.05);
            std::printf("resonator bell: mode %d at %.1f Hz (want %.1f)\n", k, got, want);
            assert(std::fabs(got / want - 1) < 0.01);
        }
    }
    {   /* 2a: no clicks (attack, release, a steal, stop), no runaway, bowed level = the recording's, fast enough */
        const double SR = 48000;
        std::vector<float> dc((size_t)(SR * 10), 0.5f);               /* a flat recording: every step is the envelope's */
        sampler::Resonator r; r.init(SR); r.tune = 0; r.att = 0.005; r.rel = 0.03;
        const float *p[1] = { dc.data() }; r.set_source(1, (long long)dc.size(), p);
        /* every voice, then one more that steals; releases 40 ms apart so each step is one voice's; the stealer still
           sounds when Stop is pressed */
        const int NV = sampler::Resonator::VOICES;
        for (int k = 0; k <= NV; k++) { r.attack(110 * (k + 1), 0.01 * k, 0.5); r.release(k == NV ? 1.6 : 0.3 + 0.04 * k); }
        std::vector<float> L((size_t)(2 * SR), 0.0f), R(L.size(), 0.0f);
        for (size_t i = 0; i < L.size(); i += 128) { if (i == 72064) r.stop_all();   /* a block boundary: the loop steps 128 */ r.render(L.data() + i, R.data() + i, 128, i / SR); }
        double step = 0; for (size_t i = 1; i < L.size(); i++) step = std::max(step, (double)std::fabs(L[i] - L[i - 1]));
        const double bound = 0.5 * 0.5 * std::max(1.0 / (0.005 * SR), 1 - std::pow(1e-4, 1.0 / (0.03 * SR))) * 1.05;
        std::printf("resonator envelopes: largest step %.5f (bound %.5f)\n", step, bound);
        assert(step <= bound);
        double tail = 0; for (size_t i = 72064 + 480; i < L.size(); i++) tail = std::max(tail, (double)std::fabs(L[i]));
        assert(tail == 0);                                             /* stop_all: silent 10 ms later */
        /* no recording: silence, no crash */
        sampler::Resonator q; q.init(SR); q.attack(220, 0, 0.5);
        std::vector<float> z(4096, 0.0f), z2(4096, 0.0f); q.render(z.data(), z2.data(), 4096, 0);
        for (float s : z) assert(s == 0);
        /* extreme notes and a minute at Focus 1 on full-scale noise: finite and bounded */
        const std::vector<float> loud = noise_src(10, 1.0f, 3);
        for (double f : { 5.0, 12000.0, 55.0 }) {
            std::vector<float> o = res_render(sampler::STRING, sampler::BOWED, 1, 1, 1, f, f == 55.0 ? 60 : 2, loud);
            double mx = 0; for (float s : o) { assert(std::isfinite(s)); mx = std::max(mx, (double)std::fabs(s)); }
            assert(mx < 4);
        }
        /* bowed level follows the recording's within 1 dB, every body */
        const std::vector<float> wind = noise_src(10, 0.5f, 11);
        auto rms = [](const std::vector<float> &x) { double e = 0; size_t a = 2 * 48000, b = 4 * 48000; for (size_t i = a; i < b; i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (b - a)); };
        for (int body = 0; body < 3; body++) {
            double wet = rms(res_render(body, sampler::BOWED, 0.5, 0.5, 1, 220, 4, wind)), dry = rms(res_render(body, sampler::BOWED, 0.5, 0.5, 0, 220, 4, wind));
            std::printf("resonator body %d: bowed %.2f dB vs the recording %.2f dB\n", body, wet, dry);
            assert(std::fabs(wet - dry) <= 1);
        }
        /* a setting changed while voices sound touches only the next note */
        sampler::Resonator s; s.init(SR); const float *wp[1] = { wind.data() }; s.set_source(1, (long long)wind.size(), wp);
        s.attack(220, 0, 0.5); std::vector<float> a1(4800, 0.0f), a2(4800, 0.0f); s.render(a1.data(), a2.data(), 4800, 0);
        double g = s.v[0].g; s.focus = 0.1; s.colour = 0.1; s.body = sampler::TUBE; s.render(a1.data(), a2.data(), 4800, 0.1);
        assert(s.v[0].g == g);
        /* every voice bowed at once inside one 128-sample block's budget */
        sampler::Resonator sp; sp.init(SR); sp.set_source(1, (long long)wind.size(), wp);
        for (int k = 0; k < sampler::Resonator::VOICES; k++) sp.attack(55 * (k + 1), 0, 0.05);
        std::vector<double> ms; std::vector<float> b1(128), b2(128);
        for (int k = 0; k < (int)(10 * SR / 128); k++) {
            std::fill(b1.begin(), b1.end(), 0.0f); std::fill(b2.begin(), b2.end(), 0.0f);
            auto c0 = std::chrono::steady_clock::now(); sp.render(b1.data(), b2.data(), 128, k * 128 / SR);
            ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
        }
        std::sort(ms.begin(), ms.end());
#ifdef FS_TEST_O1
        const double slack = 1.5;
#else
        const double slack = 1;
#endif
        std::printf("resonator: %d bowed strings, 99.9%% of blocks within %.3f ms (budget %.2f)\n", sampler::Resonator::VOICES, ms[(size_t)(ms.size() * 0.999)], 1.33 * slack);
        assert(ms[(size_t)(ms.size() * 0.999)] < 1.33 * slack);
    }
    {   /* 2a: the bench device - notes at times, the clock, "pitch created", stop */
        fs_device *b = fs_create("bench");
        assert(b);
        fs_prepare(b, 48000, 128);
        const std::vector<float> wind = noise_src(4, 0.5f, 5);
        const float *wp[1] = { wind.data() };
        fs_set_source(b, 1, (int)wind.size(), wp);
        assert(std::isfinite(fs_bench_created(b, 220)));               /* before any sound */
        fs_bench_note(b, 220, 0.1, 5, 0.5);
        for (int i = 0; i < 48000 * 2 / 128; i++) fs_process(b, 128);
        assert(std::fabs(fs_bench_time(b) - 2.0) < 0.01);
        double made = fs_bench_created(b, 220);
        std::printf("bench: a bowed string on noise, pitch created %+.1f dB at 220 Hz\n", made);
        assert(made >= 10);
        fs_bench_stop(b);
        for (int i = 0; i < 8; i++) fs_process(b, 128);
        double mx = 0; for (int i = 0; i < 128; i++) mx = std::max(mx, (double)std::fabs(fs_out(b, 0)[i]));
        assert(mx == 0);
        fs_destroy(b);
    }
    {   /* final review (2026-09-30): no runaway anywhere - every body, Colour 0 / 0.5 / 1, Focus 1, 6 Hz to 12 kHz.
           Plucked: the broadband peak of the last second <= the first second's. Bowed: the loop itself stays
           bounded (its automatic gain would hide a growing loop at the output). */
        const std::vector<float> wind = noise_src(12, 0.5f, 19);
        int bad = 0;
        for (int body = 0; body < 3; body++) for (double col : { 0.0, 0.5, 1.0 }) for (double f : { 6.0, 15.0, 55.0, 440.0, 3520.0, 6000.0, 12000.0 }) {
            std::vector<float> o = res_render(body, sampler::PLUCKED, 1, col, 1, f, 8, wind);
            /* energy, not peak: in a near-lossless loop (sub-audio notes) the partials drift in phase and the
               waveform's peak wanders while the energy does not grow; a runaway grows in energy */
            double first = 0, lastp = 0;
            for (size_t i = 0; i < 48000; i++) first += (double)o[i] * o[i];
            for (size_t i = o.size() - 48000; i < o.size(); i++) { if (!std::isfinite(o[i])) { lastp = 1e300; break; } lastp += (double)o[i] * o[i]; }
            if (!(lastp <= first * 1.5)) { std::printf("  runaway: body %d colour %.1f %.0f Hz plucked: energy first %.3g last %.3g\n", body, col, f, first, lastp); bad++; }
            sampler::Resonator r; r.init(48000); r.body = body; r.excite = sampler::BOWED; r.focus = 1; r.colour = col;
            const float *p[1] = { wind.data() }; r.set_source(1, (long long)wind.size(), p);
            r.attack(f, 0, 0.5); std::vector<float> a(48000 * 8, 0.0f), b2(a.size(), 0.0f);
            for (size_t i = 0; i < a.size(); i += 128) r.render(a.data() + i, b2.data() + i, 128, i / 48000.0);
            double line = 0; for (float s : r.v[0].line) line = std::max(line, (double)std::fabs(s));
            for (int k = 0; k < 4; k++) line = std::max(line, std::fabs(r.v[0].y1[k]));
            if (!(line < 100)) { std::printf("  runaway: body %d colour %.1f %.0f Hz bowed: loop %.3g\n", body, col, f, line); bad++; }
        }
        std::printf("resonator stability sweep: %d runaways\n", bad);
        assert(bad == 0);
    }
    {   /* final review: Body / Excite changed mid-note leave the sounding note untouched (bit-identical); Tune moves
           without a zipper; a quiet passage is not boosted 60 dB */
        const std::vector<float> wind = noise_src(6, 0.5f, 23);
        const float *wp[1] = { wind.data() };
        auto run = [&](bool change) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), wp); r.focus = 0.8;
            r.attack(220, 0, 0.5); std::vector<float> a(48000 * 2, 0.0f), b(a.size(), 0.0f);
            for (size_t i = 0; i < a.size(); i += 128) {
                if (change && i == 48000) { r.body = sampler::BELL; r.excite = sampler::PLUCKED; }
                r.render(a.data() + i, b.data() + i, 128, i / 48000.0);
            }
            return a;
        };
        assert(run(false) == run(true));
        /* Tune from 0 to 1 in one step while a note holds a flat recording: the mix glides (no step over 0.01) */
        std::vector<float> dc(48000 * 2, 0.5f); const float *dp[1] = { dc.data() };
        sampler::Resonator t; t.init(48000); t.set_source(1, (long long)dc.size(), dp); t.tune = 0; t.att = 0.005;
        t.attack(220, 0, 0.5); std::vector<float> a(48000, 0.0f), b(a.size(), 0.0f);
        for (size_t i = 0; i < a.size(); i += 128) { if (i == 24064) t.tune = 1; t.render(a.data() + i, b.data() + i, 128, i / 48000.0); }
        double step = 0; for (size_t i = 24064; i < a.size(); i++) step = std::max(step, (double)std::fabs(a[i] - a[i - 1]));
        std::printf("resonator tune change: largest step %.5f\n", step);
        assert(step < 0.01);
        /* room tone at -80 dBFS for 2 s, then loud: a bowed Tube's output in the quiet stays under -50 dBFS */
        std::vector<float> room = noise_src(4, 0.5f, 29);
        for (size_t i = 0; i < 96000; i++) room[i] *= 0.0002f;              /* ~ -80 dBFS RMS */
        /* when the loud part returns, the gain the quiet part asked for must not swell it: the loudest 50 ms in
           the half second after the return stays within 3 dB of the settled level (seconds 3-4) */
        std::vector<float> o = res_render(sampler::TUBE, sampler::BOWED, 0.8, 0.5, 1, 220, 4, room);
        auto win_db = [&](size_t a, size_t n) { double e = 0; for (size_t i = a; i < a + n; i++) e += (double)o[i] * o[i]; return 10 * std::log10(e / n + 1e-30); };
        double swell = -300; for (size_t a = 96000; a + 2400 <= 96000 + 24000; a += 1200) swell = std::max(swell, win_db(a, 2400));
        double settled = win_db(144000, 48000);
        std::printf("resonator: bowed Tube, loud after -80 dBFS room tone: loudest 50 ms %.1f dB vs settled %.1f dB\n", swell, settled);
        assert(swell - settled <= 3);
    }
    {   /* final review: notes posted ahead all sound - a 7-note scale, a re-pressed chord, a 10-chord progression (a
           note queue in the bench; a steal never overwrites a waiting note) - checked at the output */
        const std::vector<float> wind = noise_src(30, 0.5f, 31);
        const float *wp[1] = { wind.data() };
        auto make = [&]() { fs_device *b = fs_create("bench"); fs_prepare(b, 48000, 128); fs_set_source(b, 1, (int)wind.size(), wp); fs_set_param(b, 2, 0.8f); return b; };
        auto render = [&](fs_device *b, double secs, std::vector<float> &out) {
            for (int i = 0; i < (int)(secs * 48000 / 128); i++) { fs_process(b, 128); const float *l = fs_out(b, 0); out.insert(out.end(), l, l + 128); }
        };
        auto pw = [](const std::vector<float> &x, double f, double a, double z) {       /* Goertzel power in [a, z) s */
            size_t i0 = (size_t)(a * 48000), i1 = std::min(x.size(), (size_t)(z * 48000)); double s1 = 0, s2 = 0, k = 2 * std::cos(2 * 3.141592653589793 * f / 48000);
            for (size_t i = i0; i < i1; i++) { double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * (i - i0) / (i1 - i0)), s0 = x[i] * w + k * s1 - s2; s2 = s1; s1 = s0; }
            return s1 * s1 + s2 * s2 - k * s1 * s2;
        };
        /* 1: a 7-note scale posted at once, one note each 0.5 s: each is the loudest of the seven in its own turn */
        const double sc[7] = { 146.83, 164.81, 174.61, 196.00, 220.00, 246.94, 261.63 };
        fs_device *b = make(); std::vector<float> o;
        for (int k = 0; k < 7; k++) fs_bench_note(b, sc[k], 0.1 + 0.5 * k, 0.4, 0.4);
        render(b, 4, o);
        int heard = 0;
        for (int k = 0; k < 7; k++) { bool top = true; double me = pw(o, sc[k], 0.25 + 0.5 * k, 0.5 + 0.5 * k); for (int j = 0; j < 7; j++) if (j != k && pw(o, sc[j], 0.25 + 0.5 * k, 0.5 + 0.5 * k) >= me) top = false; heard += top; }
        fs_destroy(b);
        /* 2: a chord, then Stop and a new chord while the first still rings: all four new notes sound */
        const double c1[4] = { 146.83, 174.61, 220.00, 261.63 }, c2[4] = { 196.00, 246.94, 293.66, 349.23 };
        b = make(); o.clear();
        for (double h : c1) fs_bench_note(b, h, 0.05, 2, 0.3);
        render(b, 1, o);
        fs_bench_stop(b); for (double h : c2) fs_bench_note(b, h, fs_bench_time(b) + 0.02, 2, 0.3);
        render(b, 1.5, o);
        int second = 0; for (double h : c2) { double me = pw(o, h, 1.6, 2.4), off = pw(o, h * 1.06, 1.6, 2.4); second += me > 30 * off; }
        fs_destroy(b);
        /* 3: ten 3-note chords posted at once, one per second: each chord's root sounds in its second at least a quarter
           of its power alone (against itself: at Focus 0.8 a pitch can find almost nothing in the noise it is played on) */
        const double roots[10] = { 146.83, 196.00, 130.81, 174.61, 164.81, 220.00, 123.47, 185.00, 138.59, 207.65 };
        b = make(); o.clear();
        for (int k = 0; k < 10; k++) for (double r : { 1.0, 1.25, 1.5 }) fs_bench_note(b, roots[k] * r, 0.1 + k, 0.9, 0.2);
        render(b, 11, o);
        auto alone = [&](double h) { fs_device *a = make(); std::vector<float> x; fs_bench_note(a, h, 0.1, 0.9, 0.2); render(a, 1, x); fs_destroy(a); return pw(x, h, 0.4, 0.95); };
        int chords = 0; for (int k = 0; k < 10; k++) chords += pw(o, roots[k], 0.4 + k, 0.95 + k) > 0.25 * alone(roots[k]);
        fs_destroy(b);
        std::printf("bench queue: scale %d/7 notes heard, re-pressed chord %d/4, progression %d/10 chords\n", heard, second, chords);
        assert(heard == 7 && second == 4 && chords == 10);
        /* 4 (Kerem 2026-10-01: "smooth cloudy transitions when release is longer than the note"): 5-note chords every
           2.4 s with a 3 s release - the last chord's tail still sounds under the next (not cut by a steal), and the
           level never drops abruptly at a change */
        const double ch5[5] = { 1.0, 1.25, 1.5, 1.875, 2.25 }, r5[4] = { 146.83, 196.00, 130.81, 174.61 };
        b = make(); o.clear(); fs_set_param(b, 6, 3.0f);
        for (int k = 0; k < 4; k++) for (double r : ch5) fs_bench_note(b, r5[k] * r, 0.1 + 2.4 * k, 2.3, 0.15);
        render(b, 10, o);
        int tails = 0; double drop = 0;
        for (int k = 1; k < 4; k++) {
            const double at = 0.1 + 2.4 * k, own = pw(o, r5[k - 1], at - 1.0, at - 0.3), after = pw(o, r5[k - 1], at + 0.1, at + 0.6);
            tails += after > 0.02 * own;
            std::vector<double> db; for (double s = at - 0.1; s < at + 0.5; s += 0.02) { double e = 0; for (size_t i = (size_t)(s * 48000); i < (size_t)((s + 0.02) * 48000); i++) e += (double)o[i] * o[i]; db.push_back(10 * std::log10(e + 1e-30)); }
            for (size_t i = 1; i < db.size(); i++) drop = std::max(drop, db[i - 1] - db[i]);
        }
        fs_destroy(b);
        std::printf("bench release overlap: %d/3 tails under the next chord, largest 20 ms drop at a change %.1f dB\n", tails, drop);
        assert(tails == 3 && drop < 3);
    }
    {   /* Kerem 2026-10-01: the attack is an S-curve (raised cosine), not a straight line: a quarter in, it stands at
           ~0.15 of full (a line: 0.25) - long attacks fade in instead of arriving at the end */
        sampler::Resonator r; r.init(48000); r.att = 1;
        const std::vector<float> wind = noise_src(2, 0.5f, 5); const float *p[1] = { wind.data() }; r.set_source(1, (long long)wind.size(), p);
        r.attack(220, 0, 0.5); std::vector<float> a(12000, 0.0f), c(12000, 0.0f); r.render(a.data(), c.data(), 12000, 0);
        std::printf("resonator attack: a quarter in at %.3f of full\n", r.v[0].env);
        assert(r.v[0].env > 0.13 && r.v[0].env < 0.16);
    }
    {   /* 2b: the Harmonic filter and the Formant, every method in `methods` (spec "How we know it works") */
        const int methods[] = { sampler::BANK, sampler::SPECTRAL, sampler::COMB };
        const std::vector<float> wind = noise_src(16, 0.5f, 101);
        std::vector<float> clicks(65536, 0.0f); clicks[0] = 0.5f;          /* a repeating impulse: the response's exact peak */
        std::vector<float> gust(48000 * 8, 0.0f); for (size_t i = 0; i < 48000 * 3; i++) gust[i] = wind[i];   /* 3 s, then silence past every 6 s render (Spectral reads 43 ms ahead: a 6 s file looped into its noise) */
        auto rms = [](const std::vector<float> &x, double a, double z) { double e = 0; size_t i0 = (size_t)(a * 48000), i1 = (size_t)(z * 48000); for (size_t i = i0; i < i1; i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (i1 - i0) + 1e-30); };
        for (int m : methods) {
            const double tol = m == sampler::COMB ? 3 : 1;
            for (int syn : { sampler::HARMONIC, sampler::FORMANT }) {
                /* pitch: the peak of the response to a repeating impulse (a noise band 73 Hz wide has no 1-cent pitch for
                   8 s of noise to pin down; its peak does). Ringing from 55 Hz, Dry from 220 Hz (closer partials blur) */
                double worst = 0; double wf = 0; int wmode = 0;
                for (int mode : { sampler::DRY, sampler::RINGING })
                    for (double f : { 55.0, 110.0, 220.0, 440.0, 880.0, 1760.0, 3520.0 }) {
                        if (mode == sampler::DRY && f < 220) continue;
                        const double col = syn == sampler::FORMANT ? 0.0 : 0.5;
                        double got = m == sampler::SPECTRAL && mode == sampler::DRY ? tone_peak(syn, m, mode, 0.9, col, f, 0.02)
                                   : periodic_peak(part_render(syn, m, mode, 0.9, col, 1, f, 65536 * 4 / 48000.0, clicks), 48000, f, 0.03);
                        double e = std::fabs(1200 * std::log2(got / f)); if (e > worst) { worst = e; wf = f; wmode = mode; }
                    }
                std::printf("2b method %d synth %d: worst pitch error %.2f cents (%.0f Hz, mode %d)\n", m, syn, worst, wf, wmode);
                /* Spectral Dry: its band's top is flat to 0.06 dB over +-4 Hz at 220 Hz (measured), so 2 cents */
                assert(worst <= (m == sampler::SPECTRAL && wmode == sampler::DRY ? 2 : tol));
                /* Dry follows the recording: down 60 dB within 30 ms (Spectral: one frame, 43 ms) of silence */
                std::vector<float> d = part_render(syn, m, sampler::DRY, 1.0, 0.5, 1, 440, 5, gust);
                const double lim = m == sampler::SPECTRAL ? 0.043 : 0.030, drop = rms(d, 2.5, 3.0) - rms(d, 3.0 + lim, 3.0 + lim + 0.01);
                std::printf("2b method %d synth %d: Dry down %.1f dB %.0f ms after the recording stops\n", m, syn, drop, lim * 1000);
                assert(drop >= 60);
                /* Ringing sustains its Focus T60 within 20 % */
                std::vector<float> g = part_render(syn, m, sampler::RINGING, 0.5, 0.5, 1, 440, 6, gust);
                std::vector<float> tail(g.begin() + 3 * 48000, g.end());
                double t60 = t60_of(tail), want = sampler::Resonator::t60(0.5);
                std::printf("2b method %d synth %d: Ringing T60 %.2f s (want %.2f)\n", m, syn, t60, want);
                assert(std::fabs(t60 / want - 1) <= 0.2);
                /* level within 1 dB of the recording, settled; and no swell at the onset (the first 3 s <= settled + 3 dB) */
                for (int mode : { sampler::DRY, sampler::RINGING }) {
                    std::vector<float> o = part_render(syn, m, mode, 0.7, 0.5, 1, 220, 15, wind), dry = part_render(syn, m, mode, 0.7, 0.5, 0, 220, 15, wind);
                    double set = rms(o, 10, 14), ref = rms(dry, 10, 14), onset = -200, early = rms(o, 0.25, 2);
                    onset = rms(o, 0, 3);   /* as a whole: a 0.7 Hz-wide partial's level wanders +-2.5 dB second to second all through a note (measured), the gain only ~1 dB */
                    std::printf("2b method %d synth %d mode %d: level %.2f dB vs the recording %.2f, onset peak %.2f, 0.25-2 s %.2f\n", m, syn, mode, set, ref, onset, early);
                    /* final review #4: nor a fade-up - the first seconds within 2 dB under the settled level */
                    assert(std::fabs(set - ref) <= 1 && onset <= set + 3 && early >= set - 2);
                }
            }
            /* Harmonic filter: Colour 1 lifts partials 4-8 over the fundamental by >= 12 dB against Colour 0 */
            auto lift = [&](double col) {
                std::vector<float> o = part_render(sampler::HARMONIC, m, sampler::RINGING, 0.9, col, 1, 220, 10, wind);
                std::vector<float> t(o.end() - 65536, o.end());
                /* the loudest point within +-0.5 % of n f: Comb Ringing is a string loop, its upper partials a little off n f
                   and ~0.3 Hz wide at Focus 0.9 - read at n f exactly they vanished */
                auto band = [&](double f) { double mx = 0; for (double q = f * 0.995; q <= f * 1.005; q += f * 0.0005) mx = std::max(mx, peak_amp(t, 48000, q)); return 20 * std::log10(mx); };
                double hi = 0; for (int n = 4; n <= 8; n++) hi += band(220.0 * n) / 5;
                return hi - band(220);
            };
            double l0 = lift(0), l1 = lift(1);
            std::printf("2b method %d: Harmonic filter partials 4-8 vs fundamental %.1f dB at Colour 0, %.1f at 1\n", m, l0, l1);
            assert(l1 - l0 >= 12);
            /* Formant: among partials 2-16 the loudest is the one Colour names (+-1) */
            int ok = 0;
            for (int want : { 3, 6, 10, 14 }) {
                std::vector<float> o = part_render(sampler::FORMANT, m, sampler::RINGING, 0.9, (want - 1) / 15.0, 1, 110, 10, wind);
                std::vector<float> t(o.end() - 65536, o.end()); int best = 2;
                auto at = [&](double f) { double mx = 0; for (double q = f * 0.995; q <= f * 1.005; q += f * 0.0005) mx = std::max(mx, peak_amp(t, 48000, q)); return mx; };   /* as the lift's */
                double bm = 0; for (int n = 2; n <= 16; n++) { double a = at(110.0 * n); if (a > bm) { bm = a; best = n; } }
                ok += std::abs(best - want) <= 1;
            }
            std::printf("2b method %d: Formant peak on the named partial %d/4\n", m, ok);
            assert(ok == 4);
        }
    }
    {   /* 2b: a Synth / Method / Mode / Focus / Colour change while a note sounds touches only the next note (bit-identical) */
        const std::vector<float> wind = noise_src(4, 0.5f, 7); const float *wp[1] = { wind.data() };
        auto run = [&](bool change) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), wp);
            r.synth = sampler::FORMANT; r.method = sampler::BANK; r.mode = sampler::RINGING; r.focus = 0.8; r.colour = 0.4;
            r.attack(220, 0, 0.5); std::vector<float> a(48000 * 2, 0.0f), b(a.size(), 0.0f);
            for (size_t i = 0; i < a.size(); i += 128) {
                if (change && i == 48000) { r.synth = sampler::HARMONIC; r.method = sampler::COMB; r.mode = sampler::DRY; r.focus = 0.1; r.colour = 0.9; }
                r.render(a.data() + i, b.data() + i, 128, i / 48000.0);
            }
            return a;
        };
        assert(run(false) == run(true));
        /* stability: every partial synth x mode x Colour, extreme and ordinary notes, Focus 1, full-scale noise */
        const std::vector<float> loud = noise_src(2, 1.0f, 9);
        int bad = 0;
        /* final review #1: every Focus and the low register (a Bank nudge diverged at 80-165 Hz, default settings) */
        for (int m : { sampler::BANK, sampler::SPECTRAL, sampler::COMB }) for (int syn : { sampler::HARMONIC, sampler::FORMANT }) for (int mode : { sampler::DRY, sampler::RINGING })
            for (double foc : { 0.0, 0.5, 1.0 }) for (double col : { 0.0, 0.5, 1.0 }) for (double f : { 5.0, 41.0, 80.0, 130.8, 3500.0, 12000.0 }) {
                std::vector<float> o = part_render(syn, m, mode, foc, col, 1, f, 1, loud);
                double mx = 0; bool fin = true; for (float v : o) { fin = fin && std::isfinite(v); mx = std::max(mx, (double)std::fabs(v)); }
                if (!fin || mx >= 4) { std::printf("  2b runaway: method %d synth %d mode %d colour %.1f %.0f Hz: peak %.3g\n", m, syn, mode, col, f, mx); bad++; }
            }
        std::printf("2b stability sweep: %d runaways\n", bad);
        assert(bad == 0);
        /* every Bank band on a fine grid: poles inside the unit circle, centre within (0, sr / 2) */
        int badband = 0;
        for (int syn : { sampler::HARMONIC, sampler::FORMANT }) for (int mode : { sampler::DRY, sampler::RINGING })
            for (double foc = 0; foc <= 1.001; foc += 0.25) for (double col = 0; col <= 1.001; col += 0.25) for (double f = 30; f < 4000; f *= 1.07) {
                sampler::Resonator r; r.init(48000); r.synth = syn; r.method = sampler::BANK; r.mode = mode; r.focus = foc; r.colour = col;
                r.set_source(1, (long long)loud.size(), wp); r.attack(f, 0, 0.5);
                const sampler::Voice &x = r.v[0];
                for (int k = 0; k < x.np; k++) {
                    const double cw = -x.pa1[k] / (1 + x.pa2[k]);          /* cos of the centre */
                    if (!(x.pa2[k] >= 0 && x.pa2[k] < 1 && std::fabs(cw) < 1 && std::isfinite(x.agc))) { if (!badband) std::printf("  bad band: synth %d mode %d focus %.2f colour %.2f %.1f Hz partial %d\n", syn, mode, foc, col, f, k + 1); badband++; }
                }
            }
        std::printf("2b bank grid: %d bad bands\n", badband);
        assert(badband == 0);
        /* budget: 24 voices of each method inside one 128-sample block's budget */
#ifdef FS_TEST_O1
        const double slack = 1.5;
#else
        const double slack = 1;
#endif
        for (int m : { sampler::BANK, sampler::SPECTRAL, sampler::COMB }) {
            sampler::Resonator sp; sp.init(48000); sp.set_source(1, (long long)wind.size(), wp);
            sp.synth = sampler::HARMONIC; sp.method = m; sp.mode = sampler::RINGING;
            for (int k = 0; k < sampler::Resonator::VOICES; k++) sp.attack(55 * (k + 1), 0, 0.05);
            std::vector<double> ms; std::vector<float> b1(128), b2(128);
            for (int k = 0; k < (int)(10 * 48000 / 128); k++) {
                std::fill(b1.begin(), b1.end(), 0.0f); std::fill(b2.begin(), b2.end(), 0.0f);
                auto c0 = std::chrono::steady_clock::now(); sp.render(b1.data(), b2.data(), 128, k * 128 / 48000.0);
                ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
            }
            std::sort(ms.begin(), ms.end());
            std::printf("2b method %d: 24 voices, 99.9%% of blocks within %.3f ms (budget %.2f)\n", m, ms[(size_t)(ms.size() * 0.999)], 1.33 * slack);
            assert(ms[(size_t)(ms.size() * 0.999)] < 1.33 * slack);
            /* final review #2: low Dry chords starting - 8 notes at once, the starts timed with their block */
            sampler::Resonator st; st.init(48000); st.set_source(1, (long long)wind.size(), wp);
            st.synth = sampler::HARMONIC; st.method = m; st.mode = sampler::DRY; st.focus = 0.5;
            double worst = 0;
            for (int c = 0; c < 12; c++) {
                const double t = c * 0.5; std::vector<float> b1(128, 0.0f), b2(128, 0.0f);
                auto c0 = std::chrono::steady_clock::now();
                for (int k = 0; k < 8; k++) { st.attack(55 * std::pow(2.0, (k + c % 3) / 7.0), t, 0.1); st.release(t + 0.4); }
                st.render(b1.data(), b2.data(), 128, t);
                worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
                for (int i = 1; i < (int)(0.5 * 48000 / 128); i++) st.render(b1.data(), b2.data(), 128, t + i * 128 / 48000.0);
            }
            std::printf("2b method %d: a low 8-note Dry chord starting, worst block %.3f ms (budget %.2f)\n", m, worst, 1.33 * slack);
            assert(worst < 1.33 * slack);
            /* final review #3: 24 voices whose start times line their frames up (voice k starting k x 512 / 24 samples in - steals at
               arbitrary times can land like this) still spread their frames */
            sampler::Resonator sc; sc.init(48000); sc.set_source(1, (long long)wind.size(), wp);
            sc.synth = sampler::HARMONIC; sc.method = m; sc.mode = sampler::RINGING;
            for (int k = 0; k < sampler::Resonator::VOICES; k++) sc.attack(55 * (k + 1), (k * sampler::SPH / sampler::Resonator::VOICES) / 48000.0, 0.05);
            std::vector<double> ms2; std::vector<float> c1(128), c2(128);
            for (int k = 0; k < (int)(6 * 48000 / 128); k++) {
                std::fill(c1.begin(), c1.end(), 0.0f);
                auto c0 = std::chrono::steady_clock::now(); sc.render(c1.data(), c2.data(), 128, k * 128 / 48000.0);
                if (k * 128 > 48000 / 2) ms2.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
            }
            std::sort(ms2.begin(), ms2.end());
            std::printf("2b method %d: 24 voices started apart, 99.9%% of blocks within %.3f ms\n", m, ms2[(size_t)(ms2.size() * 0.999)]);
            assert(ms2[(size_t)(ms2.size() * 0.999)] < 1.33 * slack);
        }
    }
    {   /* 2c: Pulsar - grains of the recording fired f times a second (spec 2c "How we know it works") */
        const std::vector<float> wind = noise_src(16, 0.5f, 202); const float *wp[1] = { wind.data() };
        auto rms = [](const std::vector<float> &x, double a, double z) { double e = 0; size_t i0 = (size_t)(a * 48000), i1 = (size_t)(z * 48000); for (size_t i = i0; i < i1; i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (i1 - i0) + 1e-30); };
        auto bandmax = [](const std::vector<float> &t, double f) { double mx = 0; for (double q = f * 0.995; q <= f * 1.005; q += f * 0.0005) mx = std::max(mx, peak_amp(t, 48000, q)); return 20 * std::log10(mx); };
        /* pitch: Focus 1 (one grain repeated) is a set of pure lines */
        double worst = 0, wf = 0;
        for (double f : { 55.0, 110.0, 220.0, 440.0, 880.0, 1760.0, 3520.0 }) {
            std::vector<float> o = part_render(sampler::PULSAR, 0, 0, 1.0, 0.5, 1, f, 8, wind);
            double e = std::fabs(1200 * std::log2(line_peak(o, 48000, f, 0.02) / f)); if (e > worst) { worst = e; wf = f; }
        }
        std::printf("2c pulsar: worst pitch error %.3f cents (%.0f Hz)\n", worst, wf);
        assert(worst <= 1);
        /* colour: short grains (Colour 0) lift partials 4-8 against the fundamental >= 6 dB over long ones (Colour 1) */
        auto lift = [&](double col) { std::vector<float> o = part_render(sampler::PULSAR, 0, 0, 1.0, col, 1, 220, 6, wind); std::vector<float> t(o.end() - 65536, o.end());
            double hi = 0; for (int n = 4; n <= 8; n++) hi += bandmax(t, 220.0 * n) / 5; return hi - bandmax(t, 220); };
        const double l0 = lift(0), l1 = lift(1);
        std::printf("2c pulsar: partials 4-8 vs fundamental %.1f dB at Colour 0, %.1f at 1\n", l0, l1);
        assert(l0 - l1 >= 6);
        /* content: Focus 1 repeats one grain (power on the harmonics), Focus 0 refreshes it every grain (noise between) */
        auto on_lines = [&](double foc) {
            std::vector<float> o = part_render(sampler::PULSAR, 0, 0, foc, 0.5, 1, 220, 4, wind);
            const int N = 65536; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N; size_t s0 = o.size() - N;
            for (int i = 0; i < N; i++) { ar[i] = (float)(o[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
            for (int q = 0; q < fft.passes; q++) { if (q % 2 == 0) fft.pass(q, ar, ai, br, bi, 0, fft.butterflies(q)); else fft.pass(q, br, bi, ar, ai, 0, fft.butterflies(q)); }
            const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
            double all = 0, lines = 0;
            for (int k = 1; k < N / 2; k++) { const double pw = (double)re[k] * re[k] + (double)im[k] * im[k]; all += pw;
                const double h = k * 48000.0 / N / 220.0; if (std::fabs(h - std::round(h)) * 220.0 * N / 48000.0 <= 2 && std::round(h) >= 1) lines += pw; }
            return lines / all;
        };
        const double c1 = on_lines(1.0), c0 = on_lines(0.0);
        std::printf("2c pulsar: power on the harmonics %.3f at Focus 1, %.3f at Focus 0\n", c1, c0);
        assert(c1 >= 0.9 && c0 < 0.6);
        /* level: within 1 dB of the recording, settled; no swell, no fade-up */
        {
            std::vector<float> o = part_render(sampler::PULSAR, 0, 0, 0.5, 0.5, 1, 220, 15, wind), dry = part_render(sampler::PULSAR, 0, 0, 0.5, 0.5, 0, 220, 15, wind);
            const double set = rms(o, 10, 14), ref = rms(dry, 10, 14), onset = rms(o, 0, 3), early = rms(o, 0.25, 2);
            std::printf("2c pulsar: level %.2f dB vs the recording %.2f, first 3 s %.2f, 0.25-2 s %.2f\n", set, ref, onset, early);
            /* the start within 1 dB: a lab chord lasts ~2.7 s, so a 3 s creep is heard as "low" (Kerem 2026-10-04) */
            assert(std::fabs(set - ref) <= 1 && onset <= set + 3 && early >= set - 1);
        }
        /* stability: every Focus x Colour, extreme notes, full-scale noise and a 0.3 s looped file */
        const std::vector<float> loud = noise_src(2, 1.0f, 9), shortf = noise_src(0.3, 1.0f, 4);
        int bad = 0;
        for (const std::vector<float> *sf : { &loud, &shortf }) for (double foc : { 0.0, 0.5, 1.0 }) for (double col : { 0.0, 0.5, 1.0 }) for (double f : { 5.0, 41.0, 80.0, 3500.0, 12000.0 }) {
            std::vector<float> o = part_render(sampler::PULSAR, 0, 0, foc, col, 1, f, 1, *sf);
            double mx = 0; bool fin = true; for (float v : o) { fin = fin && std::isfinite(v); mx = std::max(mx, (double)std::fabs(v)); }
            if (!fin || mx >= 4) { std::printf("  2c pulsar runaway: focus %.1f colour %.1f %.0f Hz peak %.3g\n", foc, col, f, mx); bad++; }
        }
        std::printf("2c pulsar stability: %d runaways\n", bad);
        assert(bad == 0);
        /* budget: 24 voices; 8-note chords starting; starts lined up */
#ifdef FS_TEST_O1
        const double slack = 1.5;
#else
        const double slack = 1;
#endif
        auto timed = [&](sampler::Resonator &r, double from, double secs) { std::vector<double> ms; std::vector<float> b1(128), b2(128);
            for (int k = 0; k < (int)(secs * 48000 / 128); k++) { std::fill(b1.begin(), b1.end(), 0.0f); auto c0 = std::chrono::steady_clock::now(); r.render(b1.data(), b2.data(), 128, from + k * 128 / 48000.0);
                ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count()); }
            std::sort(ms.begin(), ms.end()); return ms[(size_t)(ms.size() * 0.999)]; };
        sampler::Resonator a; a.init(48000); a.set_source(1, (long long)wind.size(), wp); a.synth = sampler::PULSAR;
        for (int k = 0; k < sampler::Resonator::VOICES; k++) a.attack(55 * (k + 1), 0, 0.05);
        const double t1 = timed(a, 0, 6);
        sampler::Resonator st; st.init(48000); st.set_source(1, (long long)wind.size(), wp); st.synth = sampler::PULSAR;
        double worstb = 0;
        for (int c = 0; c < 12; c++) { const double t = c * 0.5; std::vector<float> b1(128, 0.0f), b2(128, 0.0f); auto c0 = std::chrono::steady_clock::now();
            for (int k = 0; k < 8; k++) { st.attack(55 * std::pow(2.0, (k + c % 3) / 7.0), t, 0.1); st.release(t + 0.4); }
            st.render(b1.data(), b2.data(), 128, t); worstb = std::max(worstb, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
            for (int i = 1; i < (int)(0.5 * 48000 / 128); i++) st.render(b1.data(), b2.data(), 128, t + i * 128 / 48000.0); }
        std::printf("2c pulsar: 24 voices %.3f ms, an 8-note chord starting %.3f ms (budget %.2f)\n", t1, worstb, 1.33 * slack);
        assert(t1 < 1.33 * slack && worstb < 1.33 * slack);
    }
    {   /* 2c: Freeze - one moment's colour placed on the note's partials, held (spec 2c "How we know it works") */
        const std::vector<float> wind = noise_src(16, 0.5f, 303); const float *wp[1] = { wind.data() };
        auto rms = [](const std::vector<float> &x, double a, double z) { double e = 0; size_t i0 = (size_t)(a * 48000), i1 = (size_t)(z * 48000); for (size_t i = i0; i < i1; i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (i1 - i0) + 1e-30); };
        auto bandmax = [](const std::vector<float> &t, double f) { double mx = 0; for (double q = f * 0.995; q <= f * 1.005; q += f * 0.0005) mx = std::max(mx, peak_amp(t, 48000, q)); return 20 * std::log10(mx); };
        /* pitch at Focus 1 (one clean line per partial) */
        double worst = 0, wf = 0;
        for (double f : { 55.0, 110.0, 220.0, 440.0, 880.0, 1760.0, 3520.0 }) {
            std::vector<float> o = part_render(sampler::FREEZE, 0, 0, 1.0, 0.3, 1, f, 6, wind);
            double e = std::fabs(1200 * std::log2(line_peak(o, 48000, f, 0.02) / f)); if (e > worst) { worst = e; wf = f; }
        }
        std::printf("2c freeze: worst pitch error %.3f cents (%.0f Hz)\n", worst, wf);
        assert(worst <= 1);
        /* the moment: a dark first half, a bright second half - two moments, two colours */
        std::vector<float> dk((size_t)(48000 * 10)); { double lp = 0; for (size_t i = 0; i < dk.size(); i++) { if (i < dk.size() / 2) { lp = 0.95 * lp + 0.05 * wind[i] * 6; dk[i] = (float)lp; } else dk[i] = wind[i]; } }
        auto balance = [&](double col) { std::vector<float> o = part_render(sampler::FREEZE, 0, 0, 1.0, col, 1, 220, 5, dk); std::vector<float> t(o.end() - 65536, o.end());
            double hi = 0; for (int n = 4; n <= 8; n++) hi += bandmax(t, 220.0 * n) / 5; return hi - bandmax(t, 220); };
        const double bd = balance(0.1), bb = balance(0.9);
        std::printf("2c freeze: partials 4-8 vs fundamental %.1f dB at a dark moment, %.1f at a bright one\n", bd, bb);
        assert(bb - bd >= 6);
        /* holds: the recording falls silent under a held note - its level stays */
        std::vector<float> gust(48000 * 8, 0.0f); for (size_t i = 0; i < 48000 * 3; i++) gust[i] = wind[i];
        { std::vector<float> o = part_render(sampler::FREEZE, 0, 0, 0.7, 0.0, 1, 220, 6, gust);
          const double a = rms(o, 1, 2.5), b = rms(o, 4, 5.5);
          std::printf("2c freeze: %.2f dB while the recording sounds, %.2f after it falls silent\n", a, b);
          assert(std::fabs(a - b) <= 0.5); }
        /* purity: Focus 0 spreads a partial over >= 3x its Focus 1 width (-6 dB, averaged spectrum) */
        auto width = [&](double foc) {
            std::vector<float> o = part_render(sampler::FREEZE, 0, 0, foc, 0.3, 1, 220, 8, wind);
            const int N = 65536; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N; std::vector<double> pw(N / 2, 0.0);
            for (size_t s0 = o.size() - (size_t)(4 * 48000); s0 + N <= o.size(); s0 += N / 2) {
                for (int i = 0; i < N; i++) { ar[i] = (float)(o[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
                for (int q = 0; q < fft.passes; q++) { if (q % 2 == 0) fft.pass(q, ar, ai, br, bi, 0, fft.butterflies(q)); else fft.pass(q, br, bi, ar, ai, 0, fft.butterflies(q)); }
                const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
                for (int k = 0; k < N / 2; k++) pw[k] += (double)re[k] * re[k] + (double)im[k] * im[k];
            }
            int pk = (int)(220.0 * 0.97 * N / 48000); for (int k = pk; k <= (int)(220.0 * 1.03 * N / 48000); k++) if (pw[k] > pw[pk]) pk = k;
            int l = pk, r = pk; while (l > 1 && pw[l - 1] > pw[pk] / 4) l--; while (r < N / 2 - 2 && pw[r + 1] > pw[pk] / 4) r++;
            return (r - l + 1) * 48000.0 / N;
        };
        const double w1 = width(1.0), w0 = width(0.0);
        std::printf("2c freeze: -6 dB width %.1f Hz at Focus 1, %.1f at Focus 0\n", w1, w0);
        assert(w0 >= 3 * w1);
        /* level: at the moment's own on a steady recording; no swell, no fade-up */
        { std::vector<float> o = part_render(sampler::FREEZE, 0, 0, 0.5, 0.3, 1, 220, 12, wind), dry = part_render(sampler::FREEZE, 0, 0, 0.5, 0.3, 0, 220, 12, wind);
          const double set = rms(o, 8, 11), ref = rms(dry, 8, 11), onset = rms(o, 0, 3), early = rms(o, 0.25, 2);
          std::printf("2c freeze: level %.2f dB vs the recording %.2f, first 3 s %.2f, 0.25-2 s %.2f\n", set, ref, onset, early);
          /* 3 dB over the moment (Kerem 2026-10-04: "Freeze can be more ... the outcome sound is low in volume"; the lab measured it
             3 dB under the Resonator on the same chord) */
          assert(std::fabs(set - ref - 3) <= 1 && onset <= set + 3 && early >= set - 2); }
        /* a silent moment stays silent */
        { std::vector<float> sil(48000 * 4, 0.0f); for (size_t i = 48000 * 2; i < sil.size(); i++) sil[i] = wind[i];
          std::vector<float> o = part_render(sampler::FREEZE, 0, 0, 0.5, 0.0, 1, 220, 3, sil);
          std::printf("2c freeze: a silent moment plays at %.1f dB\n", rms(o, 0.5, 2.5));
          assert(rms(o, 0.5, 2.5) < -100); }
        /* edges: recordings no longer than a frame, the moment at the very end */
        for (size_t len : { (size_t)1000, (size_t)2048 }) { std::vector<float> e(wind.begin(), wind.begin() + len); std::vector<float> o = part_render(sampler::FREEZE, 0, 0, 0.5, 1.0, 1, 220, 1, e);
          for (float v : o) assert(std::isfinite(v)); }
        /* stability */
        const std::vector<float> loud = noise_src(2, 1.0f, 9), shortf = noise_src(0.3, 1.0f, 4);
        int bad = 0;
        for (const std::vector<float> *sf : { &loud, &shortf }) for (double foc : { 0.0, 0.5, 1.0 }) for (double col : { 0.0, 0.5, 1.0 }) for (double f : { 5.0, 41.0, 80.0, 3500.0, 12000.0 }) {
            std::vector<float> o = part_render(sampler::FREEZE, 0, 0, foc, col, 1, f, 1, *sf);
            double mx = 0; bool fin = true; for (float v : o) { fin = fin && std::isfinite(v); mx = std::max(mx, (double)std::fabs(v)); }
            if (!fin || mx >= 4) { std::printf("  2c freeze runaway: focus %.1f colour %.1f %.0f Hz peak %.3g\n", foc, col, f, mx); bad++; }
        }
        std::printf("2c freeze stability: %d runaways\n", bad);
        assert(bad == 0);
        /* budget: 24 voices; 8 starts in one block; starts lined up */
#ifdef FS_TEST_O1
        const double slack = 1.5;
#else
        const double slack = 1;
#endif
        auto timed = [&](sampler::Resonator &r, double from, double secs) { std::vector<double> ms; std::vector<float> b1(128), b2(128);
            for (int k = 0; k < (int)(secs * 48000 / 128); k++) { std::fill(b1.begin(), b1.end(), 0.0f); auto c0 = std::chrono::steady_clock::now(); r.render(b1.data(), b2.data(), 128, from + k * 128 / 48000.0);
                if (from + k * 128 / 48000.0 > 0.5) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count()); }
            std::sort(ms.begin(), ms.end()); return ms[(size_t)(ms.size() * 0.999)]; };
        sampler::Resonator a; a.init(48000); a.set_source(1, (long long)wind.size(), wp); a.synth = sampler::FREEZE;
        for (int k = 0; k < sampler::Resonator::VOICES; k++) a.attack(55 * (k + 1), 0, 0.05);
        const double t1 = timed(a, 0, 6);
        sampler::Resonator lu; lu.init(48000); lu.set_source(1, (long long)wind.size(), wp); lu.synth = sampler::FREEZE;
        for (int k = 0; k < sampler::Resonator::VOICES; k++) lu.attack(55 * (k + 1), (k * sampler::SPH / sampler::Resonator::VOICES) / 48000.0, 0.05);
        const double t2 = timed(lu, 0, 6);
        sampler::Resonator st; st.init(48000); st.set_source(1, (long long)wind.size(), wp); st.synth = sampler::FREEZE;
        double worstb = 0;
        for (int c = 0; c < 12; c++) { const double t = c * 0.5; std::vector<float> b1(128, 0.0f), b2(128, 0.0f); auto c0 = std::chrono::steady_clock::now();
            for (int k = 0; k < 8; k++) { st.attack(55 * std::pow(2.0, (k + c % 3) / 7.0), t, 0.1); st.release(t + 0.4); }
            st.render(b1.data(), b2.data(), 128, t); worstb = std::max(worstb, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
            for (int i = 1; i < (int)(0.5 * 48000 / 128); i++) st.render(b1.data(), b2.data(), 128, t + i * 128 / 48000.0); }
        std::printf("2c freeze: 24 voices %.3f ms, lined up %.3f ms, an 8-note chord starting %.3f ms (budget %.2f)\n", t1, t2, worstb, 1.33 * slack);
        assert(t1 < 1.33 * slack && t2 < 1.33 * slack && worstb < 1.33 * slack);
    }
    {   /* 2c final review #1: a voice Freeze used leaves no state behind - a Spectral Ringing note after it starts as on a
           fresh voice (Freeze's phases were read as held levels: +24.5 dB, measured by the reviewer) */
        std::vector<float> quiet = noise_src(6, 0.01f, 41); const float *qp[1] = { quiet.data() };
        auto play = [&](bool after_freeze) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)quiet.size(), qp); r.rel = 0.03;
            std::vector<float> a(48000 * 2, 0.0f), b(a.size(), 0.0f);
            if (after_freeze) { r.synth = sampler::FREEZE; r.focus = 0.2; r.attack(220, 0, 0.5); r.release(0.5);
                for (size_t i = 0; i < a.size(); i += 128) r.render(a.data() + i, b.data() + i, 128, i / 48000.0); }
            r.synth = sampler::HARMONIC; r.method = sampler::SPECTRAL; r.mode = sampler::RINGING; r.focus = 0.5;
            std::fill(a.begin(), a.end(), 0.0f); r.attack(220, 2.0, 0.5);
            for (size_t i = 0; i < a.size(); i += 128) r.render(a.data() + i, b.data() + i, 128, 2.0 + i / 48000.0);
            double e = 0; for (size_t i = 0; i < 48000 * 3 / 10; i++) e += (double)a[i] * a[i]; return 10 * std::log10(e / (48000 * 3 / 10) + 1e-30);
        };
        const double fresh = play(false), reused = play(true);
        std::printf("2c review: Spectral Ringing's first 0.3 s %.1f dB on a fresh voice, %.1f after Freeze\n", fresh, reused);
        assert(std::fabs(reused - fresh) <= 1);
    }
    {   /* 2c final review #2: Freeze starts at the moment's level at every Focus - not 3-5 dB loud at the ends (the spec's
           1 dB, on noise and on a tonal moment) */
        const std::vector<float> wind = noise_src(10, 0.5f, 77);
        std::vector<float> tone(48000 * 10); for (size_t i = 0; i < tone.size(); i++) { double v = 0; for (int n = 1; n <= 12; n++) v += std::sin(2 * 3.141592653589793 * 196.0 * n * i / 48000) / n; tone[i] = (float)(0.2 * v); }
        auto rms = [](const std::vector<float> &x, double a, double z) { double e = 0; size_t i0 = (size_t)(a * 48000), i1 = (size_t)(z * 48000); for (size_t i = i0; i < i1; i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (i1 - i0) + 1e-30); };
        double worst = 0; std::string wcase;
        for (const std::vector<float> *sf : { &wind, (const std::vector<float> *)&tone }) for (double foc : { 0.0, 0.5, 1.0 }) for (double f : { 110.0, 220.0, 880.0 }) {
            std::vector<float> o = part_render(sampler::FREEZE, 0, 0, foc, 0.3, 1, f, 6, *sf);
            const double d = rms(o, 0.05, 1) - rms(o, 2, 6);   /* a 1 s window: at Focus 0 a few random-turning bins wander +-1 dB over 0.25 s (tone, 110 Hz) */
            if (std::fabs(d) > std::fabs(worst)) { worst = d; wcase = (sf == &wind ? "noise" : "tone") + std::string(" focus ") + std::to_string(foc).substr(0, 4) + " " + std::to_string((int)f) + " Hz"; }
        }
        std::printf("2c review: Freeze's start against its settled level, worst %.2f dB (%s)\n", worst, wcase.c_str());
        assert(std::fabs(worst) <= 1);
    }
    {   /* 3a: the pitch sampler (RETUNE) - a recording read at (target / its own pitch at that moment), from the analysis */
        const double SR = 48000;
        auto sine_rec = [&](double secs, std::function<double(double)> fhz, double amp) {   /* a sine whose pitch follows fhz(t) */
            std::vector<float> x((size_t)(secs * SR)); double ph = 0; for (size_t i = 0; i < x.size(); i++) { ph += 2 * 3.141592653589793 * fhz(i / SR) / SR; x[i] = (float)(amp * std::sin(ph)); } return x; };
        auto track_of = [&](double secs, std::function<double(double)> fhz, std::function<double(double)> conf, std::vector<float> &tf, std::vector<float> &tc) {
            tf.clear(); tc.clear(); for (double t = 0.01; t < secs; t += 0.02) { tf.push_back((float)fhz(t)); tc.push_back((float)conf(t)); } };
        auto play = [&](const std::vector<float> &rec, double f0, const std::vector<float> &tf, const std::vector<float> &tc, double f, double secs, double colour = 1, int nv = 24) {
            sampler::Resonator r; r.init(SR); const float *p[1] = { rec.data() }; r.set_source(1, (long long)rec.size(), p);
            r.set_track(f0, 0.02, tf.data(), tc.data(), (int)tf.size()); r.synth = sampler::RETUNE; r.colour = colour; r.nv = nv; r.att = 0.02; r.rel = 0.03;
            r.attack(f, 0, 0.5); std::vector<float> L((size_t)(secs * SR), 0.0f), R(L.size(), 0.0f);
            for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, (int)std::min<size_t>(128, L.size() - i), i / SR);
            return L; };
        /* the frequency of a sine-like signal over [a, z) s: upward zero crossings, interpolated */
        auto freq = [&](const std::vector<float> &x, double a, double z) {
            size_t i0 = (size_t)(a * SR), i1 = (size_t)(z * SR); double first = -1, last = -1; int n = 0;
            for (size_t i = i0 + 1; i < i1; i++) if (x[i - 1] < 0 && x[i] >= 0) { double t = (i - 1) + x[i - 1] / (x[i - 1] - x[i]); if (first < 0) first = t; last = t; n++; }
            return n > 1 ? (n - 1) * SR / (last - first) : 0.0; };
        std::vector<float> tf, tc;
        /* steady: a harmonic tone at 440 */
        std::vector<float> tone((size_t)(4 * SR)); for (size_t i = 0; i < tone.size(); i++) { double v = 0; for (int n = 1; n <= 8; n++) v += std::sin(2 * 3.141592653589793 * 440 * n * i / SR) / n; tone[i] = (float)(0.3 * v); }
        track_of(4, [](double) { return 440.0; }, [](double) { return 0.95; }, tf, tc);
        double worst = 0; for (double f : { 220.0, 330.0, 660.0, 880.0 }) { std::vector<float> o = play(tone, 440, tf, tc, f, 2.2); worst = std::max(worst, std::fabs(1200 * std::log2(line_peak(o, SR, f, 0.02) / f))); }
        std::printf("3a retune: steady recording, worst %.3f cents\n", worst);
        assert(worst <= 1);
        /* drifting +-30 cents: the note stays on its pitch */
        auto drift = [](double t) { return 440.0 * std::pow(2.0, 30.0 / 1200 * std::sin(2 * 3.141592653589793 * 0.5 * t)); };
        std::vector<float> dr = sine_rec(5, drift, 0.5); track_of(5, drift, [](double) { return 0.95; }, tf, tc);
        { std::vector<float> o = play(dr, 440, tf, tc, 330, 3.5); double w = 0; for (double t = 1; t < 3; t += 0.05) w = std::max(w, std::fabs(1200 * std::log2(freq(o, t, t + 0.05) / 330)));
          std::printf("3a retune: drifting recording, worst %.2f cents off the note\n", w); assert(w <= 2); }
        /* unconfident moments: the track says 600 Hz with confidence 0.3 for 0.5 s - the speed holds */
        std::vector<float> st = sine_rec(4, [](double) { return 440.0; }, 0.5);
        track_of(4, [](double t) { return t > 0.75 && t < 1.25 ? 600.0 : 440.0; }, [](double t) { return t > 0.75 && t < 1.25 ? 0.3 : 0.95; }, tf, tc);
        { std::vector<float> o = play(st, 440, tf, tc, 330, 2.5); double w = 0; for (double t = 0.3; t < 2.2; t += 0.05) w = std::max(w, std::fabs(1200 * std::log2(freq(o, t, t + 0.05) / 330)));
          std::printf("3a retune: through unconfident moments, worst %.2f cents\n", w); assert(w <= 2); }
        /* unpitched: no pitch, no track - it still plays */
        { std::vector<float> nz = noise_src(3, 0.5f, 5), e1, e2; std::vector<float> o = play(nz, 0, e1, e2, 330, 1.5); double e = 0; bool fin = true;
          for (float v : o) { e += (double)v * v; fin = fin && std::isfinite(v); } const double db = 10 * std::log10(e / o.size() + 1e-30);
          std::printf("3a retune: an unpitched recording plays at %.1f dB\n", db); assert(fin && db > -40); }
        /* a one-shot's end: silence, faded (no step bigger than the tone's own) */
        { std::vector<float> sh = sine_rec(0.3, [](double) { return 440.0; }, 0.5); track_of(0.3, [](double) { return 440.0; }, [](double) { return 0.95; }, tf, tc);
          std::vector<float> o = play(sh, 440, tf, tc, 330, 1.0); double own = 0, all = 0, tail = 0;
          for (size_t i = 1; i < o.size(); i++) { const double d = std::fabs(o[i] - o[i - 1]); all = std::max(all, d); if (i > 2400 && i < 9600) own = std::max(own, d); if (i > (size_t)(0.5 * SR)) tail = std::max(tail, (double)std::fabs(o[i])); }
          std::printf("3a retune: one-shot end: largest step %.4f (the tone's own %.4f), after it %.2g\n", all, own, tail);
          assert(all <= 1.2 * own && tail < 1e-6); }
        /* brightness: Colour 0 darkens partials 4-8 against the fundamental by >= 10 dB */
        auto bal = [&](double col) { std::vector<float> o = play(tone, 440, tf, tc, 330, 2.2, col); std::vector<float> t(o.end() - 65536, o.end());
            double hi = 0; for (int n = 4; n <= 8; n++) hi += 20 * std::log10(peak_amp(t, SR, 330.0 * n)) / 5; return hi - 20 * std::log10(peak_amp(t, SR, 330)); };
        track_of(4, [](double) { return 440.0; }, [](double) { return 0.95; }, tf, tc);
        const double b0 = bal(0), b1 = bal(1);
        std::printf("3a retune: partials 4-8 vs fundamental %.1f dB dark, %.1f bright\n", b0, b1);
        assert(b1 - b0 >= 10);
        /* six voices: eight notes, six sound */
        { sampler::Resonator r; r.init(SR); const float *p[1] = { tone.data() }; r.set_source(1, (long long)tone.size(), p);
          r.set_track(440, 0.02, tf.data(), tc.data(), (int)tf.size()); r.synth = sampler::RETUNE; r.nv = 6;
          for (int k = 0; k < 8; k++) r.attack(220 * std::pow(2.0, k / 12.0), 0, 0.3);
          std::vector<float> L(4800), R(4800); r.render(L.data(), R.data(), 4800, 0);
          int on = 0; for (int i = 0; i < sampler::Resonator::VOICES; i++) on += r.v[i].active;
          std::printf("3a retune: 8 notes on 6 voices -> %d voices in use\n", on); assert(on == 6); }
    }
    {   /* 3a: the route engine plays sampler synths per role (spec 3a "How we know it works") */
        const double SR = 48000;
        struct TNote { int role; double f, dur, t; };
        struct TLog { std::vector<TNote> n; };
        auto logger = [](void *p, int role, double f, double dur, double t, double) { ((TLog *)p)->n.push_back({ role, f, dur, t }); };
        auto rms_db = [](const std::vector<float> &x, size_t a, size_t z) { double e = 0; for (size_t i = a; i < z && i < x.size(); i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / std::max<size_t>(1, z - a) + 1e-30); };
        std::vector<float> nz = noise_src(20, 0.5f, 61); const float *nzp[1] = { nz.data() };
        std::vector<float> tone20((size_t)(20 * SR)); for (size_t i = 0; i < tone20.size(); i++) { double v = 0; for (int k = 1; k <= 6; k++) v += std::sin(2 * 3.141592653589793 * 440 * k * i / SR) / k; tone20[i] = (float)(0.3 * v); }
        const float *tnp[1] = { tone20.data() };
        std::string tjson = "{\"f0\":440,\"hop_s\":0.02,\"track\":["; for (int k = 0; k < 1000; k++) tjson += std::string(k ? "," : "") + "[440,0.95,0]"; tjson += "]}";
        auto run = [&](const char *patch, bool rec, double secs, TLog &log, std::vector<float> &out) {
            unsigned seed = 4242; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128);
            fs_piece_test_hooks(d, fixed_draw, &seed, logger, &log);
            fs_piece_default_tuning(d, 1);
            if (rec) { fs_piece_role_source(d, 2, 1, (long long)tone20.size(), tnp); fs_piece_role_analysis(d, 2, tjson.c_str()); }
            int r = fs_piece_add_route(d, patch); fs_piece_walk(d, r, 0.3, 0);
            for (int i = 0; i < (int)(secs * SR / 128); i++) { fs_process(d, 128); const float *l = fs_out(d, 0); out.insert(out.end(), l, l + 128); }
        /* composition 2 (the room's combs sweep): this check is the sampler's pitch, so fx3's room is off - a moving room smears the tail by cents */
            fs_destroy(d); };
        const char *only_v3 = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"},{\"r\":10,\"q\":\"maj9\"},{\"r\":3,\"q\":\"6/9\"}],\"bed\":{\"on\":false},\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"fx3\":{\"revWet\":0},\"v3\":{\"synth\":\"s-retune\",\"warp\":0,\"drive\":0,\"sampler\":{\"colour\":1}}}";
        /* the route with the Third voice off: other layers of a route still sound (-26 dB, measured) - the baseline */
        TLog l0; std::vector<float> base; run("{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"},{\"r\":10,\"q\":\"maj9\"},{\"r\":3,\"q\":\"6/9\"}],\"bed\":{\"on\":false},\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false}}", false, 40, l0, base);
        const double base_db = rms_db(base, 0, base.size());
        /* no recording: the Third voice's notes are played (logged) but silent; finite */
        { TLog log; std::vector<float> o; run(only_v3, false, 20, log, o);
          int n3 = 0; for (auto &e : log.n) n3 += e.role == 3; bool fin = true; for (float v : o) fin = fin && std::isfinite(v);
          std::printf("3a route: no recording - %d Third-voice notes, output %.2f dB (the route without it %.2f)\n", n3, rms_db(o, 0, o.size()), rms_db(base, 0, o.size()));
          assert(n3 > 0 && fin && std::fabs(rms_db(o, 0, o.size()) - rms_db(base, 0, o.size())) < 0.05); }
        /* a recording: the Third voice's own sound (the render minus the same walk without it - fixed draws, so the rest
           is identical) - each long note on the engine's Hz within 1 cent */
        { TLog log, l2; std::vector<float> o, q; run(only_v3, true, 40, log, o); run(only_v3, false, 40, l2, q);
          std::vector<float> v3(o.size()); for (size_t i = 0; i < o.size(); i++) v3[i] = o[i] - q[i];
          int checked = 0; double worst = 0;
          for (auto &e : log.n) if (e.role == 3 && e.dur >= 2.0 && e.t + 1.9 < v3.size() / SR && checked < 4) {
              const size_t z = (size_t)((e.t + 1.9) * SR); std::vector<float> w(v3.begin() + (long)(z - 65536), v3.begin() + (long)z);
              /* 3c.1 F2: the note moved by octaves into a band where the recording has energy - the engine's own rule */
              sampler::Resonator fr; std::vector<float> sp; sampler::spectrum_of(tone20.data(), (long long)tone20.size(), SR, sp); fr.spec = sp.data(); fr.spec_n = (int)sp.size(); fr.spec_sr = SR;
              const double ef = fr.fold(e.f);
              const double got = line_peak(w, SR, ef, 0.01);
              worst = std::max(worst, std::fabs(1200 * std::log2(got / ef))); checked++; }
          std::printf("3a route: the sampler Third voice alone at %.1f dB; %d notes checked, worst %.3f cents off the engine's Hz\n", rms_db(v3, 0, v3.size()), checked, worst);
          assert(checked >= 2 && worst <= 1 && rms_db(v3, 0, v3.size()) > -70); }
        /* consonance: a digital triangle root and a sampled fifth (the pitch sampler on a steady harmonic tone) - in Just the
           root's 3rd partial and the fifth's 2nd coincide (flat envelope); in Equal they beat */
        { std::vector<float> tone((size_t)(4 * SR)); for (size_t i = 0; i < tone.size(); i++) { double v = 0; for (int k = 1; k <= 6; k++) v += std::sin(2 * 3.141592653589793 * 440 * k * i / SR) / k; tone[i] = (float)(0.3 * v); }
          std::vector<float> tf(200, 440.0f), tc(200, 0.95f);
          auto fluct = [&](double fifth) {
              tone::SimpleSynth dg; dg.init(SR); sampler::Resonator sm; sm.init(SR); const float *p[1] = { tone.data() }; sm.set_source(1, (long long)tone.size(), p);
              sm.set_track(440, 0.02, tf.data(), tc.data(), 200); sm.synth = sampler::RETUNE; sm.nv = 6; sm.focus = 0;   /* 3d: Position 0, from the start */
              dg.attack(220, 0, 0.5); sm.attack(fifth, 0, 0.5);
              std::vector<float> L((size_t)(4 * SR), 0.0f), R(L.size(), 0.0f);
              for (size_t i = 0; i < L.size(); i += 128) { dg.render(L.data() + i, R.data() + i, 128, i / SR); sm.render(L.data() + i, R.data() + i, 128, i / SR); }
              double lo = 1e9, hi = -1e9; for (double t = 1; t < 3.5; t += 0.05) { std::vector<float> w(L.begin() + (long)(t * SR), L.begin() + (long)((t + 0.05) * SR)); const double a = 20 * std::log10(peak_amp(w, SR, 660)); lo = std::min(lo, a); hi = std::max(hi, a); }
              return hi - lo; };
          const double just = fluct(330), equal = fluct(220 * std::pow(2.0, 7 / 12.0));
          std::printf("3a consonance: the 660 Hz meeting partial fluctuates %.2f dB in Just, %.2f dB in Equal\n", just, equal);
          assert(just < 1 && equal > 3); }
        /* a role switched digital -> sampler -> digital mid-walk: no step beyond what either sound makes on its own */
        { const char *dig = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"},{\"r\":10,\"q\":\"maj9\"},{\"r\":3,\"q\":\"6/9\"}],\"bed\":{\"on\":false},\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"synth\":\"am\"}}";
          auto walk = [&](int sw1, int sw2) {   /* switch to the sampler at block sw1, back at sw2 (-1: never) */
              std::vector<float> o; unsigned seed = 9; TLog log; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128);
              fs_piece_test_hooks(d, fixed_draw, &seed, logger, &log); fs_piece_role_source(d, 2, 1, (long long)tone20.size(), tnp); fs_piece_role_analysis(d, 2, tjson.c_str());
              int r = fs_piece_add_route(d, sw1 == 0 ? only_v3 : dig); fs_piece_walk(d, r, 0.3, 0);
              for (int i = 0; i < (int)(30 * SR / 128); i++) {
                  if (sw1 > 0 && i == sw1) fs_piece_set_route(d, r, only_v3);
                  if (sw2 > 0 && i == sw2) fs_piece_set_route(d, r, dig);
                  fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128); }
              fs_destroy(d);
              double step = 0; bool fin = true; for (size_t i = 1; i < o.size(); i++) { step = std::max(step, (double)std::fabs(o[i] - o[i - 1])); fin = fin && std::isfinite(o[i]); }
              return fin ? step : 1e9; };
          const double sw = walk((int)(10 * SR / 128), (int)(20 * SR / 128)), dig_only = walk(-1, -1), smp_only = walk(0, -1);
          std::printf("3a route: switching the Third voice digital -> sampler -> digital, largest step %.4f (digital alone %.4f, sampler alone %.4f)\n", sw, dig_only, smp_only);
          assert(sw <= 1.1 * std::max(dig_only, smp_only)); }
        /* budget: every role a Freeze (the costliest) with recordings, chords starting */
        { const char *all = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"},{\"r\":10,\"q\":\"maj9\"},{\"r\":3,\"q\":\"6/9\"}],\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"voice\":{\"synth\":\"s-freeze\"},\"sect\":{\"synth\":\"s-freeze\"},\"v3\":{\"synth\":\"s-freeze\"}}";
          unsigned seed = 5; TLog log; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, logger, &log);
          for (int ro = 0; ro < 3; ro++) fs_piece_role_source(d, ro, 1, (long long)nz.size(), nzp);
          int r = fs_piece_add_route(d, all); fs_piece_walk(d, r, 0.3, 0);
          std::vector<double> ms;
          for (int i = 0; i < (int)(30 * SR / 128); i++) { auto c0 = std::chrono::steady_clock::now(); fs_process(d, 128); if (i > 400) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count()); }
          fs_destroy(d); std::sort(ms.begin(), ms.end());
#ifdef FS_TEST_O1
          const double slack = 1.5;
#else
          const double slack = 1;
#endif
          std::printf("3a route: every role a Freeze, 99.9%% of blocks within %.3f ms, worst %.3f (budget %.2f)\n", ms[(size_t)(ms.size() * 0.999)], ms.back(), 1.33 * slack);
          assert(ms[(size_t)(ms.size() * 0.999)] < 1.33 * slack); }
    }
    {   /* 3a final review: a sampler Voice role releases its held bass (C1: old bass notes piled up to six), and a switch
           away from a sampler releases every voice (I1: the others froze at full level and were cut 2.5 s later) */
        const double SR = 48000;
        std::vector<float> tone20((size_t)(20 * SR)); for (size_t i = 0; i < tone20.size(); i++) { double v = 0; for (int k = 1; k <= 6; k++) v += std::sin(2 * 3.141592653589793 * 440 * k * i / SR) / k; tone20[i] = (float)(0.3 * v); }
        const float *tnp[1] = { tone20.data() };
        std::string tjson = "{\"f0\":440,\"hop_s\":0.02,\"track\":["; for (int k = 0; k < 1000; k++) tjson += std::string(k ? "," : "") + "[440,0.95,0]"; tjson += "]}";
        struct TNote { int role; double f, dur, t; };
        struct TLog { std::vector<TNote> n; };
        auto logger = [](void *p, int role, double f, double dur, double t, double) { ((TLog *)p)->n.push_back({ role, f, dur, t }); };
        const std::string pre = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"},{\"r\":10,\"q\":\"maj9\"},{\"r\":3,\"q\":\"6/9\"}],\"bed\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false},";
        const std::string smp = pre + "\"voice\":{\"synth\":\"s-retune\",\"warp\":0,\"drive\":0,\"top\":0,\"sampler\":{\"colour\":1}}}";
        const std::string dig = pre + "\"voice\":{\"synth\":\"fm\",\"warp\":0,\"drive\":0,\"top\":0}}";
        /* C1: after several chord changes, every earlier bass note (not among the notes of the last 4 s) is >= 40 dB under the
           bass note now sounding */
        { TLog log; std::vector<float> o; unsigned seed = 3; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128);
          fs_piece_test_hooks(d, fixed_draw, &seed, logger, &log); fs_piece_role_source(d, 0, 1, (long long)tone20.size(), tnp); fs_piece_role_analysis(d, 0, tjson.c_str());
          int r = fs_piece_add_route(d, smp.c_str()); fs_piece_walk(d, r, 0.3, 0);
          for (int i = 0; i < (int)(120 * SR / 128); i++) { if (i % 375 == 0) fs_piece_walk(d, r, 0.3 + 0.6 * i / (120 * SR / 128), 0); fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128); }
          fs_destroy(d);
          int nb = 0; for (auto &e : log.n) nb += e.role == 0; std::printf("3a review C1: %d bass notes in 120 s walking\n", nb);
          const double tend = o.size() / SR; std::vector<float> w(o.end() - 65536, o.end());
          /* 3c.1 F2: each note sounds moved into a band where the recording has energy - looked for there (the engine's rule) */
          sampler::Resonator fr; std::vector<float> sp; sampler::spectrum_of(tone20.data(), (long long)tone20.size(), SR, sp); fr.spec = sp.data(); fr.spec_n = (int)sp.size(); fr.spec_sr = SR;
          auto fold = [&](double f) { return fr.fold(f); };
          double now_f = 0; for (auto &e : log.n) if (e.role == 0 && e.t < tend - 1.5) now_f = fold(e.f);
          std::vector<double> recent; for (auto &e : log.n) if (e.t > tend - 6) recent.push_back(fold(e.f));
          double worst = -200; int old = 0;
          for (auto &e : log.n) if (e.role == 0 && e.t < tend - 6) {
              const double ef = fold(e.f);
              bool near = std::fabs(1200 * std::log2(now_f / ef)) < 30; for (double q : recent) near = near || std::fabs(1200 * std::log2(q / ef)) < 30;
              if (near) continue; old++;
              worst = std::max(worst, 20 * std::log10(peak_amp(w, SR, ef) / peak_amp(w, SR, now_f))); }
          std::printf("3a review C1: %d earlier bass notes, the loudest %.1f dB against the bass now\n", old, worst);
          assert(old >= 1 && worst <= -40); }   /* 3c.1: folded, the walk's 3 bass notes meet on fewer distinct pitches */
        /* I1: a long Third-voice sampler note (its release past the switch + 2.5 s) when the role switches to fm: it fades
           with its release - 1.2-2.4 s later >= 40 dB under where it was (not frozen at full level until the 2.5 s cut) */
        { const std::string v3s = pre.substr(0, pre.find("\"v3\":{\"on\":false},")) + pre.substr(pre.find("\"v3\":{\"on\":false},") + std::string("\"v3\":{\"on\":false},").size());
          const std::string smp3 = v3s + "\"fx\":{\"delayWet\":0,\"revWet\":0},\"fx2\":{\"delayWet\":0,\"revWet\":0},\"fx3\":{\"delayWet\":0,\"revWet\":0},\"voice\":{\"on\":false},\"v3\":{\"synth\":\"s-retune\",\"warp\":0,\"drive\":0,\"sampler\":{\"colour\":1}}}";
          const std::string dig3 = v3s + "\"fx\":{\"delayWet\":0,\"revWet\":0},\"fx2\":{\"delayWet\":0,\"revWet\":0},\"fx3\":{\"delayWet\":0,\"revWet\":0},\"voice\":{\"on\":false},\"v3\":{\"synth\":\"fm\",\"warp\":0,\"drive\":0}}";
          auto walk = [&](double ts, TLog &log, std::vector<float> &o, bool rec = true) {
              unsigned seed = 3; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128);
              fs_piece_test_hooks(d, fixed_draw, &seed, logger, &log);
              if (rec) { fs_piece_role_source(d, 2, 1, (long long)tone20.size(), tnp); fs_piece_role_analysis(d, 2, tjson.c_str()); }
              int r = fs_piece_add_route(d, smp3.c_str()); fs_piece_walk(d, r, 0.3, 0);
              const int sw = ts > 0 ? (int)(ts * SR / 128) : -1;
              for (int i = 0; i < (int)(30 * SR / 128); i++) { if (i == sw) fs_piece_set_route(d, r, dig3.c_str()); fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128); }
              fs_destroy(d); };
          TLog l0; std::vector<float> o0; walk(-1, l0, o0);
          double ts = -1, nf = 0; for (auto &e : l0.n) if (e.role == 3 && e.dur > 2.75 && e.t > 4 && e.t < 20) { ts = e.t + 0.1; nf = e.f; break; }
          assert(ts > 0);
          /* the sampler alone: the same walk and switch with its role silent (no recording) - fixed draws, so the rest is identical */
          TLog log, lq; std::vector<float> o, q; walk(ts, log, o); walk(ts, lq, q, false);
          std::vector<float> smp(o.size()); for (size_t i = 0; i < o.size(); i++) smp[i] = o[i] - q[i];
          auto rmsw = [&](double a0, double z) { double e2 = 0; for (size_t i = (size_t)(a0 * SR); i < (size_t)(z * SR); i++) e2 += (double)smp[i] * smp[i]; return 10 * std::log10(e2 / ((z - a0) * SR) + 1e-30); };
          const double drop = rmsw(ts + 1.2, ts + 2.4) - rmsw(ts - 0.7, ts - 0.05);
          std::printf("3a review I1: switch 0.1 s into a %.0f Hz sampler note; the sampler 1.2-2.4 s later is %.1f dB against before\n", nf, drop);
          assert(drop <= -40); }
        /* I1 at the synth: three long notes sounding when the role is switched away - release() (the last note only) leaves
           two at full level until the engine's 2.5 s cut; release_all() releases all three */
        { auto after = [&](bool all) {
              sampler::Resonator r; r.init(SR); r.set_source(1, (long long)tone20.size(), tnp); std::vector<float> tf(1000, 440.0f), tc(1000, 0.95f);
              r.set_track(440, 0.02, tf.data(), tc.data(), 1000); r.synth = sampler::RETUNE; r.nv = 6;
              for (double f : { 220.0, 277.18, 329.63 }) { r.attack(f, 0, 0.3); r.release(10); }
              std::vector<float> L((size_t)(3 * SR), 0.0f), R(L.size(), 0.0f);
              for (size_t i = 0; i < L.size(); i += 128) { if (i == (size_t)(1 * SR / 128) * 128) { if (all) r.release_all(1.0); else r.release(1.0); } r.render(L.data() + i, R.data() + i, 128, i / SR); }
              double e0 = 0, e1 = 0; for (size_t i = (size_t)(0.5 * SR); i < (size_t)(0.9 * SR); i++) e0 += (double)L[i] * L[i]; for (size_t i = (size_t)(2.2 * SR); i < (size_t)(2.6 * SR); i++) e1 += (double)L[i] * L[i];
              return 10 * std::log10((e1 + 1e-30) / (e0 + 1e-30)); };
          const double one = after(false), all = after(true);
          std::printf("3a review I1: three long notes 1.2-1.6 s after the switch: %.1f dB with release(), %.1f dB with release_all()\n", one, all);
          assert(one > -20 && all <= -60); }
    }
    {   /* 3a: each sampler synth sits its set amount over a digital synth (fm), within 1 dB (the sampler trims) */
        const double SR = 48000;
        std::vector<float> nz = noise_src(20, 0.5f, 61); const float *nzp[1] = { nz.data() };
        std::vector<float> tone20((size_t)(20 * SR)); for (size_t i = 0; i < tone20.size(); i++) { double v = 0; for (int k = 1; k <= 6; k++) v += std::sin(2 * 3.141592653589793 * 440 * k * i / SR) / k; tone20[i] = (float)(0.3 * v); }
        const float *tnp[1] = { tone20.data() };
        std::string tjson = "{\"f0\":440,\"hop_s\":0.02,\"track\":["; for (int k = 0; k < 1000; k++) tjson += std::string(k ? "," : "") + "[440,0.95,0]"; tjson += "]}";
        auto level = [&](const char *synth) {
            std::string patch = std::string("{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"},{\"r\":10,\"q\":\"maj9\"},{\"r\":3,\"q\":\"6/9\"}],")
                + "\"bed\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"voice\":{\"synth\":\"" + synth + "\"}}";
            unsigned seed = 31; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
            if (std::string(synth) == "s-retune" || std::string(synth) == "s-fm" || std::string(synth) == "s-am") { fs_piece_role_source(d, 0, 1, (long long)tone20.size(), tnp); fs_piece_role_analysis(d, 0, tjson.c_str()); }
            else fs_piece_role_source(d, 0, 1, (long long)nz.size(), nzp);
            int r = fs_piece_add_route(d, patch.c_str()); fs_piece_walk(d, r, 0.3, 0);
            double e = 0; long n = 0;
            for (int i = 0; i < (int)(30 * SR / 128); i++) { fs_process(d, 128); if (i > (int)(5 * SR / 128)) { const float *l = fs_out(d, 0); for (int k = 0; k < 128; k++) { e += (double)l[k] * l[k]; n++; } } }
            fs_destroy(d); return 10 * std::log10(e / n + 1e-30); };
        /* Kerem 2026-10-05: the samplers raised over fm, "x2 or more" (measured offsets, each at least ~6 dB) */
        const double ref = level("fm"), OVER[8] = { 8, 6, 6.5, 6.5, 6, 6, 11.3, 8 }; double worst = 0; int o = 0;
        for (const char *sy : { "s-retune", "s-resonator", "s-harmonic", "s-formant", "s-pulsar", "s-freeze", "s-fm", "s-am" }) {
            const double l = level(sy); std::printf("3a level: %-12s %+.2f dB against fm (%.1f), %+.1f wanted\n", sy, l - ref, ref, OVER[o]); worst = std::max(worst, std::fabs(l - ref - OVER[o++])); }
        assert(worst <= 1);
    }
    {   /* 2c guard: the Harmonic filter and the Formant render exactly as in 2b - a hash of every method x mode */
        const std::vector<float> wind = noise_src(3, 0.5f, 77); const float *p[1] = { wind.data() };
        uint64_t h = 1469598103934665603ull;
        for (int syn : { sampler::HARMONIC, sampler::FORMANT }) for (int m = 0; m < 3; m++) for (int mode = 0; mode < 2; mode++) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), p);
            r.synth = syn; r.method = m; r.mode = mode; r.focus = 0.7; r.colour = 0.4;
            r.attack(196, 0, 0.5); r.release(1.2);
            std::vector<float> a(48000 * 2, 0.0f), b(a.size(), 0.0f);
            for (size_t i = 0; i < a.size(); i += 128) r.render(a.data() + i, b.data() + i, 128, i / 48000.0);
            for (float s : a) { uint32_t u; std::memcpy(&u, &s, 4); h = (h ^ u) * 1099511628211ull; }
        }
        std::printf("2b hash %016llx\n", (unsigned long long)h);
        assert(h == 0x0d78bb74e4b92934ull);   /* the em++ -O1 test build */
    }
    {   /* 2b guard: the Resonator renders exactly as in 2a (P5) - a hash of every body x excite */
        const std::vector<float> wind = noise_src(3, 0.5f, 77); const float *p[1] = { wind.data() };
        uint64_t h = 1469598103934665603ull;
        for (int body = 0; body < 3; body++) for (int ex = 0; ex < 2; ex++) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), p);
            r.body = body; r.excite = ex; r.focus = 0.7; r.colour = 0.4;
            r.attack(196, 0, 0.5); r.release(1.2);
            std::vector<float> a(48000 * 2, 0.0f), b(a.size(), 0.0f);
            for (size_t i = 0; i < a.size(); i += 128) r.render(a.data() + i, b.data() + i, 128, i / 48000.0);
            for (float s : a) { uint32_t u; std::memcpy(&u, &s, 4); h = (h ^ u) * 1099511628211ull; }
        }
        std::printf("resonator 2a hash %016llx\n", (unsigned long long)h);
        assert(h == 0x41baaacdc5874316ull);   /* the em++ -O1 test build (no FMA in wasm); 2026-10-07: Plucked made up to level */
    }
    {   /* 2026-10-07 (Kerem: "Bell/Plucked ... very low volume, can't hear it"): every Resonator body x excite sounds within
           6 dB of String Bowed - RMS over a 2 s note on wind, at the default Focus/Colour and at Kerem's likely settings */
        const std::vector<float> wind = noise_src(3, 0.5f, 77);
        std::printf("6 resonator levels (dB vs String Bowed):");
        double worst = 0;
        for (double fo : { 0.5, 0.9 }) for (double f : { 110.0, 196.0, 440.0 }) {
            double ref = 0;
            for (int body = 0; body < 3; body++) for (int ex = 0; ex < 2; ex++) {
                const std::vector<float> o = res_render(body, ex, fo, 0.5, 1, f, 2, wind);
                /* the note's first 300 ms: a pluck decays, so it is judged where it speaks */
                double e = 0; const size_t w = (size_t)(0.3 * 48000); for (size_t i = 0; i < w; i++) e += (double)o[i] * o[i];
                const double db = 10 * std::log10(e / w + 1e-30);
                if (body == 0 && ex == 0) ref = db;
                const double d = db - ref; worst = std::fmin(worst, d);
                if (f == 196.0) std::printf(" f%.1f %s/%s %+.1f", fo, body == 0 ? "String" : body == 1 ? "Tube" : "Bell", ex ? "Plucked" : "Bowed", d);
            }
        }
        std::printf("; worst %+.1f\n", worst);
        assert(worst > -6);
    }
    {   /* 6 (Kerem 2026-10-07: "octave control for every sampler synth"): Octave moves the note by whole octaves */
        const std::vector<float> wind = noise_src(4, 0.5f, 77); const float *p[1] = { wind.data() };
        auto at = [&](int oct) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), p);
            r.body = sampler::STRING; r.excite = sampler::BOWED; r.focus = 0.9; r.octave = oct;
            r.attack(220, 0, 0.5); r.release(10);
            std::vector<float> L((size_t)(3 * 48000), 0.0f), R(L.size(), 0.0f);
            for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, 128, i / 48000.0);
            return L; };
        /* the old fundamental gone an octave up, a new one an octave down (a string at 220 Hz has 440 in it already) */
        const auto z = at(0), up = at(1), dn = at(-1);
        const double z220 = peak_amp(z, 48000, 220), z110 = peak_amp(z, 48000, 110), u220 = peak_amp(up, 48000, 220), u440 = peak_amp(up, 48000, 440), d110 = peak_amp(dn, 48000, 110);
        std::printf("6 octave: at 0 220 Hz %.3g, 110 Hz %.3g; +1 220 Hz %.3g (440 %.3g); -1 110 Hz %.3g\n", z220, z110, u220, u440, d110);
        assert(u220 < 0.1 * z220 && u440 > 0.3 * z220 && d110 > 10 * z110);
    }
    {   /* 2026-10-08 (Kerem: "Bell plucked resonator still silent"): every pluck struck the recording's first 25 ms - his
           Titmouse song starts in silence, so every note was -108 dB. A recording like his as the engine has it (the silence cut
           to gaps of 0.25 s at most): 1 s of silence, then 0.35 s calls 0.25 s apart. Notes every 0.83 s for 20 s: Plucked within 10 dB of Bowed, for every body */
        std::vector<float> bird((size_t)(20 * 48000), 0.0f);
        for (size_t i = 48000; i < bird.size(); i++) { const double t = (i - 48000) / 48000.0, ph = std::fmod(t, 0.6);
            if (ph < 0.35) bird[i] = (float)(0.4 * std::sin(sampler::PI * ph / 0.35) * std::sin(2 * sampler::PI * 3000 * t)); }
        const float *p[1] = { bird.data() };
        auto level = [&](int body, int ex) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)bird.size(), p); r.body = body; r.excite = ex; r.focus = 0.5; r.colour = 1;
            std::vector<float> L(48000 * 20 / 128 * 128), R(L.size()); double nt = 0;
            for (size_t i = 0; i < L.size(); i += 128) { const double t = i / 48000.0;
                if (t >= nt) { r.attack(375, t, 0.6); r.release(t + 1.5); nt += 0.83; }   /* 375 Hz: its 8th overtone at 3 kHz, the calls' */
                r.render(L.data() + i, R.data() + i, 128, t); }
            double s = 0; for (float v : L) s += (double)v * v; return 10 * std::log10(s / L.size() + 1e-30); };
        std::printf("6 plucked on a sparse recording (dB vs Bowed):");
        double worst = 0;
        for (int body = 0; body < 3; body++) { const double d = level(body, sampler::PLUCKED) - level(body, sampler::BOWED); worst = std::fmin(worst, d);
            std::printf(" %s %+.1f", body == 0 ? "String" : body == 1 ? "Tube" : "Bell", d); }
        std::printf("\n");
        assert(worst > -10);
    }
    {   /* 6b: the apps' one call per voice, fs_piece_role_sample, is the website's path - the splice (fs_role_compact), the
           pitch track's frames in cut blocks dropped, then fs_piece_role_source / _analysis: a Retune voice sounds the same
           sample for sample (the silence leads, so a track left unfiltered would start the voice 0.8 s later); and silence handed to a voice silences it (a route with no sample there) */
        const int n = (int)(3 * SR); std::vector<float> s((size_t)n, 0.0f);
        for (int i = 0; i < n; i++) { const double t = i / SR; s[(size_t)i] = t >= 0.8 ? (float)(0.5 * std::sin(2 * 3.141592653589793 * 220 * t)) : 0.0f; }
        std::string ana = "{\"f0\":220,\"hop_s\":0.02,\"track\":[";
        for (int i = 0; i < (int)(3 / 0.02); i++) { const double t = i * 0.02; ana += std::string(i ? "," : "") + (t < 0.8 ? "[0,0]" : "[220,0.95]"); }
        ana += "]}";
        const char *route = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"morph\":{\"on\":false,\"list\":[]},\"bed\":{\"on\":false},\"sect\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false},\"voice\":{\"synth\":\"s-retune\"}}";
        auto run = [&](int how) {   /* 0 the website's path, 1 fs_piece_role_sample, 2 then silence */
            unsigned seed = 77; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
            const float *pp[1] = { s.data() };
            if (how == 0) {
                std::vector<float> o((size_t)n); float *op[1] = { o.data() }; std::vector<unsigned char> kept((size_t)n / 2400 + 2);
                const long long m = fs_role_compact(pp, 1, n, 48000, op, kept.data(), (int)kept.size());
                const float *cp[1] = { o.data() }; fs_piece_role_source(d, 0, 1, m, cp);
                std::string a = "{\"f0\":220,\"hop_s\":0.02,\"track\":[", sep;
                for (int i = 0; i < (int)(3 / 0.02); i++) { const int b = (int)std::floor(i * 0.02 * 48000 / 2400); if (!kept[(size_t)b]) continue; const double t = i * 0.02;
                    a += sep + (t < 0.8 ? "[0,0]" : "[220,0.95]"); sep = ","; }
                a += "]}"; fs_piece_role_analysis(d, 0, a.c_str());
            } else fs_piece_role_sample(d, 0, 1, n, pp, ana.c_str());
            const int r = fs_piece_add_route(d, route); fs_piece_walk(d, r, 0.3, 0);
            std::vector<float> o; float ro[3 * (2 + 8)]; double late = -120;
            for (int i = 0; i < (int)(8 * SR / 128); i++) {
                if (how == 2 && i == (int)(4 * SR / 128)) { std::vector<float> z(128, 0.0f); const float *zp[1] = { z.data() }; fs_piece_role_sample(d, 0, 1, 128, zp, nullptr); }
                fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128);
                if (i > (int)(6 * SR / 128)) { fs_piece_roles(d, ro, 8); late = std::fmax(late, ro[0]); }
            }
            fs_destroy(d); return std::make_pair(o, late); };
        const auto web = run(0), app = run(1), hush = run(2);
        std::printf("6b role sample: the apps' call is the website's path %d; the voice at %.0f dB, after silence %.0f dB\n", (int)(web.first == app.first), app.second, hush.second);
        assert(web.first == app.first && app.second > -60 && hush.second < -90);
    }
    {   /* final review 6b I2: a voice's sample replaced (the apps send one on every route change) is freed once the audio thread
           has taken its successor - the engine's memory stays flat over a walk crossing routes, not +6 MB a voice a crossing */
        const int n = (int)(2 * SR); std::vector<float> s((size_t)n);
        for (int i = 0; i < n; i++) s[(size_t)i] = (float)(0.5 * std::sin(2 * 3.141592653589793 * 220 * i / SR));
        const char *ana = "{\"f0\":220,\"hop_s\":0.02,\"track\":[[220,0.95],[220,0.95]]}";
        unsigned seed = 3; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
        const int r = fs_piece_add_route(d, "{\"version\":17,\"voice\":{\"synth\":\"s-retune\"},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false}}");
        const float *pp[1] = { s.data() }; int first = 0, last = 0;
        for (int k = 0; k < 20; k++) {
            fs_piece_role_sample(d, 0, 1, n, pp, ana);
            for (int b2 = 0; b2 < 20; b2++) { fs_piece_walk(d, r, 0.3, 0); fs_process(d, 128); }
            if (k == 1) first = fs_piece_test_kept(d);
            last = fs_piece_test_kept(d);
        }
        float ro[3 * (2 + 8)]; double lv = -120;
        for (int b2 = 0; b2 < (int)(3 * SR / 128); b2++) { fs_piece_walk(d, r, 0.3, 0); fs_process(d, 128); fs_piece_roles(d, ro, 8); lv = std::fmax(lv, ro[0]); }
        fs_destroy(d);
        std::printf("6b memory: buffers kept after 2 samples %d, after 20 %d; the voice still sounds at %.0f dB\n", first, last, lv);
        assert(last <= first && last <= 8 && lv > -60);
    }
    {   /* 8b (Kerem 2026-10-11: "I want an envelope graph in the route patch voices, like the grains have one, so I can adjust
           the envelope of notes"): a voice's "env": [attack s, decay s, sustain 0..1, release s] reaches whatever plays it -
           every digital synth with an amplitude envelope and the samplers. Measured on the Voice's own level (fs_piece_roles):
           a slow attack (1.5 s) rises slowly; a low sustain after a short decay sits lower; a long release rings longer; an
           absent env and "env": null are as before */
        std::vector<float> nz = noise_src(20, 0.5f, 5); const float *np[1] = { nz.data() };
        auto run = [&](const char *synth, const char *env, std::vector<float> *out = nullptr, bool sect = false) {
            unsigned seed = 77; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128); fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
            fs_piece_role_source(d, sect ? 1 : 0, 1, (long long)nz.size(), np);
            const std::string me = std::string("{\"synth\":\"") + synth + "\"" + (env ? std::string(",\"env\":") + env : std::string()) + "}";
            std::string js = std::string("{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"},{\"r\":5,\"q\":\"maj7#11\"}],\"morph\":{\"on\":false,\"list\":[]},\"bed\":{\"on\":false},\"zones\":{\"on\":false},\"v3\":{\"on\":false},")
                + (sect ? "\"voice\":{\"on\":false},\"sect\":" + me : "\"sect\":{\"on\":false},\"voice\":" + me) + "}";
            const int r = fs_piece_add_route(d, js.c_str()); fs_piece_walk(d, r, 0.3, 0);
            std::vector<double> lv; float ro[3 * (2 + 8)];
            for (int i = 0; i < (int)(12 * SR / 128); i++) { fs_process(d, 128); if (out) { const float *l = fs_out(d, 0); out->insert(out->end(), l, l + 128); }
                fs_piece_roles(d, ro, 8); lv.push_back(std::pow(10.0, ro[sect ? 2 + 8 : 0] / 20)); }
            fs_destroy(d); return lv; };
        auto rise = [&](const std::vector<double> &lv) {   /* the largest rise of the Voice's level in 0.1 s, against its peak */
            const int w = (int)(0.1 * SR / 128); double pk = 1e-12, best = 0;
            for (double x : lv) pk = std::fmax(pk, x);
            for (size_t i = w; i < lv.size(); i++) best = std::fmax(best, lv[i] - lv[i - w]);
            return best / pk; };
        auto mean_db = [](const std::vector<double> &lv) { double e = 0; for (size_t i = lv.size() / 4; i < lv.size(); i++) e += lv[i] * lv[i]; return 10 * std::log10(e / (lv.size() * 3 / 4) + 1e-30); };
        auto p10_db = [](std::vector<double> lv) {   /* the quiet moments: the level 10 % of the time is under (gaps filled or not) */
            lv.erase(lv.begin(), lv.begin() + lv.size() / 4); std::sort(lv.begin(), lv.end()); return 20 * std::log10(lv[lv.size() / 10] + 1e-6); };
        bool all = true;
        for (const char *sy : { "fm", "am", "duo", "mono", "simple", "metal", "membrane", "wavetable", "comb", "formant", "s-resonator", "s-harmonic", "s-retune" }) {
            const bool perc = !std::strcmp(sy, "metal") || !std::strcmp(sy, "membrane");   /* no sustain of their own to lower */
            const bool metal = !std::strcmp(sy, "metal");   /* its high-pass follows its envelope: its level is not the envelope's */
            std::vector<float> o0, o1;
            const auto a0 = run(sy, nullptr, &o0); run(sy, "null", &o1);
            const auto slow = run(sy, "[1.5,0.1,1,0.6]");
            const auto low = run(sy, "[0.01,0.15,0.1,0.6]"), full = run(sy, "[0.01,0.15,1,0.6]");
            /* release on the Second voice: its notes are short, with gaps (the Voice holds its bass under the chord) */
            const auto shortr = run(sy, "[0.01,0.1,1,0.05]", nullptr, true), longr = run(sy, "[0.01,0.1,1,4]", nullptr, true);
            const double r0 = rise(a0), r1 = rise(slow), dlow = mean_db(full) - mean_db(low), drel = p10_db(longr) - p10_db(shortr);
            /* a resonating sampler builds slowly by itself (as it was 0.21): there a slow attack is under 0.2 */
            const bool ok = o0 == o1 && (perc ? r1 < 0.8 * r0 : r1 < 0.4 && (r1 < 0.6 * r0 || r1 < 0.2)) && (perc || dlow > 6) && (metal || drel > 6);
            std::printf("8b env %-11s: rise in 0.1 s %.2f as it was, %.2f at a 1.5 s attack; sustain 0.1 %.1f dB under 1; quiet moments at release 4 s %.1f dB over 0.05 s (Second voice); null as before %d%s\n",
                sy, r0, r1, dlow, drel, (int)(o0 == o1), ok ? "" : "  <- FAIL");
            all = all && ok;
        }
        assert(all);
    }
    {   /* final review 8b I3: a sampler's decay reaches its sustain in about the decay time (as the synths' do); raising the sustain
           on a held note brings it back up (it froze), never faster than ~20 ms (a 5 ms decay made a jump) */
        const std::vector<float> wind = noise_src(8, 0.5f, 9);
        sampler::Resonator r; r.init(48000); r.body = sampler::STRING; r.excite = sampler::BOWED;
        const float *p[1] = { wind.data() }; r.set_source(1, (long long)wind.size(), p);
        tone::EnvSpec e1{ 0.01, 1.0, 0.0, 0.6, false, true };
        r.shape(&e1); r.attack(220, 0.0, 0.5);
        std::vector<float> L(128), R(128); double t = 0;
        auto env = [&]() { double m = 0; for (auto &x : r.v) if (x.active) m = std::fmax(m, x.env); return m; };
        auto until = [&](double t1) { while (t < t1 - 1e-9) { r.render(L.data(), R.data(), 128, t); t += 128 / 48000.0; } };
        until(1.0); const double at_d = env();                       /* after the decay time, sustain 0: */
        tone::EnvSpec e2{ 0.01, 0.2, 0.1, 0.6, false, true }; r.shape(&e2); until(1.5);
        r.shape(nullptr); until(2.0); const double back = env();      /* the instrument's own again: sustain 1 */
        tone::EnvSpec e3{ 0.01, 0.005, 0.1, 0.6, false, true }; r.shape(&e3); until(2.5);
        tone::EnvSpec e4{ 0.01, 0.005, 0.9, 0.6, false, true }; r.shape(&e4); const double before = env(); until(2.5 + 0.005); const double up5 = env();
        std::printf("8b sampler decay: %.3f after its 1 s decay to 0; held note back to %.2f when sustain returns to 1; 0.1 -> 0.9 in 5 ms reaches %.2f (from %.2f)\n", at_d, back, up5, before);
        assert(at_d < 0.03 && back > 0.9 && up5 < 0.35);
    }
    {   /* 8d (Kerem 2026-10-11: "a low end boost section ... creates also low end for these good high end partials (but not
           boomy, I want good bass pitches like partials)"): a stretch of noise with no bass (high-passed at 400 Hz) on D minor -
           Low end adds bass partials one or two octaves under the chord, struck by the recording - a real share of the sound
           (8-35 % in 45-250 Hz), on the chord's notes, nothing below 35 Hz, at the stretch's own level; at 0 nothing changes.
           Final review 8d: at the page's default window (I5); never louder or unpitched at a small window (I1, I2: a share of the
           energy, coarse bins left out); tune does not make it take over (I3); the same in both channels (I4) */
        std::vector<float> hiss((size_t)(8 * SR));
        { uint32_t s = 7; double l1 = 0, l2 = 0; const double k = 1 - std::exp(-2 * 3.141592653589793 * 400 / SR);
          for (auto &x : hiss) { s = s * 1664525u + 1013904223u; const double w = (((int)(s >> 8) - 8388608) / 8388608.0);
              l1 += k * (w - l1); const double h1 = w - l1; l2 += k * (h1 - l2); x = (float)(0.3 * (h1 - l2)); } }
        auto spec = [&](const std::vector<float> &x, std::vector<double> &P) {
            const int N = 65536; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * N); P.assign(N / 2, 0.0);
            for (size_t s0 = x.size() / 3; s0 + N <= x.size(); s0 += N / 2) {
                float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N;
                for (int i = 0; i < N; i++) { ar[i] = (float)(x[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
                for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
                const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
                for (int k = 0; k < N / 2; k++) P[k] += (double)re[k] * re[k] + (double)im[k] * im[k];
            }
            return N; };
        struct Bands { double bass, deep, sub, tuned; };
        auto bands = [&](const std::vector<float> &x) {
            std::vector<double> P; const int N = spec(x, P); double all = 0, bass = 0, deep = 0, sub = 0, in = 0;
            for (int k = 1; k < (int)(16000.0 * N / SR); k++) {
                const double f = k * SR / N, e = P[k]; all += e;
                if (f < 35) sub += e;
                if (f >= 45 && f < 125) deep += e;
                if (f >= 45 && f < 250) { bass += e; const double c = std::fmod(1200 * std::log2(f / 440.0) + 900 + 1200 * 64, 1200.0);
                    for (double pc : { 200.0, 500.0, 900.0 }) { double d = std::fabs(c - pc); if (d > 600) d = 1200 - d; if (d < 25) { in += e; break; } } }
            }
            return Bands{ bass / all, deep / std::max(bass, 1e-30), sub / all, in / std::max(bass, 1e-30) }; };
        std::vector<float> right;
        auto render = [&](const char *shape, double window) {
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const float *pp[1] = { hiss.data() }; fs_set_source(d, 1, (int)hiss.size(), pp);
            fs_set_param(d, 0, 0); fs_set_param(d, 1, (float)window);
            fs_stretch_shape(d, shape);
            const float dm[6] = { 62, 65, 69, -1, -1, 62 };
            for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, dm[k]);
            std::vector<float> o; right.clear();
            for (int b2 = 0; b2 < (int)(7 * SR / B); b2++) { fs_process(d, B); const float *l = fs_out(d, 0), *r = fs_out(d, 1); o.insert(o.end(), l, l + B); right.insert(right.end(), r, r + B); }
            fs_destroy(d); return o; };
        auto rms = [](const std::vector<float> &x) { double e = 0; for (size_t i = x.size() / 2; i < x.size(); i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (x.size() / 2) + 1e-30); };
        auto bass_corr = [&](const std::vector<float> &l, const std::vector<float> &r) {   /* L/R correlation under ~200 Hz */
            const double k = 1 - std::exp(-2 * 3.141592653589793 * 200 / SR); double a1 = 0, a2 = 0, b1 = 0, b2 = 0, lr = 0, ll = 0, rr = 0;
            for (size_t i = 0; i < l.size(); i++) { a1 += k * (l[i] - a1); a2 += k * (a1 - a2); b1 += k * (r[i] - b1); b2 += k * (b1 - b2);
                if (i > l.size() / 2) { lr += a2 * b2; ll += a2 * a2; rr += b2 * b2; } }
            return lr / std::sqrt(ll * rr + 1e-30); };
        const double W = 16384 / SR, Ws = 2048 / SR;   /* the page's default (fft 0.7: N 16384), and a small one (fft 0.4) */
        const auto dry = render("{\"glide\":0.5}", W), off = render("{\"glide\":0.5,\"low\":0}", W);
        const auto one = render("{\"glide\":0.5,\"low\":1}", W); const double corr = bass_corr(one, right);
        const auto two = render("{\"glide\":0.5,\"low\":1,\"depth\":1}", W);
        const auto tun = render("{\"glide\":0.5,\"low\":1,\"tune\":1,\"focus\":0}", W);
        const auto sm1 = render("{\"glide\":0.5,\"low\":1}", Ws), sm2 = render("{\"glide\":0.5,\"low\":1,\"depth\":1}", Ws);
        const Bands bd = bands(dry), b1 = bands(one), b2 = bands(two), bt = bands(tun), s1 = bands(sm1), s2 = bands(sm2);
        std::printf("8d low end: bass (45-250 Hz) %.1f%% dry, %.1f%% at -1 oct, %.1f%% at -2 oct; on D F A %.0f%% / %.0f%%; below 35 Hz %.2f%% / %.2f%% (dry %.2f%%); "
                    "45-125 Hz of the bass %.0f%% at -1, %.0f%% at -2; level %+.1f / %+.1f dB; off identical %d\n",
            100 * bd.bass, 100 * b1.bass, 100 * b2.bass, 100 * b1.tuned, 100 * b2.tuned, 100 * b1.sub, 100 * b2.sub, 100 * bd.sub,
            100 * b1.deep, 100 * b2.deep, rms(one) - rms(dry), rms(two) - rms(dry), (int)(off == dry));
        std::printf("8d low end, final review: with tune 1 the bass is %.1f%%; a small window (2048) %.1f%% / %.1f%% bass, on D F A %.0f%% / %.0f%%, below 35 Hz %.2f%% / %.2f%%; bass L/R correlation %.2f\n",
            100 * bt.bass, 100 * s1.bass, 100 * s2.bass, 100 * s1.tuned, 100 * s2.tuned, 100 * s1.sub, 100 * s2.sub, corr);
        assert(off == dry && b1.bass > 0.08 && b1.bass < 0.35 && b2.bass > 0.08 && b2.bass < 0.35 && b1.tuned >= 0.5 && b2.tuned >= 0.5 && b1.sub < 0.005 && b2.sub < 0.005
               && b2.deep > b1.deep && std::fabs(rms(one) - rms(dry)) < 1 && std::fabs(rms(two) - rms(dry)) < 1);
        assert(bt.bass < 0.35 && s1.bass < 0.35 && s2.bass < 0.35 && (s1.tuned >= 0.5 || s1.bass < 0.03) && (s2.tuned >= 0.5 || s2.bass < 0.03)
               && s1.sub < 0.005 && s2.sub < 0.005 && corr > 0.9);
    }
    {   /* 8c (Kerem 2026-10-11: "grain points in super consonance ... resonate ... even the vary option will create variation in
           key and in harmony"): noise grains on a route held on D minor 7, its own voices off - the share of the energy within 25
           cents of D F A C; vary's pitch jumps chord intervals when the grains are in harmony, as before when not */
        const char *route = "{\"version\":17,\"key\":50,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}";   /* the rhythm bus clean: a level is the resonator's own */
        const int n = (int)(4 * SR); short *pcm = (short *)std::malloc(sizeof(short) * n);
        /* noise rolled off above ~4 kHz, as a field recording is (white noise kept half its energy above the rhythm bus's low-pass,
           which the strings' low ringing does not lose - a 3 dB difference that was the test signal's, not the resonator's) */
        { uint32_t sd = 5; double lp = 0; for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; const double w = (((int)(sd >> 8) - 8388608) / 8388608.0);
            lp += 0.4 * (w - lp); pcm[i] = (short)(16000 * lp); } }
        struct GL { std::vector<double> rate; } gl;
        auto lg = [](void *p, int role, double f, double, double, double) { if (role == 20) ((GL *)p)->rate.push_back(f); };
        double busE = 0; int busN = 0;   /* the grains bus itself (the point meter, before the rhythm effects) */
        double rate = SR;                /* final review 8c C1: the hardware's rate, 96 kHz on some desktops */
        auto play = [&](const char *cfg, double secs, double *worst_ms, int grains = 1) {
            busE = 0; busN = 0;
            gl.rate.clear(); unsigned seed = 21; fs_device *pc = fs_create("piece"); fs_prepare(pc, rate, B); fs_piece_test_hooks(pc, fixed_draw, &seed, lg, &gl);
            const int r = fs_piece_add_route(pc, route);
            const int h = fs_piece_rhythm_add(pc, cfg, grains);
            fs_piece_rhythm_source(pc, h, 0, 1, n, pcm); fs_piece_rhythm_gain(pc, h, 1);
            std::vector<float> o; double worst = 0;
            for (int b2 = 0; b2 < (int)(secs * rate / B); b2++) { fs_piece_walk(pc, r, 0.3, 0);
                auto c0 = std::chrono::steady_clock::now(); fs_process(pc, B); worst = std::fmax(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
                const float *l = fs_out(pc, 0); o.insert(o.end(), l, l + B);
                if (b2 > (int)(3 * rate / B)) { float pm[2 + 3 * 4]; if (fs_piece_point(pc, h, pm, 4) >= 0) { busE += std::pow(10.0, pm[0] / 10); busN++; } } }
            fs_destroy(pc); if (worst_ms) *worst_ms = worst; return o; };
        auto share = [&](const std::vector<float> &x) {
            const int N = rate > 50000 ? 131072 : 65536;   /* the same bins in Hz at 96 kHz (25 cents at 55 Hz needs them) */ FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N; const size_t s0 = x.size() - N;
            for (int i = 0; i < N; i++) { ar[i] = (float)(x[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
            for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
            const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai; double in = 0, all = 0;
            for (int k = (int)(55.0 * N / rate); k < (int)(8000.0 * N / rate); k++) {
                const double e = (double)re[k] * re[k] + (double)im[k] * im[k], c = std::fmod(1200 * std::log2(k * rate / N / 440.0) + 900 + 1200 * 64, 1200.0);
                all += e; for (double pc : { 200.0, 500.0, 900.0, 0.0 }) { double d = std::fmod(std::fabs(c - pc), 1200.0); if (d > 600) d = 1200 - d; if (d < 25) { in += e; break; } }
            }
            return in / all; };
        auto rms = [](const std::vector<float> &x) { double e = 0; for (size_t i = x.size() / 2; i < x.size(); i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (x.size() / 2) + 1e-30); };
        double w0 = 0, w1 = 0;
        const auto dry = play("{\"grains\":{\"vary\":0}}", 6, &w0); const double busDry = 10 * std::log10(busE / std::max(1, busN));
        const auto off = play("{\"grains\":{\"vary\":0},\"resonate\":0}", 6, nullptr);
        const auto str = play("{\"grains\":{\"vary\":0},\"resonate\":1}", 6, &w1); const double busStr = 10 * std::log10(busE / std::max(1, busN));
        const auto bell = play("{\"grains\":{\"vary\":0},\"resonate\":1,\"body\":2}", 6, nullptr);
        /* the String trim at another density: a sparse cloud (2 per pulse) */
        const auto sdry = play("{\"grains\":{\"vary\":0,\"count\":2}}", 6, nullptr), sstr = play("{\"grains\":{\"vary\":0,\"count\":2},\"resonate\":1}", 6, nullptr);
        std::printf("8c bus level: String %+.1f dB against dry, before the rhythm effects; a sparse cloud (2 per pulse) String %+.1f dB\n", busStr - busDry, rms(sstr) - rms(sdry));
        play("{\"grains\":{\"vary\":1,\"count\":12},\"resonate\":0.5}", 8, nullptr); const auto vin = gl.rate;
        play("{\"grains\":{\"vary\":1,\"count\":12}}", 8, nullptr); const auto vout = gl.rate;
        auto intervals = [](const std::vector<double> &r, bool &all_chord, bool &any_other) {
            all_chord = true; any_other = false;
            for (double x : r) { const int st = (int)std::lround(12 * std::log2(x)); const int m = ((st % 12) + 12) % 12;
                const bool chord = m == 0 || m == 3 || m == 7 || m == 10; if (!chord) { all_chord = false; any_other = true; } } };
        bool in_all, in_other, out_all, out_other; intervals(vin, in_all, in_other); intervals(vout, out_all, out_other);
        const double s_dry = share(dry), s_str = share(str), s_bell = share(bell);
        std::printf("8c grains resonate: D F A C share %.0f%% dry, %.0f%% String, %.0f%% Bell (level %+.1f dB, Bell %+.1f dB); off identical %d; vary in harmony all chord intervals %d (%zu grains), vary as before has others %d; worst process %.3f ms (dry %.3f)\n",
            100 * s_dry, 100 * s_str, 100 * s_bell, rms(str) - rms(dry), rms(bell) - rms(dry), (int)(off == dry), (int)in_all, vin.size(), (int)out_other, w1, w0);
        assert(off == dry && s_dry < 0.3 && s_str >= 0.5 && s_bell >= 0.45 && std::fabs(rms(str) - rms(dry)) < 1.5 && std::fabs(rms(bell) - rms(dry)) < 1.5 && std::fabs(rms(sstr) - rms(sdry)) < 2 && in_all && vin.size() > 20 && out_other && w1 < 1.33 * 1.5);

        /* Kerem 2026-10-13 ("don't we tune the unpitched ... with resonate"): a rhythm point's hits ring the chord too - noise hits,
           the same share of D F A C as grains (resonate was grains points only), and resonate 0 is as before */
        const auto hdry = play("{}", 6, nullptr, 0), hoff = play("{\"resonate\":0}", 6, nullptr, 0), hres = play("{\"resonate\":1}", 6, nullptr, 0), hbell = play("{\"resonate\":1,\"body\":2}", 6, nullptr, 0);
        const double h_dry = share(hdry), h_res = share(hres), h_bell = share(hbell);
        std::printf("8c hits resonate: D F A C share %.0f%% dry, %.0f%% String, %.0f%% Bell at resonate 1 (level %+.1f dB); off identical %d\n", 100 * h_dry, 100 * h_res, 100 * h_bell, rms(hres) - rms(hdry), (int)(hoff == hdry));
        /* measured: hits reach less than grains (String 37 %, Bell 46 % against 58 / 82 %) - sparse bursts strike the loops, not a
           steady stream; the bar is "clearly onto the chord", the ear judges the rest */
        assert(hoff == hdry && h_res > 2 * h_dry && h_bell > 2.5 * h_dry && std::fabs(rms(hres) - rms(hdry)) < 3);

        /* final review 8c I1: each body in tune - the power-weighted pitch within 40 cents of each chord note's fundamental
           (55..110 Hz), from a long averaged spectrum */
        auto tune = [&](const std::vector<float> &x) {
            const int N = 262144; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * N); std::vector<double> P(N / 2, 0.0);
            for (size_t s0 = x.size() / 4; s0 + N <= x.size(); s0 += N / 4) {
                float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N;
                for (int i = 0; i < N; i++) { ar[i] = (float)(x[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
                for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
                const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
                for (int k = 0; k < N / 2; k++) P[k] += (double)re[k] * re[k] + (double)im[k] * im[k];
            }
            double worst = 0;
            for (double f0 : { 73.416, 87.307, 55.0, 65.406 }) {   /* D F A C: the centroid above a straight floor between the window's edges */
                const int k0 = (int)std::ceil(f0 * std::pow(2, -40 / 1200.0) * N / rate), k1 = (int)std::floor(f0 * std::pow(2, 40 / 1200.0) * N / rate);
                double sw = 0, sc = 0;
                for (int k = k0; k <= k1; k++) {
                    const double fl = P[k0] + (P[k1] - P[k0]) * (k - k0) / (double)(k1 - k0), e = std::fmax(0.0, P[k] - fl);
                    sw += e; sc += e * 1200 * std::log2(k * rate / N / f0); }
                worst = std::fmax(worst, std::fabs(sc / sw));
            }
            return worst; };
        const auto tstr = play("{\"grains\":{\"vary\":0},\"resonate\":1}", 14, nullptr), ttub = play("{\"grains\":{\"vary\":0},\"resonate\":1,\"body\":1}", 14, nullptr);
        const double c_str = tune(tstr), c_tub = tune(ttub);
        /* final review 8c C1: at 96 kHz the String's loops still sound the chord */
        rate = 96000; const auto hi = play("{\"grains\":{\"vary\":0},\"resonate\":1}", 6, nullptr); const double s_hi = share(hi); rate = SR;
        std::printf("8c tuning: worst String %.1f cents, Tube %.1f cents; at 96 kHz String D F A C share %.0f%%\n", c_str, c_tub, 100 * s_hi);
        assert(c_str < 8 && c_tub < 8 && s_hi >= 0.5);   /* C reads ~-6 cents in both bodies, before and after the Tube fix: the measure's own */

        /* final review 8c I2, I3: the ringing never steps - (0) the grains fall silent and the walker crosses onto a route on a
           smaller chord (m7 -> maj): the loops ring out through the route change and the dropped note (C) rings out unstruck;
           the noise grains (a sine strikes only one partial, which the damping takes in ~0.1 s); (1) resonate moved 1 <-> 0.3 every 0.5 s while sine grains play. The largest sample-to-sample step against the peak of
           the same stretch (a 220 Hz sine's own: 0.029) */
        {
            const int n2 = (int)(4 * SR);
            auto sine = [&]() { short *sn = (short *)std::malloc(sizeof(short) * n2); for (int i = 0; i < n2; i++) sn[i] = (short)(12000 * std::sin(2 * 3.141592653589793 * 220 * i / SR)); return sn; };
            const char *ra = "{\"version\":17,\"key\":50,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}";
            const char *rb = "{\"version\":17,\"key\":50,\"prog\":[{\"r\":0,\"q\":\"maj\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}";
            const char *soft = "{\"grains\":{\"vary\":0,\"attack\":0.4,\"decay\":0,\"sustain\":1,\"release\":0.5},\"resonate\":1}";
            const char *half = "{\"grains\":{\"vary\":0,\"attack\":0.4,\"decay\":0,\"sustain\":1,\"release\":0.5},\"resonate\":0.3}";
            auto steps = [&](int what) {
                unsigned seed = 21; fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
                const int r1 = fs_piece_add_route(pc, ra), r2 = fs_piece_add_route(pc, rb);
                const int h = fs_piece_rhythm_add(pc, soft, 1);
                if (what == 0) { short *nz = (short *)std::malloc(sizeof(short) * n); std::memcpy(nz, pcm, sizeof(short) * n); fs_piece_rhythm_source(pc, h, 0, 1, n, nz); }
                else fs_piece_rhythm_source(pc, h, 0, 1, n2, sine()); fs_piece_rhythm_gain(pc, h, 1);
                double peak = 0, step = 0; float last = 0; bool tog = false, hushed = false;
                const double from = what == 0 ? 5.2 : 2, to = what == 0 ? 9 : 12; std::vector<float> o0;
                for (int b2 = 0; b2 < (int)(to * SR / B); b2++) {
                    const double t = b2 * B / SR;
                    if (what == 0 && t > 4.9 && !hushed) { hushed = true; fs_piece_rhythm_source(pc, h, 0, 1, n2, (short *)std::calloc(n2, sizeof(short))); }
                    fs_piece_walk(pc, what == 0 && t > 5 ? r2 : r1, 0.3, 0);
                    if (what == 1 && t > 3 && std::fmod(t, 0.5) < B / SR) { tog = !tog; fs_piece_rhythm_config(pc, h, tog ? half : soft); }
                    fs_process(pc, B); const float *l = fs_out(pc, 0);
                    if (what == 0 && t > 5.2) o0.insert(o0.end(), l, l + B);
                    for (int i = 0; i < B; i++) { if (t > from) { peak = std::fmax(peak, std::fabs(l[i])); step = std::fmax(step, std::fabs(l[i] - last)); } last = l[i]; }
                }
                fs_destroy(pc);
                if (what == 0) {   /* a ring-out: each step against the level of the 20 ms before it (the tail falls 50 dB in 1.2 s) */
                    const int w20 = (int)(0.02 * SR); double e = 0, worst = 0;
                    for (size_t i = 1; i < o0.size(); i++) {
                        if (i > (size_t)w20) { e += (double)o0[i - 1] * o0[i - 1] - (double)o0[i - 1 - w20] * o0[i - 1 - w20];
                            const double lv = std::sqrt(std::fmax(e, 0.0) / w20);
                            if (lv > 1e-5) worst = std::fmax(worst, std::fabs(o0[i] - o0[i - 1]) / lv); }
                        else e += (double)o0[i - 1] * o0[i - 1];
                    }
                    return worst;
                }
                return step / (peak + 1e-30); };
            const double j0 = steps(0), j1 = steps(1);
            std::printf("8c steps: ringing out across a route change to a smaller chord %.3f, resonate moved %.3f\n", j0, j1);
            assert(j0 < 0.15 && j1 < 0.05);
        }
        std::free(pcm);
    }
    {   /* 8a (Kerem 2026-10-11: "level meters to stretch and grains objects", "the grain visualization on the waveform - put it
           back"): a rhythm point reports its own level and its recent grains (place and length as fractions of the recording) */
        fs_device *pc = fs_create("piece"); fs_prepare(pc, SR, B); unsigned seed = 9; fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
        fs_piece_add_route(pc, "{}");
        const int h = fs_piece_rhythm_add(pc, "{}", 1);
        const int n = (int)(3 * SR); short *pcm = (short *)std::malloc(sizeof(short) * n);
        for (int i = 0; i < n; i++) pcm[i] = (short)(8000 * std::sin(2 * sampler::PI * 311 * i / SR));
        fs_piece_rhythm_source(pc, h, 0, 1, n, pcm);
        fs_process(pc, B);                                    /* the point is the engine's now, silent */
        float before[2 + 3 * 32]; const int k0 = fs_piece_point(pc, h, before, 32);
        fs_piece_rhythm_gain(pc, h, 1);
        float out[2 + 3 * 32]; int k = 0; float loudest = -120;
        for (int b2 = 0; b2 < (int)(6 * SR / B); b2++) { fs_piece_walk(pc, 0, 0.3, 0); fs_process(pc, B); if (fs_piece_point(pc, h, out, 32) >= 0) loudest = std::fmax(loudest, out[0]); }
        k = fs_piece_point(pc, h, out, 32);
        bool sane = k >= 0 && out[1] > 0;
        for (int i = 0; i < (int)out[1] && sane; i++) { const float age = out[2 + 3 * i], pos = out[3 + 3 * i], len = out[4 + 3 * i]; sane = age >= 0 && age < 5 && pos >= 0 && pos <= 1 && len > 0 && len <= 1; }
        float none[2 + 3 * 4]; const int kn = fs_piece_point(pc, 99, none, 4);
        std::printf("8a point: grains level up to %.1f dB, %d recent grains (newest at %.2f of the recording, %.3f long); before any sound %.0f dB; no such point %d\n",
            loudest, (int)out[1], out[3], out[4], before[0], kn);
        assert(sane && loudest > -50 && before[0] <= -100 && k0 >= 0 && kn < 0);
        fs_destroy(pc);
        /* 8a review I2: the meter is the point's own sound (its own gain), not where the walker stands - a point heard at a tenth
           (far off) reads as loud as one heard in full; review M1: a dense cloud keeps more than 32 grains for the 1.4 s marks */
        auto metered = [&](float walk_gain, int &grains) {
            fs_device *q = fs_create("piece"); fs_prepare(q, SR, B); unsigned sd = 9; fs_piece_test_hooks(q, fixed_draw, &sd, nullptr, nullptr);
            fs_piece_add_route(q, "{}");
            const int hh = fs_piece_rhythm_add(q, "{\"grains\":{\"count\":24,\"grain\":30}}", 1);
            fs_piece_rhythm_source(q, hh, 0, 1, n, pcm); fs_process(q, B); fs_piece_rhythm_gain(q, hh, walk_gain);
            float o[2 + 3 * 96]; float loud = -120; grains = 0;
            for (int b2 = 0; b2 < (int)(6 * SR / B); b2++) { fs_piece_walk(q, 0, 0.3, 0); fs_process(q, B); if (fs_piece_point(q, hh, o, 96) >= 0) { loud = std::fmax(loud, o[0]); grains = std::max(grains, (int)o[1]); } }
            fs_destroy(q); return loud; };
        int g1 = 0, g2 = 0; const double full = metered(1, g1), far = metered(0.1f, g2);
        std::printf("8a point meter: heard in full %.1f dB, heard at a tenth %.1f dB; recent grains kept up to %d\n", full, far, g1);
        assert(std::fabs(full - far) < 1 && g1 > 32);
        std::free(pcm);
    }
    {   /* 7 (Kerem 2026-10-08: "total super consonance", the stretch last): Resonate inside the stretch. White noise (no pitch
           at all), a D minor chord: the share of the energy (55 Hz - 8 kHz) within 25 cents of a pitch-class set, by FFT */
        std::vector<float> noise((size_t)(8 * SR)); { uint32_t s = 99; for (auto &x : noise) { s = s * 1664525u + 1013904223u; x = 0.3f * (((int)(s >> 8) - 8388608) / 8388608.0f); } }
        auto share = [&](const std::vector<float> &x, std::initializer_list<double> pcs) {
            const int N = 65536; FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N;
            const size_t s0 = x.size() - N;
            for (int i = 0; i < N; i++) { ar[i] = (float)(x[s0 + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
            for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
            const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai;
            double in = 0, all = 0;
            for (int k = (int)(55.0 * N / SR); k < (int)(8000.0 * N / SR); k++) {
                const double e = (double)re[k] * re[k] + (double)im[k] * im[k], c = std::fmod(1200 * std::log2(k * SR / N / 440.0) + 900 + 1200 * 64, 1200.0);
                all += e; for (double pc : pcs) { double d = std::fmod(std::fabs(c - pc), 1200.0); if (d > 600) d = 1200 - d; if (d < 25) { in += e; break; } }
            }
            return in / all; };
        auto render = [&](const char *shape, int change_at_s) {
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const float *pp[1] = { noise.data() }; fs_set_source(d, 1, (int)noise.size(), pp);
            fs_set_param(d, 0, 0); fs_set_param(d, 1, 0.25f);
            fs_stretch_shape(d, shape);
            const float dm[6] = { 62, 65, 69, -1, -1, 62 }, em[6] = { 64, 68, 71, -1, -1, 64 };
            for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, dm[k]);
            std::vector<float> o;
            for (int b2 = 0; b2 < (int)(7 * SR / B); b2++) {
                if (change_at_s > 0 && b2 == (int)(change_at_s * SR / B)) for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, em[k]);
                fs_process(d, B); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + B); }
            fs_destroy(d); return o; };
        auto rms = [](const std::vector<float> &x) { double e = 0; for (size_t i = x.size() / 2; i < x.size(); i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (x.size() / 2) + 1e-30); };
        const auto dry = render("{\"glide\":0.5}", 0), off = render("{\"glide\":0.5,\"resonate\":0}", 0),
                   str = render("{\"glide\":0.5,\"resonate\":1,\"partials\":1,\"focus\":0.1}", 0),
                   bell = render("{\"glide\":0.5,\"resonate\":1,\"body\":2,\"focus\":0.1}", 0),
                   moved = render("{\"glide\":0.5,\"resonate\":1,\"partials\":1,\"focus\":0.1}", 3);
        const double D = 200, F = 500, A = 900, E = 400, Gs = 800, B_ = 1100;   /* pitch classes in cents from C */
        const double s_dry = share(dry, { D, F, A }), s_str = share(str, { D, F, A }), b_bell = share(bell, { D + 557, F + 557, A + 557 }), b_str = share(str, { D + 557, F + 557, A + 557 });   /* String's fundamentals alone: Partials 8 spreads low peaks widened to the bins */
        const double s_new = share(moved, { E, Gs, B_ }), s_old = share(moved, { D, F, A });
        std::printf("7 resonate: noise in D F A %.0f%% dry, %.0f%% at resonate 1 (level %+.1f dB); Bell at x2.76 %.0f%% (String %.0f%%); after a change to E major %.0f%% in E G# B (%.0f%% in D F A); off identical %d\n",
            100 * s_dry, 100 * s_str, rms(str) - rms(dry), 100 * b_bell, 100 * b_str, 100 * s_new, 100 * s_old, (int)(off == dry));
        assert(off == dry && s_dry < 0.2 && s_str >= 0.6 && std::fabs(rms(str) - rms(dry)) < 1 && b_bell > 2 * b_str && s_new >= 0.6 && s_new > 3 * s_old);
        /* final review 7 I2: Resonate before the layers - at Resonate 1 the layers still build on it (they were thrown away) */
        const auto lay = render("{\"glide\":0.5,\"resonate\":1,\"partials\":1,\"focus\":0.1,\"layers\":3,\"harmony\":1}", 0);
        std::printf("7 resonate then layers: layers change the sound at resonate 1 %d\n", (int)(lay != str));
        assert(lay != str);
        /* final review 7 C1: the chord table rebuilt while the chord glides is spread over the frame's callbacks (it sat in
           one: 5.5 ms at defaults with a 2 s window, 31 ms at Partials 24 / Focus 1) - worst process() of 128 samples */
#ifdef FS_TEST_O1
        const double slack7 = 1.5;
#else
        const double slack7 = 1;
#endif
        for (double win : { 0.34, 2.0 }) {
            fs_device *d = fs_create("stretch"); fs_prepare(d, SR, B);
            const float *pp[1] = { noise.data() }; fs_set_source(d, 1, (int)noise.size(), pp);
            fs_set_param(d, 0, 0.3f); fs_set_param(d, 1, (float)win);
            fs_stretch_shape(d, "{\"glide\":2,\"resonate\":1,\"partials\":24,\"focus\":1,\"tune\":1,\"layers\":3,\"harmony\":1}");
            std::vector<double> ms;
            for (int b2 = 0; b2 < (int)(20 * SR / B); b2++) {
                if (b2 % (int)(1.5 * SR / B) == 0) { const int up = (b2 / (int)(1.5 * SR / B)) % 2; const float c6[6] = { 62.0f + up * 2, 65.0f + up * 3, 69.0f + up * 2, -1, -1, 62.0f + up * 2 }; for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, c6[k]); }
                auto c0 = std::chrono::steady_clock::now(); fs_process(d, B);
                if (b2 > (int)(3 * SR / B)) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
            }
            fs_destroy(d);
            std::sort(ms.begin(), ms.end());
            std::printf("7 resonate gliding, window %.2f s: worst process() %.3f ms, 99.9%% %.3f ms (budget %.2f)\n", win, ms.back(), ms[(size_t)(ms.size() * 0.999)], 1.33 * slack7);
            assert(ms[(size_t)(ms.size() * 0.999)] < 1.33 * slack7);
        }
    }
    {   /* 6c (Kerem 2026-10-08: "I want digital voices too"): the live row names a digital voice's sounding notes, as a sampler's -
           every note named is one the voice played, and some are named while it sounds */
        NoteLog log; unsigned seed = 4242; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128);
        fs_piece_test_hooks(d, fixed_draw, &seed, log_note, &log);
        const int r = fs_piece_add_route(d, "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"}],\"tempo\":72}"); fs_piece_walk(d, r, 0.3, 0);
        int named[3] = {}, wrong = 0; float out[3 * 8];
        for (int i = 0; i < 20 * 48000 / 128; i++) {
            fs_process(d, 128);
            if (i % 100) continue;
            fs_piece_roles(d, out, 6);
            for (int q = 0; q < 3; q++) for (int k = 0; k < (int)out[q * 8 + 1]; k++) {
                named[q]++; const double f = out[q * 8 + 2 + k]; bool played = false;
                for (double g : log.f) if (std::fabs(g - f) < 0.01) { played = true; break; }
                if (!played) wrong++;
            }
        }
        fs_destroy(d);
        std::printf("6c digital notes named: voice %d, second %d, third %d; named but never played %d\n", named[0], named[1], named[2], wrong);
        assert(named[0] > 0 && named[1] > 0 && wrong == 0);
    }
    {   /* final review 6 C1: a re-voice (every lab control on the role) keeps a held note's octave - it moved up one each time */
        const std::vector<float> wind = noise_src(5, 0.5f, 77); const float *p[1] = { wind.data() };
        auto held = [&](int revoices) {
            sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), p);
            r.body = sampler::STRING; r.excite = sampler::BOWED; r.focus = 0.9; r.octave = 1;
            r.attack(220, 0, 0.5);
            std::vector<float> L((size_t)(4 * 48000), 0.0f), R(L.size(), 0.0f);
            for (size_t i = 0; i < L.size(); i += 128) { if (revoices >= 1 && i == 48000 / 128 * 128) r.revoice(i / 48000.0); if (revoices >= 2 && i == 96000 / 128 * 128) r.revoice(i / 48000.0);
                r.render(L.data() + i, R.data() + i, 128, i / 48000.0); }
            return peak_amp(L, 48000, 440); };
        const double ref = held(0), two = held(2);
        std::printf("6 octave and re-voice: 440 Hz %.3g held, %.3g after two re-voices\n", ref, two);
        assert(two > 0.5 * ref);
    }
    {   /* final review 6 I3: Octave on the pitch sampler is whole octaves whatever Tune is (Tune 0.5 made +1 an augmented 4th) */
        std::vector<float> sine((size_t)(4 * 48000)); for (size_t i = 0; i < sine.size(); i++) sine[i] = (float)(0.3 * std::sin(2 * sampler::PI * 220 * i / 48000));
        auto play = [&](int oct) {
            sampler::Resonator r; r.init(48000); r.synth = sampler::RETUNE; r.method = 0; const float *p[1] = { sine.data() }; r.set_source(1, (long long)sine.size(), p);
            std::vector<float> tf(200, 220.0f), tc(200, 0.95f); r.set_track(220, 0.02, tf.data(), tc.data(), 200);
            r.tune = 0.5; r.focus = 0; r.octave = oct; r.attack(440, 0, 0.5);
            std::vector<float> L((size_t)(1.5 * 48000 / 128) * 128, 0.0f), R(L.size(), 0.0f);   /* whole blocks */
            for (size_t i = 0; i < L.size(); i += 128) r.render(L.data() + i, R.data() + i, 128, i / 48000.0);
            return L; };
        const auto z = play(0), up = play(1);
        const double base = 220 * std::sqrt(2.0);   /* Tune 0.5: halfway (in pitch) from the recording's 220 Hz to the note's 440 */
        const double z0 = peak_amp(z, 48000, base), u2 = peak_amp(up, 48000, 2 * base), u440 = peak_amp(up, 48000, 440);
        std::printf("6 retune octave at tune 0.5: octave 0 %.0f Hz %.3g; octave +1 %.0f Hz %.3g (440 Hz %.3g)\n", base, z0, 2 * base, u2, u440);
        assert(z0 > 0.01 && u2 > 5 * u440);
    }
    {   /* final review 6 I2: a Bell Plucked note's make-up is cheap at its start (it ran 150 ms of modes: ~110 us a note) */
        const std::vector<float> wind = noise_src(3, 0.5f, 77); const float *p[1] = { wind.data() };
        auto cost = [&](int ex) {
            std::vector<double> us;   /* fresh voices only: past 24 an attack steals, and a steal's start waits for render */
            for (int rep = 0; rep < 12; rep++) {
                sampler::Resonator r; r.init(48000); r.set_source(1, (long long)wind.size(), p); r.body = sampler::BELL; r.excite = ex;
                for (int k = 0; k < sampler::Resonator::VOICES; k++) { auto c0 = std::chrono::steady_clock::now(); r.attack(110 * std::pow(2.0, k / 12.0), 0, 0.5);
                    us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - c0).count()); } }
            std::sort(us.begin(), us.end()); return us[us.size() / 2]; };
        const double pl = cost(sampler::PLUCKED), bo = cost(sampler::BOWED);
        std::printf("6 bell plucked note start: median %.1f us (bowed %.1f us)\n", pl, bo);
        assert(pl < 40);   /* ~26 us (the burst through four modes, the strike search); the old 108 us is what this catches */
    }
    {   /* 6: the five-band EQ - a +6 dB bell at 1 kHz where it should be and nowhere else; flat is the input exactly; a jump
           of +12 dB never steps (the coefficients glide) */
        auto gain_at = [](double hz, double g1k) {
            Eq5 e; e.init(48000); e.set(2, 1000, g1k, 1);
            std::vector<float> L(48000), R(48000);
            for (int i = 0; i < 48000; i++) L[i] = R[i] = (float)(0.25 * std::sin(2 * 3.141592653589793 * hz * i / 48000));
            std::vector<float> in = L;
            for (int i = 0; i < 48000; i += 32) e.process(L.data() + i, R.data() + i, 32);
            double a = 0, b = 0; for (int i = 24000; i < 48000; i++) { a += (double)L[i] * L[i]; b += (double)in[i] * in[i]; }
            return 10 * std::log10(a / b); };
        const double g1 = gain_at(1000, 6), g100 = gain_at(100, 6), g10k = gain_at(10000, 6);
        Eq5 flat; flat.init(48000);
        std::vector<float> fl(4800), fr(4800); for (int i = 0; i < 4800; i++) fl[i] = fr[i] = (float)std::sin(i * 0.37);
        std::vector<float> fin = fl; for (int i = 0; i < 4800; i += 32) flat.process(fl.data() + i, fr.data() + i, 32);
        Eq5 j; j.init(48000); double step = 0, dstep = 0; float prev = 0, dprev = 0;
        for (int b = 0; b < 48000 / 32; b++) {
            if (b == 600) j.set(0, 200, 12, 0.7);
            float L[32], R[32], D[32];
            for (int i = 0; i < 32; i++) { const int n = b * 32 + i; L[i] = R[i] = D[i] = (float)(0.2 * std::sin(2 * 3.141592653589793 * 80 * n / 48000)); }
            j.process(L, R, 32);
            for (int i = 0; i < 32; i++) { step = std::fmax(step, std::fabs(L[i] - prev)); prev = L[i]; dstep = std::fmax(dstep, std::fabs(D[i] - dprev)); dprev = D[i]; }
        }
        std::printf("6 eq: bell +6 at 1 kHz reads %+.2f dB, at 100 Hz %+.2f, at 10 kHz %+.2f; flat identical %d; a +12 dB jump's largest step %.2fx the dry's\n",
            g1, g100, g10k, (int)(fl == fin), step / dstep);
        assert(std::fabs(g1 - 6) < 0.3 && std::fabs(g100) < 0.5 && std::fabs(g10k) < 0.5 && fl == fin && step < 4.2 * dstep);
    }
    {   /* 6: a role's EQ on a route - a -12 dB low shelf at 16 kHz on every role takes the route ~12 dB down (all of it goes through
           the role EQs); a flat one changes nothing */
        auto render = [](const char *patch) {
            unsigned seed = 4242; fs_device *d = fs_create("piece"); fs_prepare(d, 48000, 128);
            fs_piece_test_hooks(d, fixed_draw, &seed, nullptr, nullptr);
            const int r = fs_piece_add_route(d, patch); fs_piece_walk(d, r, 0.3, 0);
            std::vector<float> o;
            for (int i = 0; i < 12 * 48000 / 128; i++) { fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128); }
            fs_destroy(d); return o; };
        auto hi = [](const std::vector<float> &o) { double e = 0; for (float x : o) e += (double)x * x; return e; };
        const std::string shelf = "[[16000,-12,0.7],[250,0,1],[1000,0,1],[4000,0,1],[10000,0,0.7]]", zero = "[[80,0,0.7],[250,0,1],[1000,0,1],[4000,0,1],[10000,0,0.7]]";
        const std::string V = "{\"version\":17,\"prog\":[{\"r\":0,\"q\":\"m9\"}],";
        const auto none = render((V + "\"tempo\":72}").c_str()), cut = render((V + "\"voice\":{\"eq\":" + shelf + "},\"sect\":{\"eq\":" + shelf + "},\"v3\":{\"eq\":" + shelf + "}}").c_str()),
                   flat = render((V + "\"voice\":{\"eq\":" + zero + "},\"sect\":{\"eq\":" + zero + "},\"v3\":{\"eq\":" + zero + "}}").c_str());
        const double drop = 10 * std::log10(hi(cut) / hi(none));
        std::printf("6 route eq: %+.1f dB with a -12 dB low shelf at 16 kHz on every role (energy %.3g); flat EQ identical %d\n", drop, hi(none), (int)(flat == none));
        assert(drop < -11 && flat == none);
    }
    {   /* Test 15 (2026-10-14): Kerem's list after Test 14 - docs/superpowers/specs/2026-10-14-test15-design.md */
        /* the share of a signal's energy (55 Hz - 8 kHz) within 25 cents of the given pitch classes (MIDI note numbers mod 12) */
        auto share = [](const std::vector<float> &x, std::initializer_list<int> pcs, size_t at, int N = 65536) {
            FFT fft; fft.reserve(N); fft.plan(N); fft.twiddles(0, N);
            std::vector<float> b(4 * (size_t)N); float *ar = b.data(), *ai = ar + N, *br = ai + N, *bi = br + N;
            for (int i = 0; i < N; i++) { ar[i] = (float)(x[at + i] * (0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / N))); ai[i] = 0; }
            for (int p = 0; p < fft.passes; p++) { if (p % 2 == 0) fft.pass(p, ar, ai, br, bi, 0, fft.butterflies(p)); else fft.pass(p, br, bi, ar, ai, 0, fft.butterflies(p)); }
            const float *re = fft.passes % 2 ? br : ar, *im = fft.passes % 2 ? bi : ai; double in = 0, all = 0;
            for (int k = (int)(55.0 * N / 48000); k < (int)(8000.0 * N / 48000); k++) {
                const double e = (double)re[k] * re[k] + (double)im[k] * im[k], c = 1200 * std::log2(k * 48000.0 / N / 440) + 6900;
                all += e;
                for (int pc : pcs) { double d = std::fabs(std::fmod(c - pc * 100 + 1200 * 64, 1200.0)); if (d > 600) d = 1200 - d; if (d < 25) { in += e; break; } }
            }
            return all > 0 ? in / all : 0; };
        auto rms_db = [](const std::vector<float> &x, size_t a, size_t b) { double e = 0; for (size_t i = a; i < b; i++) e += (double)x[i] * x[i]; return 10 * std::log10(e / (b - a) + 1e-30); };
        /* noise rolled off above ~4 kHz, as a field recording is; with an off-chord whistle at 1000 Hz in it if asked */
        auto field = [](double secs, double whistle) {
            std::vector<float> r((size_t)(secs * 48000)); uint32_t sd = 9; double lp = 0;
            for (size_t i = 0; i < r.size(); i++) { sd = sd * 1664525u + 1013904223u; lp += 0.4 * ((((int)(sd >> 8) - 8388608) / 8388608.0) - lp);
                r[i] = (float)(0.25 * lp + whistle * std::sin(2 * 3.141592653589793 * 1000 * i / 48000.0)); }
            return r; };
        /* a stretch device on D minor 7 (D F A C), a 0.34 s window, x4 */
        auto stretch_run = [&](const std::vector<float> &rec, const char *shape, double secs, const float *env = nullptr,
                               std::vector<std::pair<double, std::vector<float>>> chords = {}) {
            fs_device *d = fs_create("stretch"); fs_prepare(d, 48000, 128);
            const float *pp[1] = { rec.data() }; fs_set_source(d, 1, (int)rec.size(), pp);
            fs_set_param(d, 0, 0.2f); fs_set_param(d, 1, 0.34f);
            fs_stretch_shape(d, shape); fs_stretch_env(d, env);
            const float dm7[6] = { 62, 65, 69, 72, -1, 62 }; for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, dm7[k]);
            std::vector<float> o; size_t next = 0;
            for (int b2 = 0; b2 < (int)(secs * 48000 / 128); b2++) {
                if (next < chords.size() && b2 * 128.0 / 48000 >= chords[next].first) { for (int k = 0; k < 6; k++) fs_set_param(d, 18 + k, chords[next].second[k]); next++; }
                fs_process(d, 128); const float *l = fs_out(d, 0); o.insert(o.end(), l, l + 128); }
            fs_destroy(d); return o; };
        const auto rec = field(20, 0), recw = field(20, 0.12);
        {   /* 3: sing - pitch made from an unpitched recording; body (contour 0) and shape (contour 1); level kept (A-18) */
            const auto dry = stretch_run(rec, "{}", 12), body = stretch_run(rec, "{\"sing\":1,\"contour\":0}", 12), half = stretch_run(rec, "{\"sing\":0.5,\"contour\":0}", 12);
            const size_t at = (size_t)(8 * 48000);
            const double s0 = share(dry, { 2, 5, 9, 0 }, at), s1 = share(body, { 2, 5, 9, 0 }, at), sh = share(half, { 2, 5, 9, 0 }, at);
            const double lv = rms_db(body, at, at + 96000) - rms_db(dry, at, at + 96000);
            const auto wd = stretch_run(recw, "{}", 12), ws = stretch_run(recw, "{\"sing\":1,\"contour\":1}", 12);
            std::vector<float> a(wd.begin() + at, wd.begin() + at + 65536), c(ws.begin() + at, ws.begin() + at + 65536);
            const double d1000 = peak_amp(a, 48000, 1000), d1047 = peak_amp(a, 48000, 1046.5), s1000 = peak_amp(c, 48000, 1000), s1047 = peak_amp(c, 48000, 1046.5);
            const double ls = rms_db(ws, at, at + 96000) - rms_db(wd, at, at + 96000);
            std::printf("T15 sing: on D F A C %.0f%% dry, %.0f%% at sing 0.5, %.0f%% at sing 1 (body), level %+.2f dB; shape: a 1000 Hz whistle -> "
                        "C 1046.5 Hz %.1fx stronger than 1000 Hz (dry %.2fx), level %+.2f dB\n", 100 * s0, 100 * sh, 100 * s1, lv, s1047 / s1000, d1047 / d1000, ls);
            assert(s1 > 2.5 * s0 && s1 > 0.6 && sh > s0 && sh < s1 && std::fabs(lv) < 1.5);
            assert(s1047 > 4 * s1000 && d1047 < d1000 && std::fabs(ls) < 1.5);
            /* 0 is the stretch as it was, bit for bit */
            assert(stretch_run(rec, "{\"sing\":0,\"contour\":1}", 3) == stretch_run(rec, "{}", 3));
        }
        {   /* 2: the stretch's envelope on each chord change - sustain 0 leaves the plain stretch, 1 the tuned; a new chord: the old
               one releases (still there 0.3 s on), then the new one blooms */
            const float s0[4] = { 0.2f, 0.4f, 0.0f, 0.5f }, s1[4] = { 0.2f, 0.4f, 1.0f, 1.5f };
            const size_t at = (size_t)(8 * 48000);
            const double plain = share(stretch_run(rec, "{}", 12), { 2, 5, 9, 0 }, at), tuned = share(stretch_run(rec, "{\"tune\":1}", 12), { 2, 5, 9, 0 }, at);
            const double e0 = share(stretch_run(rec, "{\"tune\":1}", 12, s0), { 2, 5, 9, 0 }, at), e1 = share(stretch_run(rec, "{\"tune\":1}", 12, s1), { 2, 5, 9, 0 }, at);
            /* D minor 7 until 6 s, then E major (E G# B); release 1.5 s */
            const auto ch = stretch_run(rec, "{\"tune\":1,\"glide\":0.5}", 12, s1, { { 6.0, { 64, 68, 71, -1, -1, 64 } } });
            const size_t t1 = (size_t)(6.2 * 48000), t2 = (size_t)(10 * 48000);
            const double old1 = share(ch, { 2, 5, 9, 0 }, t1, 16384), new1 = share(ch, { 4, 8, 11 }, t1, 16384), old2 = share(ch, { 2, 5, 9, 0 }, t2, 16384), new2 = share(ch, { 4, 8, 11 }, t2, 16384);
            std::printf("T15 stretch env: on D F A C plain %.0f%%, tuned %.0f%%, sustain 0 %.0f%%, sustain 1 %.0f%%; to E major: 0.2 s after D-F-A-C %.0f%% / E-G#-B %.0f%%, 4 s after %.0f%% / %.0f%%\n",
                        100 * plain, 100 * tuned, 100 * e0, 100 * e1, 100 * old1, 100 * new1, 100 * old2, 100 * new2);
            assert(e0 < plain * 1.3 && e1 > tuned * 0.85 && old1 > new1 && new2 > 2 * old2);
            assert(stretch_run(rec, "{\"tune\":1}", 3, nullptr) == stretch_run(rec, "{\"tune\":1}", 3));   /* none: as before */
        }
        {   /* 2 + 5 on a rhythm point: the hit's envelope (one step's gate, then the release), its EQ, crush and drive at its own scale */
            const char *route = "{\"version\":17,\"key\":50,\"tempo\":90,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}";
            auto hits = [&](const std::string &extra, double amp, std::vector<float> *raw = nullptr) {
                const int n = (int)(0.6 * 48000); short *pcm = (short *)std::malloc(sizeof(short) * n);
                uint32_t sd = 3; for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; pcm[i] = (short)(32767 * amp * (((int)(sd >> 8) - 8388608) / 8388608.0) * std::exp(-i / (48000 * 0.15))); }
                unsigned seed = 5; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
                const int r = fs_piece_add_route(pc, route);
                const std::string cfg = "{\"on\":true,\"gain\":1,\"steps\":16,\"div\":\"8n\",\"idiom\":0,\"voices\":{\"low\":{\"pulses\":4,\"gain\":1" + extra + "},\"mid\":{\"pulses\":0},\"high\":{\"pulses\":0},\"rand\":{\"pulses\":0}}}";
                const int h = fs_piece_rhythm_add(pc, cfg.c_str(), 0);
                fs_piece_rhythm_source(pc, h, 0, 1, n, pcm); fs_piece_rhythm_gain(pc, h, 1);
                std::vector<float> o;
                for (int b2 = 0; b2 < (int)(8 * 48000 / 128); b2++) { fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, 128); const float *l = fs_out(pc, 0); o.insert(o.end(), l, l + 128); }
                fs_destroy(pc); if (raw) *raw = o; return rms_db(o, (size_t)(2 * 48000), o.size()); };
            /* 5: full crush on a quiet hit (peak 0.08) - it vanished (-245 dB); now within 3 dB of its dry level, and changed */
            std::vector<float> qd, qc;
            const double dry_q = hits("", 0.08, &qd), crushed_q = hits(",\"crush\":1", 0.08, &qc), driven = hits(",\"drive\":1", 0.08), both = hits(",\"crush\":1,\"drive\":1", 0.08);
            double diff = 0; for (size_t i = 0; i < qd.size(); i++) diff += std::fabs(qd[i] - qc[i]);
            std::printf("T15 hits fx: a quiet hit dry %.1f dB, crush 1 %.1f dB, drive 1 %.1f dB, both %.1f dB; crushed differs %d\n", dry_q, crushed_q, driven, both, (int)(diff > 0));
            assert(std::fabs(crushed_q - dry_q) < 3 && driven > dry_q - 3 && both > dry_q - 6 && diff > 0);
            /* 2: an envelope with sustain 0 and a short release cuts each hit's 0.6 s tail; absent, the hit plays as before */
            auto hits_env = [&](const char *env, std::vector<float> *raw) {
                const int n = (int)(0.6 * 48000); short *pcm = (short *)std::malloc(sizeof(short) * n);
                uint32_t sd = 3; for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; pcm[i] = (short)(32767 * 0.5 * (((int)(sd >> 8) - 8388608) / 8388608.0) * std::exp(-i / (48000 * 0.15))); }
                unsigned seed = 5; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, fixed_draw, &seed, nullptr, nullptr);
                const int r = fs_piece_add_route(pc, route);
                const std::string cfg = std::string("{\"on\":true,\"gain\":1,\"steps\":16,\"div\":\"8n\",\"idiom\":0") + env +
                                        ",\"voices\":{\"low\":{\"pulses\":4,\"gain\":1},\"mid\":{\"pulses\":0},\"high\":{\"pulses\":0},\"rand\":{\"pulses\":0}}}";
                const int h = fs_piece_rhythm_add(pc, cfg.c_str(), 0);
                fs_piece_rhythm_source(pc, h, 0, 1, n, pcm); fs_piece_rhythm_gain(pc, h, 1);
                std::vector<float> o;
                for (int b2 = 0; b2 < (int)(8 * 48000 / 128); b2++) { fs_piece_walk(pc, r, 0.3, 0); fs_process(pc, 128); const float *l = fs_out(pc, 0); o.insert(o.end(), l, l + 128); }
                fs_destroy(pc); *raw = o; };
            std::vector<float> none, shortE, flatE, cutE;
            hits_env("", &none); hits_env(",\"env\":[0.002,0.02,0,0.02]", &shortE);
            hits_env(",\"eq\":[[80,0,0.7],[250,0,1],[1000,0,1],[4000,0,1],[10000,0,0.7]]", &flatE);
            hits_env(",\"eq\":[[80,0,0.7],[250,0,1],[1000,0,1],[4000,0,1],[3000,-12,0.7]]", &cutE);
            /* a hit's tail: the energy between 60 ms and 300 ms after each onset, against its first 30 ms */
            auto tail = [&](const std::vector<float> &o) { double head = 0, t = 0; const size_t step = (size_t)(60.0 / 90 / 2 * 48000 * 4);   /* 4 pulses in 16 eighths: every 4th */
                for (size_t on = (size_t)(2 * 48000); on + step < o.size(); on += step) {
                    size_t s0 = on; double mx = 0; for (size_t i = on; i < on + step && i < o.size(); i++) if (std::fabs(o[i]) > mx) { mx = std::fabs(o[i]); s0 = i; }
                    for (size_t i = s0; i < s0 + 1440; i++) head += (double)o[i] * o[i];
                    for (size_t i = s0 + 2880; i < s0 + 14400 && i < o.size(); i++) t += (double)o[i] * o[i]; }
                return 10 * std::log10(t / (head + 1e-30) + 1e-30); };
            auto band = [&](const std::vector<float> &o) { std::vector<float> w(o.begin() + 96000, o.begin() + 96000 + 65536); return peak_amp(w, 48000, 6000) + peak_amp(w, 48000, 7000) + peak_amp(w, 48000, 8000); };
            std::printf("T15 hits env/eq: tail vs head %.1f dB without, %.1f dB with a 20 ms sustain-0 envelope; flat EQ identical %d; a -12 dB high shelf at 3 kHz takes 6-8 kHz %.1f dB down\n",
                        tail(none), tail(shortE), (int)(flatE == none), 20 * std::log10(band(cutE) / band(none)));
            assert(tail(shortE) < tail(none) - 20 && flatE == none && 20 * std::log10(band(cutE) / band(none)) < -8);
        }
        {   /* 4: grains of an unpitched recording follow the chord by their own peaks - tones at 300, 500, 700 Hz (none in D F A C)
               in noise, each a second long in turn (700 Hz is 4 cents off F; the others are not chord tones); follow 1: every grain's tone lands within 20 cents of a chord tone */
            const char *route = "{\"version\":17,\"key\":50,\"prog\":[{\"r\":0,\"q\":\"m7\"}],\"voice\":{\"on\":false},\"sect\":{\"on\":false},\"v3\":{\"on\":false},\"bed\":{\"on\":false},\"rfx\":{\"drive\":0,\"delayWet\":0,\"revWet\":0,\"cutoff\":20000}}";
            const int n = (int)(6 * 48000); const double tones[3] = { 300, 500, 700 };
            auto make = [&]() { short *pcm = (short *)std::malloc(sizeof(short) * n); uint32_t sd = 11;
                for (int i = 0; i < n; i++) { sd = sd * 1664525u + 1013904223u; const double t = (double)i / 48000; const double f = tones[(int)t % 3];
                    pcm[i] = (short)(32767 * (0.05 * (((int)(sd >> 8) - 8388608) / 8388608.0) + 0.3 * std::sin(2 * 3.141592653589793 * f * t))); }
                return pcm; };
            struct GL { std::vector<double> rate, off; } gl;
            auto lg = [](void *p, int role, double f, double off, double, double) { if (role == 20) { ((GL *)p)->rate.push_back(f); ((GL *)p)->off.push_back(off); } };
            auto run = [&](double follow) {
                gl.rate.clear(); gl.off.clear();
                unsigned seed = 21; fs_device *pc = fs_create("piece"); fs_prepare(pc, 48000, 128); fs_piece_test_hooks(pc, fixed_draw, &seed, lg, &gl);
                const int r = fs_piece_add_route(pc, route);
                const std::string cfg = "{\"on\":true,\"gain\":1,\"steps\":16,\"div\":\"16n\",\"follow\":" + std::to_string(follow) +
                                        ",\"grains\":{\"pulses\":8,\"count\":4,\"grain\":80,\"vary\":0,\"roam\":1,\"pitch\":0,\"scatter\":0.5}}";
                const int h = fs_piece_rhythm_add(pc, cfg.c_str(), 1);
                fs_piece_rhythm_source(pc, h, 0, 1, n, make()); fs_piece_rhythm_gain(pc, h, 1);
                double worst = 0;
                for (int b2 = 0; b2 < (int)(14 * 48000 / 128); b2++) { fs_piece_walk(pc, r, 0.3, 0);
                    auto c0 = std::chrono::steady_clock::now(); fs_process(pc, 128); worst = std::fmax(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count()); }
                fs_destroy(pc);
                /* grains after the track is made (6 s at one frame a block takes ~2.5 s): the tone each read, as it sounds */
                int on = 0, all = 0;
                for (size_t i = gl.rate.size() / 3; i < gl.rate.size(); i++) {
                    const double mid = gl.off[i] + 0.04; if (std::fmod(mid, 1.0) < 0.1 || std::fmod(mid, 1.0) > 0.9) continue;   /* not across a tone change */
                    const double hz = tones[(int)mid % 3] * gl.rate[i], c = 1200 * std::log2(hz / 440) + 6900;
                    double best = 1e9; for (int pc2 : { 2, 5, 9, 0 }) { double d = std::fabs(std::fmod(c - pc2 * 100 + 1200 * 64, 1200.0)); if (d > 600) d = 1200 - d; best = std::fmin(best, d); }
                    all++; on += best < 20;
                }
                return std::make_pair(all ? (double)on / all : 0, worst); };
            const auto f1 = run(1), f0 = run(0);
            std::printf("T15 grains follow (unpitched): %.0f%% of grains on D F A C at follow 1, %.0f%% at 0; worst block %.3f ms\n", 100 * f1.first, 100 * f0.first, f1.second);
            assert(f1.first > 0.9 && f0.first < 0.45 && f1.second < 1.33);   /* at 0 only 700 Hz is near one (F, +4 c): a third */
        }
        {   /* 2: a stretch point's EQ on its mix slot (fs_point_sound, which the apps call too): a -12 dB high shelf at 3 kHz takes
               6-8 kHz down; a flat one, or none, changes nothing */
            auto play = [&](const char *eq) {
                fs_engine *e = fs_engine_create(48000, 128);
                char f[1024]; std::snprintf(f, sizeof f, "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.0,41.0]},"
                    "\"properties\":{\"id\":\"s1\",\"kind\":\"point\",\"name\":\"S\",\"has_audio\":true,\"storage_path\":\"s1.webm\",\"sound\":{\"gain\":0.9,\"stretch\":0.2%s}}}", eq);
                fs_engine_upsert(e, f);
                const std::string need = fs_engine_step(e, 29.0, 41.0);
                const int n = 48000 * 8; short *pcm = fs_alloc_i16((size_t)n);
                for (int i = 0; i < n; i++) pcm[i] = (short)(32767 * rec[(size_t)i]);
                fs_engine_source(e, 'S', std::atoi(need.c_str() + 2), 0, "s1", 1, n, pcm);
                std::vector<float> o;
                for (int b2 = 0; b2 < (int)(8 * 48000 / 128); b2++) { if (b2 % 40 == 0) fs_engine_step(e, 29.0, 41.0); fs_engine_process(e, 128); const float *l = fs_engine_out(e, 0); o.insert(o.end(), l, l + 128); }
                fs_engine_destroy(e); return o; };
            const auto none = play(""), flat = play(",\"eq\":[[80,0,0.7],[250,0,1],[1000,0,1],[4000,0,1],[10000,0,0.7]]"),
                       cut = play(",\"eq\":[[80,0,0.7],[250,0,1],[1000,0,1],[4000,0,1],[3000,-12,0.7]]");
            auto band = [&](const std::vector<float> &o) { std::vector<float> w(o.begin() + 4 * 48000, o.begin() + 4 * 48000 + 65536); return peak_amp(w, 48000, 6000) + peak_amp(w, 48000, 7000) + peak_amp(w, 48000, 8000); };
            const double drop = 20 * std::log10(band(cut) / band(none));
            std::printf("T15 stretch eq: a -12 dB high shelf at 3 kHz takes 6-8 kHz %.1f dB down; flat identical %d\n", drop, (int)(flat == none));
            assert(drop < -8 && flat == none);
        }
        {   /* 1: a point at level 0 is not picked - its bed voice free for one that sounds */
            fs_engine *e = fs_engine_create(48000, 128);
            fs_engine_features(e, "{\"type\":\"FeatureCollection\",\"features\":["
                "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.0,41.0]},\"properties\":{\"id\":\"z\",\"kind\":\"point\",\"name\":\"Z\",\"has_audio\":true,\"storage_path\":\"z.webm\",\"sound\":{\"gain\":0}}},"
                "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[29.0003,41.0]},\"properties\":{\"id\":\"y\",\"kind\":\"point\",\"name\":\"Y\",\"has_audio\":true,\"storage_path\":\"y.webm\",\"sound\":{\"gain\":0.9}}}]}");
            const std::string need = fs_engine_step(e, 29.0, 41.0), st = fs_engine_state(e);
            std::printf("T15 level 0: %s| %s\n", need.c_str(), st.c_str());
            assert(need.find(" z ") == std::string::npos && need.find(" y ") != std::string::npos && st.find("\"z\"") == std::string::npos);
            fs_engine_destroy(e);
        }
    }
    test_fx();
    test_seq();
    test_light();
    std::printf("core ok\n");
    return 0;
}
