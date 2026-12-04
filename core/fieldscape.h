/* Fieldscape sound core: the one C interface the web (WASM), iOS (Swift) and Android (JNI) hosts
   call. Every device - point devices (stretch, grains, rhythm) and route/zone devices (generative
   synths) - sits behind it, so a new device is one file plus one line in the registry, and no
   host changes. Devices never see GPS or the map: the place layer hands them plain 0-1 numbers
   through fs_set_param.

   Buffers are planar, FS_CHANNELS channels of up to maxBlock frames, owned by the device.
   The host writes input into fs_in(), calls fs_process(), and reads fs_out(). */
#ifndef FIELDSCAPE_H
#define FIELDSCAPE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FS_CHANNELS 2

typedef struct fs_device fs_device;

typedef struct {
    const char *id, *name, *unit;
    float min, max, def;
} fs_param;

/* NULL for an unknown id. */
fs_device *fs_create(const char *device_id);
void fs_destroy(fs_device *d);

/* Allocates everything the audio thread will need; nothing allocates after this. */
void fs_prepare(fs_device *d, float sample_rate, int max_block);

/* Smoothed inside the device, so a jump from the host never clicks (rulebook A-2). */
void fs_set_param(fs_device *d, int index, float value);

int fs_param_count(const fs_device *d);
const fs_param *fs_param_info(const fs_device *d, int index);

/* Source material for devices that play a recording (stretch). Host-owned memory, planar, valid
   until replaced; channels 1 feeds both outputs, beyond FS_CHANNELS the rest is ignored. Must be
   at the engine's sample rate. Call it from the audio thread or while stopped. Devices without a
   source ignore it. frames = 0 or samples = NULL clears it (silence). */
void fs_set_source(fs_device *d, int channels, int frames, const float *const *samples);
/* The same, 16-bit: half the memory, read as s / 32768 (identical to the float a 16-bit file gives). */
void fs_set_source_i16(fs_device *d, int channels, int frames, const short *const *samples);

typedef struct {
    int late_frames;        /* frames not ready when their hop began (had to finish in that call) */
    int underruns;          /* fs_process calls that took longer than the audio they produced */
    float max_process_ms;   /* slowest fs_process call */
    long long frames;       /* stretch: frames synthesised by the active window */
    int wraps;              /* stretch: times the read position wrapped past the end of the source */
} fs_stats_t;
void fs_stats(fs_device *d, fs_stats_t *out);

float *fs_in(fs_device *d, int channel);
float *fs_out(fs_device *d, int channel);
void fs_process(fs_device *d, int frames);

/* The master bus: devices summed with smoothed per-slot gains (the walk's fades), then a 5 ms
   lookahead limiter at -1 dBFS, so the output never passes the ceiling (rulebook A-6). The mix
   calls fs_process on its devices; it does not own them. */
typedef struct fs_mix fs_mix;
fs_mix *fs_mix_create(void);
void fs_mix_destroy(fs_mix *m);
void fs_mix_prepare(fs_mix *m, float sample_rate, int max_block, int max_slots);
int fs_mix_add(fs_mix *m, fs_device *d, float sample_rate, float gain);   /* slot, or -1 when full */
void fs_mix_set_gain(fs_mix *m, int slot, float gain);                    /* ramped over ~30 ms */
void fs_mix_set_ramp(fs_mix *m, int slot, float ms);                      /* slower ramps, e.g. GPS-driven fades */
/* The web voice's proximity low-pass (Web Audio biquad, lowpass, Q 1); off until first set. */
void fs_mix_set_lowpass(fs_mix *m, int slot, float hz, float ramp_ms);
/* A point voice's grit, 0-1 (the web's sound.grit): bit crusher into a tanh drive, blended in. */
void fs_mix_set_grit(fs_mix *m, int slot, float amount);
void fs_mix_set_eq(fs_mix *m, int slot, const float *bands);              /* Test 15: [Hz, dB, Q] x5 */
void fs_mix_process(fs_mix *m, int frames);
float *fs_mix_out(fs_mix *m, int channel);
/* Deepest gain reduction since the last call (dB, 0 = none) and samples ever over the ceiling. */
void fs_mix_stats(fs_mix *m, float *min_gain_db, long long *over_ceiling);

/* The mix rendered ahead (core/player.cpp): a thread keeps ~`seconds` of output in a ring and the
   platform's audio callback only copies from it (fs_player_read), so a stall on the phone drains the
   ring instead of the speaker. The hook runs on that thread before each block: the host's source
   handoffs belong there, since it is now the thread that calls the devices. */
typedef struct fs_player fs_player;
fs_player *fs_player_create(fs_mix *m, float sample_rate, float seconds);
void fs_player_on_block(fs_player *p, void (*fn)(void *), void *ctx);
void fs_player_start(fs_player *p);
void fs_player_stop(fs_player *p);
void fs_player_destroy(fs_player *p);
int fs_player_read(fs_player *p, float *left, float *right, int frames);
void fs_player_stats(fs_player *p, long long *underruns, float *worst_block_ms, float *ahead_ms);

/* The place layer (core/place.cpp): position -> the numbers the mix and devices hear. Ported
   from index.html; core/tests/place_test.cpp holds it to the JS. Coordinates are lon, lat. */
#define FS_ZONE_MARGIN 1.3        /* leave a point at 130% of its radius (A-14) */
#define FS_ZONE_COOLDOWN_MS 8000  /* before the same point can be entered again */
#define FS_GPS_ACC_MAX 40         /* metres of reported accuracy a fix must beat */
#define FS_GPS_FADE_FROM 60       /* metres off the route where the walk starts to fade */
#define FS_GPS_LEASH 120          /* metres off the route where it is silent */
#define FS_MAX_VOICES 4           /* recordings sounding at once (BED.maxVoices) */

typedef struct fs_route fs_route;
typedef struct { double dist, t, along, lon, lat; } fs_projection;   /* metres, 0-1, metres, point */
typedef struct { int inside; double fired_at_ms; } fs_zone_state;

double fs_geo_distance(double lon1, double lat1, double lon2, double lat2);   /* haversine, metres */
fs_route *fs_route_create(const double *lonlat, int n);                       /* n points, lon/lat pairs */
void fs_route_destroy(fs_route *r);
double fs_route_length(const fs_route *r);
fs_projection fs_route_project(const fs_route *r, double lon, double lat);
void fs_route_point_along(const fs_route *r, double t, double *lon, double *lat);
int fs_nearest_route(const fs_route *const *routes, int n, double lon, double lat, int current,
                     double margin, fs_projection *out);
double fs_walk_level(double dist, double from, double leash);
double fs_point_proximity(double dist, double radius);
double fs_point_gain(double dist, double radius, double gain);
int fs_point_in_ring(double lon, double lat, const double *ring, int n);       /* pointInRing / placeAt */
int fs_zone_step(fs_zone_state *z, double dist, double radius, double now_ms, double margin, double cooldown_ms);
int fs_pick_voices(const double *dist, const double *radius, const unsigned char *eligible, int n,
                   int max_voices, int radius_first, int *out);

/* Sections (core/sections.cpp): a place cut into n equal-area parts, and which one the walker is
   in, with the web's hold margin. Ported from index.html; core/tests/sections_test.cpp holds it to
   the JS across places.geojson. Rings are lon/lat pairs. */
typedef struct fs_sections fs_sections;
double fs_ring_area(const double *ring, int n);                                   /* m^2, spherical */
int fs_simplify(const double *pts, int n, double tol, double *out);               /* Douglas-Peucker */
int fs_place_frame(const double *const *rings, const int *counts, int nrings, double area_km2, double *out, int *which);
void fs_route_frame(const double *lonlat, int n, double *out8);                   /* no place: the route's padded box */
fs_sections *fs_sections_create(const double *frame, int n_ring, int n);          /* NULL if too small for n */
void fs_sections_destroy(fs_sections *s);
int fs_sections_count(const fs_sections *s);
double fs_sections_width(const fs_sections *s);
double fs_sections_worst(const fs_sections *s);
int fs_sections_iterations(const fs_sections *s);
double fs_sections_weight(const fs_sections *s, int i);
void fs_sections_seed(const fs_sections *s, int i, double *lon, double *lat);
int fs_sections_cell(const fs_sections *s, int i, double *out, int max);
int fs_sections_at(const fs_sections *s, double lon, double lat);
int fs_sections_step(const fs_sections *s, int current, double lon, double lat);
double fs_sections_hold(const fs_sections *s);                                    /* also open world's route margin */

/* The piece (core/piece.cpp): the web walk's generative sound - the Transport, the chord model, the
   route's three voices and their effects, the zones' one-shots, the morphs and the rhythm points
   (hits, grains) - as one device, fs_create("piece"), mixed into an fs_mix slot at gain 1. It applies
   the route's own GPS leash inside. The hosts tell it where the walker is; they make no sound choices.
   Call these from one thread (not the audio thread); they never block the audio thread. */
int fs_piece_add_route(fs_device *d, const char *patch_json);          /* a route's properties.patch -> its index */
void fs_piece_set_route(fs_device *d, int route, const char *patch_json);  /* a setter's edit, heard at once if it plays */
void fs_piece_walk(fs_device *d, int route, double t, double dist);     /* nearest route (-1 none), 0-1 along it, metres off it */
int fs_piece_route(fs_device *d);                                       /* the route whose patch is playing (pacer.routeId) */
int fs_piece_chord(fs_device *d, int *count, char *label, int label_size);
int fs_piece_route_info(fs_device *d, int route, char *out, int size); /* the route card and chord segments: JSON (piece.cpp) */ /* chord playing (-1 none), of count, its name */
int fs_piece_sect_n(fs_device *d);                                      /* its patch's sector count */
int fs_piece_bed_voices(fs_device *d);                                  /* its patch's soundscape voices (0: bed off) */
void fs_piece_sector(fs_device *d, int sector);                         /* the section underfoot (-1 none) */
int fs_piece_sector_now(fs_device *d);                                  /* ... as the piece holds it (reset on a route change) */
/* localCharacter: the recordings in reach, by distance/radius, with their audio.centroid_hz and
   audio.onset_rate (0 / -1 when unknown) */
void fs_piece_character(fs_device *d, int n, const double *dist, const double *radius, const double *centroid_hz, const double *onset_rate);
void fs_piece_zone(fs_device *d, const char *icon);                     /* a plain point's zone entered (zoneFire) */
/* Composition: the zones the walker is inside now (point ids, comma-separated, "" none) and the one just entered ("" none) */
void fs_piece_zones(fs_device *d, const char *inside_csv, const char *entered);
/* Rhythm points (hits, grains): add -> a handle (-1: all four in use), then its gain each fix
   (fs_point_gain), its recordings as they arrive (hits: slots 0-3 low/mid/high/rand; grains: slot 0),
   interleaved 16-bit at the engine's rate in memory from fs_alloc_i16, which the piece then owns.
   remove fades it out; the handle comes back after ~0.4 s. */
int fs_piece_rhythm_add(fs_device *d, const char *rhythm_json, int grains);
void fs_piece_rhythm_gain(fs_device *d, int handle, float gain);
void fs_piece_rhythm_source(fs_device *d, int handle, int slot, int channels, long long frames, short *interleaved);
/* 5: a rhythm source's analysis (f0, hop_s, track [[f0, confidence, ...], ...]): its hits and grains follow the chord */
void fs_piece_rhythm_track(fs_device *d, int handle, int slot, const char *analysis_json);
void fs_piece_rhythm_remove(fs_device *d, int handle);
void fs_piece_rhythm_config(fs_device *d, int handle, const char *rhythm_json);   /* its pattern changed; voice and recordings stay */
/* the morph cells: 7 doubles a cell (shape, voice, dest, seed, value, per second, phase) into out, at most max;
   the piece's clock, the chord root pc, and whether the patch shows them on load. -1: no route playing */
int fs_piece_morphs(fs_device *d, double *out, int max, double *clock, int *root, int *shown);
/* light mode, for a machine that cannot keep up (the web steps it up from the engine's slow blocks): 0 as set (the
   default), 1 light, 2 lighter - fewer voices for a chord (ringing ones ring out), master FX modules glide out (30 ms).
   Real-time safe, no allocation; never stored in a route */
void fs_piece_light(fs_device *d, int level);
void fs_piece_route_gate(fs_device *d, float g);   /* the route's synths and zones on (1) or resting (0), ramped 350 ms */
void fs_piece_solo(fs_device *d, int handle);   /* Listen on a rhythm point: it alone, the route and other points resting (-1: all) */
int fs_piece_chord_notes(fs_device *d, float *notes5, float *root);   /* the chord playing, MIDI, root first; -1 none */
/* The route's master FX, live (mfx::Live: 0-3 LFO phase, 4-7 LFO value, 8 env, 12 chord, 13-21 module levels, 22 in,
   23 out, 24-31 each slot's destination now): 1 while a route plays, else 0. The playing route's tempo (0: none). */
int fs_piece_fx_live(fs_device *d, float *out32);
double fs_piece_tempo(fs_device *d);
/* The tuning a route plays in when its patch does not say (0 equal - the default - or 1 just).
   Only the lab sets it; the live site and the apps keep equal temperament (sample harmony, D1/D8). */
void fs_piece_default_tuning(fs_device *d, int tuning);
/* sample harmony 3a: a sampler role's recording (role 0 voice, 1 sections, 2 third voice; mixed to mono and normalised)
   and its analysis (fs_analyse's JSON) - copied; the audio thread takes them at its next block */
void fs_piece_role_source(fs_device *d, int role, int channels, long long frames, const float *const *pcm);
void fs_piece_role_analysis(fs_device *d, int role, const char *analysis_json);
/* 6b: a voice's sample as the website prepares it (web/lab-roles.js prepare): the first 30 s, its silences cut (50 ms
   blocks, a block sounds at the loudest one's -40 dB, silent runs under 0.25 s kept, 5 ms raised-cosine joins), its pitch
   track's frames in cut blocks dropped - then fs_piece_role_source / _analysis. pcm planar at the piece's rate; analysis
   may be null. The apps' one call per voice. */
void fs_piece_role_sample(fs_device *d, int role, int channels, long long frames, const float *const *pcm, const char *analysis_json);
/* 6b: the splice alone (FsRoles.compactData's samples): out[c] hold frames each; kept gets each 50 ms block's 1/0 (up to
   kept_max); returns the compacted length. */
long long fs_role_compact(const float *const *pcm, int channels, long long frames, double sr, float *const *out, unsigned char *kept, int kept_max);
/* 3c.1: each role's level (dB, >= -120) and sounding note frequencies: [level, count, f1..f_max] for voice, sect, v3.
   Returns 3 * (2 + max_notes). Called on the audio thread, between renders. */
int fs_piece_roles(fs_device *d, float *out, int max_notes);
/* 8a: a rhythm point (handle) - its level (dB, ~0.1 s) and its recent grains: out[0] level, out[1] count, then (age s, place, length)
   per grain, places and lengths as fractions of the recording, newest first, at most max. -1 for no such point. */
int fs_piece_point(fs_device *d, int handle, float *out, int max);
/* seq 1: a grid point's place in its form: out4 = order index, bar in section, pass, step playing (Melody: -1 none now - between steps, in the breath, a rest section;
   seq 2, hits: the step count since the section's start, held between steps). 1 a grid point, 0 not, -1 no such handle. */
int fs_piece_form(fs_device *d, int handle, float *out4);
/* seq 2: a grid hits point's four hits: out16[s*4] = hit s's own step (n mod its cycle; -1 none), out16[s*4+1..3] = this loop's
   mutation mask (bits 0-21, 22-43, 44-63, each a float). 1 a grid hits point, 0 not, -1 no such handle. */
int fs_piece_hits(fs_device *d, int handle, float *out16);
/* A route's progression for the lab's audition bench: each chord's notes (MIDI) and their frequencies
   in the given tuning (0 equal, 1 just), plus the scale of one section's mode. JSON into out; returns
   the length needed, and writes nothing if size is too small. */
int fs_harmony_progression(const char *patch_json, int tuning, int sector, char *out, int size);
/* Sample harmony: a recording's pitch over time (YIN, 40 ms windows every 20 ms), how sure it is,
   its brightness, a pitched/unpitched verdict, a loop for sustaining it and one period for FM/AM.
   Mono float at its own rate; JSON into out; returns the length needed (writes nothing if too small). */
int fs_analyse(const float *mono, long long frames, double rate, char *out, int size);
/* The lab's audition bench on the engine (sample harmony 2a): device "bench" holds one sampler synth (the
   Resonator), its recording (fs_set_source / _i16) and settings (params: body, excite, focus, colour,
   tune, attack, release, offset). Notes at device seconds; the clock; stop (a 5 ms fade); and how far the
   output at hz stands above the spectrum around it, in dB ("pitch created"). */
void fs_bench_note(fs_device *d, double hz, double at_s, double dur_s, double vel);
void fs_bench_stop(fs_device *d);
double fs_bench_time(fs_device *d);
double fs_bench_created(fs_device *d, double hz);
/* the last 65536 output samples, oldest first, into dst (65536 floats): a copy for the page to measure - the
   measuring itself never runs on the audio thread. Returns the count. */
int fs_bench_ring(fs_device *d, float *dst);
/* A stretch device's shaping from a point's properties.sound.shape (JSON text; NULL or "" = none, all
   dry), and the piece's chord onto it (tune and layers follow the route; call it often - a chord
   changes on the bar, not on a GPS fix). */
void fs_stretch_shape(fs_device *stretch, const char *shape_json);
void fs_stretch_chord(fs_device *stretch, fs_device *piece);
void fs_stretch_env(fs_device *stretch, const float *env);   /* Test 15: [a s, d s, s, r s] on each chord change; null: none */
/* Test 15: a stretch point's properties.sound - its "eq" on the mix slot, its "env" in the stretch (the web engine and both apps) */
void fs_point_sound(fs_mix *mix, int slot, fs_device *stretch, const char *sound_json);
/* Sample harmony 5: a stretch's recording's pitch track (f0 and confidence every hop s); follow >= 0 sets how far a
   pitched recording follows the chord (0 = as recorded) */
void fs_stretch_track(fs_device *stretch, const float *f0s, const float *confs, int n, double hop, float follow);
short *fs_alloc_i16(size_t n);
/* tests: replace the random stream, and hear every note the steps choose (role 0 bass, 1 top,
   2 sector, 3 third, 4 water zone, 5 zone) */
long long fs_piece_test_fx_runs(fs_device *d);   /* tests: how many chunks the master FX engine has run */
/* tests: how many buffers the piece keeps (6b final review I2: a replaced voice sample is freed) */
int fs_piece_test_kept(fs_device *d);
void fs_piece_test_hooks(fs_device *d, double (*rnd)(void *), void *rnd_ctx,
                         void (*on_note)(void *, int, double, double, double, double), void *note_ctx);
void fs_piece_test_walk(fs_device *d, double seconds);                 /* tests: walk the route over this long */
/* tests: a patch's route-layer gains (comp_gains) per voice into out[3], its simulation free_bars of Free and bars of the
   style, step s apart (0: the core's own) */
void fs_piece_test_gains(const char *patch_json, int free_bars, int bars, double step, float *out);
/* tests: route i's route-layer gains as the piece read them (its memo warm) into out[3] */
void fs_piece_test_route_gains(fs_device *d, int i, float *out);
void fs_piece_test_rgains(const char *patch_json, float *out);                /* tests: the relation gains (12 relations x 3 voices; 0: none) of a patch read fresh */
void fs_piece_test_route_rgains(fs_device *d, int route, float *out);   /* tests: the same, of a route in the piece (memo as the read left it) */
/* tests: a point's rhythm JSON as rhythm_of reads it - melody's patterns, chain, phrase rules, the form - printed as JSON into out */
void fs_piece_test_rhythm_cfg(const char *rhythm_json, char *out, int size);

/* The whole walk in one object (core/engine.cpp): four stretch slots + the piece + the mix, and the
   walk logic that drives them (updateBed, worldMove, zones, sections, rhythm points). Hand it the
   published features and the places once, then positions; fetch what fs_engine_step lists
   ("S slot id path" / "R handle slot id path" per line) and give it back decoded. All calls from one
   thread (the web worklet's audio thread). fs_engine_state: JSON for the screen. */
typedef struct fs_engine fs_engine;
fs_engine *fs_engine_create(float sample_rate, int max_block);
void fs_engine_destroy(fs_engine *e);
void fs_engine_features(fs_engine *e, const char *geojson);
void fs_engine_places(fs_engine *e, const char *geojson);
/* a setter's edit, heard at the next step: one feature new or changed (a Feature), or deleted by id */
void fs_engine_upsert(fs_engine *e, const char *feature_json);
void fs_engine_remove(fs_engine *e, const char *id);
const char *fs_engine_step(fs_engine *e, double lon, double lat);
void fs_engine_source(fs_engine *e, int kind, int index, int sub, const char *id, int channels, long long frames, short *interleaved);
/* 5: the analysis of a recording the engine asked for (as fs_engine_source's kind/index/sub/id) */
void fs_engine_source_track(fs_engine *e, int kind, int index, int sub, const char *id, const char *analysis_json);
void fs_engine_process(fs_engine *e, int frames);
/* the engine's own timing: underruns = fs_engine_process calls slower than the audio they made (on the web the clock is
   Date.now(), millisecond-coarse), max_process_ms = the slowest since the last call; the rest 0 */
void fs_engine_stats(fs_engine *e, fs_stats_t *out);
float *fs_engine_out(fs_engine *e, int channel);
const char *fs_engine_state(fs_engine *e);
/* live reads for the screen, ~30 times a second: the piece's morph cells (fs_piece_morphs), the chord
   and the route playing (-1: none) */
int fs_engine_morphs(fs_engine *e, double *out, int max, double *clock, int *root, int *shown);
/* the FX live values (fs_piece_fx_live): which 0 the route's master, 1 the watched point (Part 2; 0 until then) */
int fs_engine_fx_live(fs_engine *e, int which, float *out32);
int fs_engine_chord(fs_engine *e, int *count, char *label, int size);
int fs_engine_route(fs_engine *e);
/* Listen: that point (stretch or rhythm) alone at its full level from any distance, the route's synths and every
   other point resting; "" lets go. The next fs_engine_step applies it. */
void fs_engine_solo(fs_engine *e, const char *id);
/* The live mixer (the cards' mute / solo, not saved): ids one per line; "route" is the route's own sound.
   Mute wins over solo; with anything soloed only what is soloed plays. Heard at the next step. */
void fs_engine_mixer(fs_engine *e, const char *mute, const char *solo);
/* What plays: 0 routes and points, 1 routes only (with their sections and zones), 2 points only. */
void fs_engine_playback(fs_engine *e, int mode);
void fs_engine_light(fs_engine *e, int level);   /* fs_piece_light on the engine's piece */
/* Sample harmony 3c: a role's recording and its analysis for the engine's route sound (lab mode). role 0 voice,
   1 second voice, 2 third voice; the page sends the walker's route's samples when that route changes. */
void fs_engine_role_source(fs_engine *e, int role, int channels, long long frames, const float *const *pcm);
void fs_engine_role_analysis(fs_engine *e, int role, const char *analysis_json);
int fs_engine_roles(fs_engine *e, float *out, int max_notes);
/* 8a: the point the screen shows ("" none); fs_engine_point: its level, and a rhythm point's recent grains (as fs_piece_point) */
void fs_engine_watch(fs_engine *e, const char *id);
int fs_engine_point(fs_engine *e, float *out, int max);
/* seq 1: the watched point's form position (as fs_piece_form); -1 none watched or not playing */
int fs_engine_form(fs_engine *e, float *out4);
/* seq 2: the watched point's hits (as fs_piece_hits); -1 none watched or not playing */
int fs_engine_hits(fs_engine *e, float *out16);

/* Whole-recording resampling at load (core/resample.cpp): windowed sinc, 16-bit in and out. */
long long fs_resample_length(long long frames, double from_rate, double to_rate);
void fs_resample_i16(const short *in, long long frames, double from_rate, short *out, double to_rate);

/* WebM/Opus demuxing (core/webm.cpp) for platforms that decode Opus but cannot open WebM (iOS).
   Returns the packet count (writing at most `max` offsets/sizes into the data; call once with
   max 0 to size the arrays), or -1 not WebM, -2 no Opus track, -3 laced blocks. Trim pre_skip
   samples from the start of the decoded audio, less whatever the decoder already dropped
   (total_samples minus what it returned). */
typedef struct { int channels, pre_skip, sample_rate; long long total_samples; } fs_webm_info;   /* samples: all packets, before pre-skip */
int fs_webm_opus(const unsigned char *data, size_t n, fs_webm_info *info, unsigned *offsets, unsigned *sizes, int max);
int fs_opus_packet_samples(const unsigned char *packet, size_t len);   /* 48 kHz samples, from the TOC byte */

#ifdef __cplusplus
}
#endif

#endif
