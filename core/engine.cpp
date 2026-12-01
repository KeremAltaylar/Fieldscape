/* The whole walk in one object (fs_engine): the four stretch slots, the piece, the mix and its
   limiter, and the walk logic that drives them - index.html's worldMove / updateBed / ensureVoice /
   updateRhythms / pacerCheckZones / sectorUpdate / localCharacter, over the core's place functions.
   A host hands it the published features once, then positions; it answers with the recordings it
   needs (fs_engine_step's list) and takes them back decoded (fs_engine_source).

   Threads: every call from one thread - the web's AudioWorklet calls all of them from the audio
   thread, between fs_engine_process calls. (iOS and Android keep their own walk code for now.) */
#include "fieldscape.h"
#include "json.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

const int SLOTS = 4;

std::string dump(const Json *j) {   /* back to text for the piece's own parser */
    if (!j) return "{}";
    switch (j->kind) {
    case Json::NUL: return "null";
    case Json::BOOL: return j->b ? "true" : "false";
    case Json::NUM: { char b[32]; std::snprintf(b, sizeof b, "%.17g", j->num); return b; }
    case Json::STR: { std::string o = "\""; for (char c : j->str) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o + "\""; }
    case Json::ARR: { std::string o = "["; for (size_t i = 0; i < j->arr.size(); i++) { if (i) o += ","; o += dump(&j->arr[i]); } return o + "]"; }
    default: {
        std::string o = "{";
        for (size_t i = 0; i < j->obj.size(); i++) { if (i) o += ","; Json k; k.kind = Json::STR; k.str = j->obj[i].first; o += dump(&k) + ":" + dump(&j->obj[i].second); }
        return o + "}";
    }
    }
}
std::string esc(const std::string &s) { Json k; k.kind = Json::STR; k.str = s; return dump(&k); }

struct Point {                        /* a soundscape recording: a stretch voice */
    std::string id, name, path;
    double lon, lat, radius, gain, brightest;
    float stretch, window_s, grit, freeze, onset;
    bool sounds;
    std::string shape;                /* properties.sound.shape as JSON (fs_stretch_shape) */
    std::string sound = "{}";         /* Test 15: properties.sound as JSON, for its eq and env (fs_point_sound) */
};
struct Spot { std::string icon; double lon, lat, radius, zoneR, centroid, onsets; bool audio, plain; fs_zone_state zone{}; std::string id; bool comp_in = false; };
struct Beat { std::string id, name; double lon, lat, radius, gain; int grains;   /* 0 hits, 1 grains, 2 melody */ std::string json; std::vector<std::string> paths; std::vector<char> have; };
struct Park { std::string name; std::vector<std::vector<double>> rings; double area; };
struct Slot {
    fs_device *dev = nullptr;
    std::string id;                   /* the point whose recording it holds, "" none */
    bool active = false;              /* sounding for that point now; else idle, kept VOICE_RELEASE s */
    bool loaded = false;
    float earned = 0;
    double released_at = -1e9;
    short *planar[2] = { nullptr, nullptr };
};

}

struct fs_engine {
    float sr = 48000;
    int slow = 0; float slow_ms = 0;   /* fs_engine_stats: blocks slower than their audio, the slowest since the last ask */
    fs_mix *mix = nullptr;
    fs_device *piece = nullptr;
    Slot slot[SLOTS];
    std::vector<Point> points;
    std::vector<fs_route *> routes; std::vector<std::string> route_names;
    std::vector<std::string> route_ids; std::vector<char> route_alive;   /* a deleted route stays, dead: its index is the piece's */
    std::vector<Spot> spots; std::vector<Beat> beats; std::vector<Park> parks;
    std::map<std::string, int> handle;
    fs_sections *sections = nullptr;
    int park = -1; double place_lon = 1e9, place_lat = 1e9;
    long long frames = 0;
    std::string loads, state;
    std::vector<std::string> rhythm_names;
    std::string route_name;
    std::string zones_sent;           /* the inside-set last given to the piece */
    std::string solo;                 /* Listen: that point alone ("" none) */
    std::vector<std::string> mute_ids, solo_ids;   /* the live mixer (fs_engine_mixer); "route" is the route */
    int playback = 0;                 /* 0 both, 1 routes only, 2 points only */
    float route_gate_sent = 1;
    /* 1 if this source is heard through the mixer and the playback choice, else 0 */
    float gate(const std::string &id, bool route) const {
        if (playback == (route ? 2 : 1)) return 0;
        for (auto &m : mute_ids) if (m == id) return 0;
        if (solo_ids.empty()) return 1;
        for (auto &m : solo_ids) if (m == id) return 1;
        return 0;
    }
    std::string watch; double watch_ms = 0;   /* 8a: the point whose panel is open - its level for the meter */
    double now() const { return (double)frames / sr; }
};

static void free_slot_source(Slot &s) {
    fs_set_source_i16(s.dev, 0, 0, nullptr);
    for (auto &p : s.planar) { std::free(p); p = nullptr; }
}

/* Test 15: a stretch point's EQ (on its mix slot) and its chord envelope (in the stretch) */
static void point_shape(fs_engine *e, int s, const Point &p) { fs_point_sound(e->mix, s, e->slot[s].dev, p.sound.c_str()); }

extern "C" {

fs_engine *fs_engine_create(float sr, int max_block) {
    fs_engine *e = new fs_engine();
    e->sr = sr;
    e->mix = fs_mix_create();
    fs_mix_prepare(e->mix, sr, max_block, SLOTS + 1);
    for (int i = 0; i < SLOTS; i++) {
        e->slot[i].dev = fs_create("stretch");
        fs_set_param(e->slot[i].dev, 6, (float)(i + 1));    /* seed: each voice its own phases */
        fs_prepare(e->slot[i].dev, sr, max_block);
        fs_mix_add(e->mix, e->slot[i].dev, sr, 0);
        fs_mix_set_ramp(e->mix, i, 350);                     /* BED.fade */
    }
    e->piece = fs_create("piece");
    fs_prepare(e->piece, sr, max_block);
    fs_mix_add(e->mix, e->piece, sr, 1);
    fs_mix_set_ramp(e->mix, SLOTS, 350);                     /* Listen rests the piece without a click */
    return e;
}

void fs_engine_destroy(fs_engine *e) {
    if (!e) return;
    for (auto &s : e->slot) { free_slot_source(s); fs_destroy(s.dev); }
    fs_destroy(e->piece);
    fs_mix_destroy(e->mix);
    for (auto *r : e->routes) fs_route_destroy(r);
    if (e->sections) fs_sections_destroy(e->sections);
    delete e;
}

/* A point's recording leaves: its slot fades out (the mix's 350 ms ramp) and is never matched again. */
static void retire_point(fs_engine *e, const std::string &id) {
    for (int s = 0; s < SLOTS; s++) {
        Slot &sl = e->slot[s];
        if (sl.id != id) continue;
        fs_mix_set_gain(e->mix, s, 0);
        sl.active = false; sl.released_at = e->now(); sl.id = "~" + id;   /* freed with the idle ones */
    }
}
static void drop_beat(fs_engine *e, const std::string &id) {
    auto it = e->handle.find(id);
    if (it != e->handle.end()) { fs_piece_rhythm_remove(e->piece, it->second); e->handle.erase(it); }
}

/* One feature, new or changed (a setter's edit): what it changed is heard at the next step, and a
   recording that did not change keeps playing - its slot takes the new settings in place. */
static void upsert_one(fs_engine *e, const Json *f) {
    auto find_id = [](const auto &v, const std::string &k) { for (size_t i = 0; i < v.size(); i++) if (v[i].id == k) return (int)i; return -1; };
    const Json *g = f ? f->get("geometry") : nullptr, *p = f ? f->get("properties") : nullptr;
    if (!g || !p) return;
    std::string type = g->s("type", ""), id = p->s("id", "");
    const Json *c = g->get("coordinates");
    if (type == "LineString" && p->s("kind", "") == "route") {
        int idx = -1;
        for (size_t i = 0; i < e->route_ids.size(); i++) if (e->route_ids[i] == id) idx = (int)i;
        fs_route *r = nullptr;
        if (c && c->size()) {
            std::vector<double> flat;
            for (size_t k = 0; k < c->size(); k++) { flat.push_back(c->at(k)->at(0)->num); flat.push_back(c->at(k)->at(1)->num); }
            r = fs_route_create(flat.data(), (int)c->size());
            if (r && fs_route_length(r) <= 0) { fs_route_destroy(r); r = nullptr; }
        }
        std::string patch = dump(p->get("patch"));
        if (idx >= 0) {
            if (!r) { e->route_alive[idx] = 0; return; }
            fs_route_destroy(e->routes[idx]);
            e->routes[idx] = r; e->route_names[idx] = p->s("name", "Route"); e->route_alive[idx] = 1;
            fs_piece_set_route(e->piece, idx, patch.c_str());
            return;
        }
        if (!r) return;
        if (fs_piece_add_route(e->piece, patch.c_str()) < 0) { fs_route_destroy(r); return; }
        e->routes.push_back(r); e->route_names.push_back(p->s("name", "Route"));
        e->route_ids.push_back(id); e->route_alive.push_back(1);
        return;
    }
    if (type != "Point" || !c || c->size() < 2) return;
    const Json *q = p->get("sound"), *a = p->get("audio"), *hits = p->get("hits"), *px = q ? q->get("px") : nullptr;
    std::string mode = p->s("audio_mode", ""), name = p->s("name", "Unnamed point");
    std::vector<std::string> slots;
    std::vector<char> have;
    bool has_hits = false;
    for (const char *k : { "low", "mid", "high", "rand" }) {
        const Json *h = hits ? hits->get(k) : nullptr;
        /* a slot with a recording, on the server (storage_path) or only on this device (a setter's draft) */
        bool on = h && h->kind == Json::OBJ;
        has_hits |= on; slots.push_back(h ? h->s("storage_path", "") : ""); have.push_back(on);
    }
    bool audio = p->flag("has_audio", false);
    double lon = c->at(0)->num, lat = c->at(1)->num, radius = q ? q->n("radius", 140) : 140, gain = q ? q->n("gain", 0.9) : 0.9;
    double centroid = a ? a->n("centroid_hz", 2000) : 2000;
    double fft = px ? std::max(0.0, std::min(1.0, px->n("fft", 0.7))) : 0.7;
    Point P{ id, name, p->s("storage_path", ""), lon, lat, radius, gain,
        std::max(600.0, std::min(14000.0, (centroid > 0 ? centroid : 2000) * 2.2)),
        (float)(q ? q->n("stretch", 0) : 0), (float)(std::pow(2.0, std::round(7 + 10 * fft)) / e->sr),   /* pxBufsize */
        (float)(q ? q->n("grit", 0) : 0), (float)(px && px->flag("freeze", false) ? 1 : 0), (float)(px ? px->n("onset", 0) : 0),
        audio && mode != "hits" && mode != "grains" && mode != "melody" };
    { const Json *sh = q ? q->get("shape") : nullptr; if (sh) P.shape = dump(sh); }   /* Fieldscape's own shaping */
    if (q) P.sound = dump(q);
    Spot S{ p->s("icon", ""), lon, lat, radius, q ? q->n("zoneR", 25) : 25, a ? a->n("centroid_hz", 0) : 0,
            a ? a->n("onset_rate", -1) : -1, audio, !audio && !has_hits && mode != "hits" && mode != "grains" && mode != "melody" };
    S.id = id;

    int pi = find_id(e->points, id);
    if (pi < 0) e->points.push_back(P);
    else {
        bool keep = e->points[pi].path == P.path && P.sounds && e->points[pi].sounds;
        e->points[pi] = P;
        if (!keep) retire_point(e, id);
        else for (int s = 0; s < SLOTS; s++) if (e->slot[s].id == id) {       /* same recording: new settings, no reload */
            fs_set_param(e->slot[s].dev, 0, P.stretch); fs_set_param(e->slot[s].dev, 1, P.window_s);
            fs_set_param(e->slot[s].dev, 2, P.freeze); fs_set_param(e->slot[s].dev, 3, P.onset);
            fs_mix_set_grit(e->mix, s, P.grit);
            fs_stretch_shape(e->slot[s].dev, P.shape.c_str());
            point_shape(e, s, P);
        }
    }
    int si = find_id(e->spots, id);
    if (si < 0) e->spots.push_back(S); else { S.zone = e->spots[si].zone; e->spots[si] = S; }

    const bool whole = mode == "grains" || mode == "melody";   /* the point's one recording, not its hits */
    bool beat = (mode == "hits" && has_hits) || (whole && audio);
    Beat Bt{ id, name, lon, lat, radius, gain, mode == "melody" ? 2 : mode == "grains" ? 1 : 0, dump(p->get("rhythm")),
             whole ? std::vector<std::string>{ p->s("storage_path", "") } : slots,
             whole ? std::vector<char>{ 1 } : have };
    int bi = find_id(e->beats, id);
    if (!beat) { if (bi >= 0) { drop_beat(e, id); e->beats.erase(e->beats.begin() + bi); } return; }
    if (bi < 0) { e->beats.push_back(Bt); return; }
    const Beat &old = e->beats[bi];
    if (old.paths != Bt.paths || old.have != Bt.have || old.grains != Bt.grains) drop_beat(e, id);        /* other recordings: reload */
    else if (old.json != Bt.json && e->handle.count(id)) fs_piece_rhythm_config(e->piece, e->handle[id], Bt.json.c_str());
    e->beats[bi] = Bt;
}

/* The published features (a FeatureCollection; properties carry id and kind). */
void fs_engine_features(fs_engine *e, const char *geojson) {
    Json fc = Json::parse(geojson);
    const Json *fs = fc.get("features");
    for (size_t i = 0; fs && i < fs->size(); i++) upsert_one(e, fs->at(i));
}
/* A setter's edit: one feature, new or changed ... */
void fs_engine_upsert(fs_engine *e, const char *feature_json) {
    Json f = Json::parse(feature_json);
    upsert_one(e, &f);
}
/* ... or deleted. A route stays in the piece, dead, so every other route keeps its index. */
void fs_engine_remove(fs_engine *e, const char *id_c) {
    std::string id = id_c ? id_c : "";
    auto find_id = [](const auto &v, const std::string &k) { for (size_t i = 0; i < v.size(); i++) if (v[i].id == k) return (int)i; return -1; };
    for (size_t i = 0; i < e->route_ids.size(); i++) if (e->route_ids[i] == id) e->route_alive[i] = 0;
    int pi = find_id(e->points, id);
    if (pi >= 0) { retire_point(e, id); e->points.erase(e->points.begin() + pi); }
    int si = find_id(e->spots, id);
    if (si >= 0) e->spots.erase(e->spots.begin() + si);
    int bi = find_id(e->beats, id);
    if (bi >= 0) { drop_beat(e, id); e->beats.erase(e->beats.begin() + bi); }
}

/* The places (places.geojson): placeAt, and the sections of the one underfoot. */
void fs_engine_places(fs_engine *e, const char *geojson) {
    Json fc = Json::parse(geojson);
    const Json *fs = fc.get("features");
    for (size_t i = 0; fs && i < fs->size(); i++) {
        const Json *f = fs->at(i), *g = f->get("geometry"), *p = f->get("properties");
        if (!g) continue;
        Park pk; pk.name = p ? p->s("name", "") : ""; pk.area = p ? p->n("area_km2", 0) : 0;
        std::string type = g->s("type", "");
        const Json *c = g->get("coordinates");
        auto ring = [&](const Json *r) { std::vector<double> v; for (size_t k = 0; r && k < r->size(); k++) { v.push_back(r->at(k)->at(0)->num); v.push_back(r->at(k)->at(1)->num); } return v; };
        if (type == "Polygon" && c && c->size()) pk.rings.push_back(ring(c->at(0)));
        else if (type == "MultiPolygon") for (size_t k = 0; c && k < c->size(); k++) if (c->at(k)->size()) pk.rings.push_back(ring(c->at(k)->at(0)));
        if (!pk.rings.empty()) e->parks.push_back(std::move(pk));
    }
}

/* One position (worldMove). Returns the recordings to fetch, one per line:
   "S <slot> <id> <path>" for a soundscape point, "R <handle> <slot> <id> <path>" for a rhythm point. */
/* The chord playing, to every stretch slot: its tune and layers follow the route. */
static void feed_chord(fs_engine *e) { for (int s = 0; s < SLOTS; s++) fs_stretch_chord(e->slot[s].dev, e->piece); }

const char *fs_engine_step(fs_engine *e, double lon, double lat) {
    e->loads.clear();
    double now = e->now();
    /* the park underfoot (placeAt, re-asked every few metres) and its sections */
    if (fs_geo_distance(e->place_lon, e->place_lat, lon, lat) >= 5) {
        e->place_lon = lon; e->place_lat = lat;
        int here = -1;
        for (int i = 0; i < (int)e->parks.size() && here < 0; i++)
            for (auto &r : e->parks[i].rings) if (fs_point_in_ring(lon, lat, r.data(), (int)r.size() / 2)) { here = i; break; }
        if (here != e->park) {
            e->park = here;
            if (e->sections) { fs_sections_destroy(e->sections); e->sections = nullptr; }
            if (here >= 0) {
                auto &pk = e->parks[here];
                std::vector<const double *> ptrs; std::vector<int> counts; size_t most = 0;
                for (auto &r : pk.rings) { ptrs.push_back(r.data()); counts.push_back((int)r.size() / 2); most = std::max(most, r.size()); }
                std::vector<double> out(most + 8); int which = 0;
                int k = fs_place_frame(ptrs.data(), counts.data(), (int)ptrs.size(), pk.area, out.data(), &which);
                if (k >= 3) e->sections = fs_sections_create(out.data(), k, fs_piece_sect_n(e->piece));
            }
            fs_piece_sector(e->piece, -1);
        }
    }
    /* the route */
    fs_projection proj{};
    /* the living routes only: a deleted one keeps its place in the piece, so indices map back */
    std::vector<const fs_route *> live; std::vector<int> back; int cur = -1, playing = fs_piece_route(e->piece);
    for (size_t i = 0; i < e->routes.size(); i++) if (e->route_alive[i]) { if ((int)i == playing) cur = (int)live.size(); live.push_back(e->routes[i]); back.push_back((int)i); }
    int lr = fs_nearest_route(live.data(), (int)live.size(), lon, lat, cur, fs_sections_hold(e->sections), &proj);
    int r = lr >= 0 ? back[lr] : -1;
    fs_piece_walk(e->piece, r, proj.t, r >= 0 ? proj.dist : INFINITY);
    if (e->sections) {
        int cur = fs_piece_sector_now(e->piece), next = fs_sections_step(e->sections, cur, lon, lat);
        if (next != cur) fs_piece_sector(e->piece, next);
    }
    feed_chord(e);
    /* the soundscape points (updateBed + ensureVoice) */
    size_t np = e->points.size();
    std::vector<double> d(np), rad(np); std::vector<unsigned char> el(np); std::vector<int> picked(std::max<size_t>(np, 1));
    /* Listen: the soloed point is heard as if stood on (dp), and nothing else is picked; d stays the real distance */
    int sp = -1, sb = -1;
    for (size_t i = 0; i < e->points.size() && !e->solo.empty(); i++) if (e->points[i].id == e->solo && e->points[i].sounds) sp = (int)i;
    for (size_t i = 0; i < e->beats.size() && !e->solo.empty(); i++) if (e->beats[i].id == e->solo) sb = (int)i;
    bool soloing = sp >= 0 || sb >= 0;
    fs_mix_set_gain(e->mix, SLOTS, sp >= 0 ? 0 : 1);
    std::vector<double> dp(np);
    for (size_t i = 0; i < np; i++) {
        d[i] = fs_geo_distance(lon, lat, e->points[i].lon, e->points[i].lat); rad[i] = e->points[i].radius;
        /* Test 15: a point at level 0 is not picked - silent for certain, its FFTs not run, its bed voice free for one that sounds */
        el[i] = e->points[i].sounds && e->points[i].gain > 0 && (!soloing || (int)i == sp) && (e->playback != 1 || (int)i == sp);   /* routes only: not picked, not downloaded */
        dp[i] = (int)i == sp ? 0 : d[i];
    }
    int voices = std::min(SLOTS, fs_piece_bed_voices(e->piece));
    int k = fs_pick_voices(dp.data(), rad.data(), el.data(), (int)np, voices, 0, picked.data());
    std::map<std::string, int> want;
    for (int i = 0; i < k; i++) want[e->points[picked[i]].id] = picked[i];
    /* a point that leaves goes idle: faded out, its recording kept VOICE_RELEASE (45 s) in case the
       walker turns back (releaseIdleVoices), then freed */
    for (int s = 0; s < SLOTS; s++) {
        Slot &sl = e->slot[s];
        if (sl.active && !want.count(sl.id)) { fs_mix_set_gain(e->mix, s, 0); sl.active = false; sl.released_at = now; }
        if (!sl.active && !sl.id.empty() && now - sl.released_at > 45) { free_slot_source(sl); sl.id.clear(); sl.loaded = false; }
    }
    for (int i = 0; i < k; i++) {
        const Point &p = e->points[picked[i]];
        int s = -1;
        for (int j = 0; j < SLOTS; j++) if (e->slot[j].id == p.id) s = j;
        if (s >= 0) e->slot[s].active = true;
        else {
            /* an empty slot, else the longest-idle one; never one still fading out (1.2 s) */
            for (int j = 0; j < SLOTS && s < 0; j++) if (e->slot[j].id.empty() && now - e->slot[j].released_at > 1.2) s = j;
            for (int j = 0; j < SLOTS; j++)
                if (s < 0 || !e->slot[s].id.empty())
                    if (!e->slot[j].active && !e->slot[j].id.empty() && now - e->slot[j].released_at > 1.2 &&
                        (s < 0 || e->slot[j].released_at < e->slot[s].released_at)) s = j;
            if (s < 0) continue;
            Slot &sl = e->slot[s];
            sl.id = p.id; sl.active = true; sl.loaded = false;
            free_slot_source(sl);
            fs_set_param(sl.dev, 0, p.stretch); fs_set_param(sl.dev, 1, p.window_s);
            fs_set_param(sl.dev, 2, p.freeze); fs_set_param(sl.dev, 3, p.onset);
            fs_mix_set_grit(e->mix, s, p.grit);
            fs_stretch_shape(sl.dev, p.shape.c_str());
            point_shape(e, s, p);
            fs_stretch_chord(sl.dev, e->piece);
            /* no path yet: a setter's unpublished point, its recording on this device (the page finds it by id) */
            if (p.sounds) e->loads += "S " + std::to_string(s) + " " + p.id + " " + p.path + "\n";
        }
        Slot &sl = e->slot[s];
        sl.earned = (float)fs_point_gain(dp[picked[i]], p.radius, p.gain) * (sp >= 0 ? 1 : e->gate(p.id, false));
        fs_mix_set_gain(e->mix, s, sl.loaded ? sl.earned : 0);
        fs_mix_set_lowpass(e->mix, s, (float)(300 + (p.brightest - 300) * fs_point_proximity(dp[picked[i]], p.radius)), 350);
    }
    /* zones and the recordings' character */
    std::vector<double> cd, cr, cc, co;
    std::string inside, entered;
    for (auto &sp : e->spots) {
        double dist = fs_geo_distance(lon, lat, sp.lon, sp.lat);
        if (sp.audio) { cd.push_back(dist); cr.push_back(sp.radius); cc.push_back(sp.centroid); co.push_back(sp.onsets); }
        const bool was_in = sp.comp_in;   /* composition: geometry only, no chime cooldown */
        sp.comp_in = dist <= sp.zoneR || (sp.comp_in && dist <= sp.zoneR * FS_ZONE_MARGIN);
        if (sp.comp_in) inside += (inside.empty() ? "" : ",") + sp.id;
        if (sp.comp_in && !was_in) entered = sp.id;
        if (dist > sp.radius * FS_ZONE_MARGIN) { sp.zone = fs_zone_state{}; continue; }
        const int ev = fs_zone_step(&sp.zone, dist, sp.zoneR, now * 1000, FS_ZONE_MARGIN, FS_ZONE_COOLDOWN_MS);
        if (ev == 1 && sp.plain) fs_piece_zone(e->piece, sp.icon.c_str());
    }
    if (inside != e->zones_sent || !entered.empty()) { fs_piece_zones(e->piece, inside.c_str(), entered.c_str()); e->zones_sent = inside; }
    fs_piece_character(e->piece, (int)cd.size(), cd.data(), cr.data(), cc.data(), co.data());
    /* rhythm points (updateRhythms) */
    size_t nb = e->beats.size();
    std::vector<double> bd(nb), br(nb); std::vector<unsigned char> bel(nb, 1); std::vector<int> bp(std::max<size_t>(nb, 1));
    for (size_t i = 0; i < nb; i++) {
        bd[i] = (int)i == sb ? 0 : fs_geo_distance(lon, lat, e->beats[i].lon, e->beats[i].lat); br[i] = e->beats[i].radius;
        bel[i] = (!soloing || (int)i == sb) && (e->playback != 1 || (int)i == sb);
    }
    int kb = fs_pick_voices(bd.data(), br.data(), bel.data(), (int)nb, std::min(FS_MAX_VOICES, std::max(fs_piece_bed_voices(e->piece), 1)), 1, bp.data());
    std::map<std::string, bool> bwant;
    for (int i = 0; i < kb; i++) bwant[e->beats[bp[i]].id] = true;
    for (auto it = e->handle.begin(); it != e->handle.end();) {
        if (!bwant.count(it->first)) { fs_piece_rhythm_remove(e->piece, it->second); it = e->handle.erase(it); } else ++it;
    }
    e->rhythm_names.clear();
    for (int i = 0; i < kb; i++) {
        const Beat &b = e->beats[bp[i]];
        e->rhythm_names.push_back(b.name);
        if (!e->handle.count(b.id)) {
            int h = fs_piece_rhythm_add(e->piece, b.json.c_str(), b.grains);
            if (h < 0) continue;
            e->handle[b.id] = h;
            for (size_t s = 0; s < b.paths.size(); s++)
                /* no path yet: a setter's draft, its recording on this device (the page finds it by id) */
                if (b.have[s]) e->loads += "R " + std::to_string(h) + " " + std::to_string(s) + " " + b.id + " " + b.paths[s] + "\n";
        }
        fs_piece_rhythm_gain(e->piece, e->handle[b.id], (float)fs_point_gain(bd[bp[i]], b.radius, b.gain) * (sb >= 0 ? 1 : e->gate(b.id, false)));
    }
    {   const float rg = e->gate("route", true);
        if (rg != e->route_gate_sent) { fs_piece_route_gate(e->piece, rg); e->route_gate_sent = rg; } }
    fs_piece_solo(e->piece, sb >= 0 && e->handle.count(e->beats[sb].id) ? e->handle[e->beats[sb].id] : -1);
    /* what the screen shows */
    /* the route underfoot (its sound crossfades in over 1.5 s), named only within the leash */
    e->route_name = r >= 0 && r < (int)e->route_names.size() && proj.dist <= FS_GPS_LEASH ? e->route_names[r] : "";
    std::string rows;
    for (int i = 0; i < k; i++) {
        const Point &p = e->points[picked[i]];
        bool loaded = false;
        for (auto &sl : e->slot) if (sl.id == p.id && sl.active) loaded = sl.loaded;
        char b[96]; std::snprintf(b, sizeof b, ",\"level\":%.4f,\"dist\":%.1f,\"loaded\":%s}", fs_point_gain(dp[picked[i]], p.radius, 1), d[picked[i]], loaded ? "true" : "false");
        rows += (rows.empty() ? "" : ",") + std::string("{\"id\":") + esc(p.id) + ",\"name\":" + esc(p.name) + b;
    }
    std::string rh, bl;
    for (auto &n : e->rhythm_names) rh += (rh.empty() ? "" : ",") + esc(n);
    for (int i = 0; i < kb; i++) {                /* the rhythm points' levels, for the panel's bars */
        char g[64]; std::snprintf(g, sizeof g, ",\"level\":%.4f,\"dist\":%.1f}", fs_point_gain(bd[bp[i]], e->beats[bp[i]].radius, 1), bd[bp[i]]);
        bl += (bl.empty() ? "" : ",") + std::string("{\"id\":") + esc(e->beats[bp[i]].id) + g;
    }
    const std::string rid = e->route_name.empty() || r < 0 || r >= (int)e->route_ids.size() ? "" : e->route_ids[r];
    e->state = "{\"route\":" + esc(e->route_name) + ",\"route_id\":" + esc(rid) + ",\"place\":" + esc(e->park >= 0 ? e->parks[e->park].name : "") +
               ",\"rows\":[" + rows + "],\"rhythms\":[" + rh + "],\"beats\":[" + bl + "]}";
    return e->loads.c_str();
}

/* A recording the engine asked for, decoded: interleaved 16-bit at the engine's rate, in memory from
   fs_alloc_i16, which the engine then owns. kind 'S': index = slot; 'R': index = rhythm handle, sub =
   its slot. Dropped (and freed) if the point has left since. */
void fs_engine_source(fs_engine *e, int kind, int index, int sub, const char *id, int channels, long long frames, short *inter) {
    if (kind == 'S') {
        if (index < 0 || index >= SLOTS || e->slot[index].id != id || !e->slot[index].active || frames <= 0) { std::free(inter); return; }
        Slot &sl = e->slot[index];
        free_slot_source(sl);
        int c = channels > 1 ? 2 : 1;
        for (int k = 0; k < c; k++) {
            sl.planar[k] = fs_alloc_i16((size_t)frames);
            for (long long i = 0; i < frames; i++) sl.planar[k][i] = inter[i * channels + k];
        }
        std::free(inter);
        const short *ch[2] = { sl.planar[0], sl.planar[1] };
        fs_set_source_i16(sl.dev, c, (int)frames, ch);
        sl.loaded = true;
        fs_mix_set_gain(e->mix, index, sl.earned);      /* sounds now, standing still (A-15) */
    } else {
        auto it = e->handle.find(id);
        if (it == e->handle.end() || it->second != index) { std::free(inter); return; }
        fs_piece_rhythm_source(e->piece, index, sub, channels, frames, inter);   /* read with this stride; channels 0-1 */
    }
}

/* 5: a point recording's analysis - its pitch track to the stretch slot (with the point's follow) or the rhythm handle */
void fs_engine_source_track(fs_engine *e, int kind, int index, int sub, const char *id, const char *json) {
    if (!json) return;
    if (kind == 'S') {
        if (index < 0 || index >= SLOTS || e->slot[index].id != id || !e->slot[index].active) return;
        Json j = Json::parse(json); const Json *tr = j.n("f0", 0) > 0 ? j.get("track") : nullptr; const int n = tr ? (int)tr->size() : 0;   /* unpitched: none (5 I5) */
        std::vector<float> tf((size_t)n), tc((size_t)n);
        for (int i = 0; i < n; i++) { const Json *fr = tr->at(i); const Json *a = fr ? fr->at(0) : nullptr, *b = fr ? fr->at(1) : nullptr; tf[(size_t)i] = a ? (float)a->num : 0; tc[(size_t)i] = b ? (float)b->num : 0; }
        fs_stretch_track(e->slot[index].dev, n ? tf.data() : nullptr, n ? tc.data() : nullptr, n, j.n("hop_s", 0.02), -1);
    } else {
        auto it = e->handle.find(id);
        if (it == e->handle.end() || it->second != index) return;
        fs_piece_rhythm_track(e->piece, index, sub, json);
    }
}
static void engine_process(fs_engine *e, int frames) {
    fs_mix_process(e->mix, frames); e->frames += frames;
    if (!e->watch.empty()) {   /* 8a: a stretch point's own sound at its own gain, ~0.1 s mean square - not where the walker stands */
        double ms = 0, own = 1; bool found = false;
        for (auto &p : e->points) if (p.id == e->watch) { own = p.gain; break; }
        for (auto &s : e->slot) if (s.active && s.id == e->watch) {
            const float *l = fs_out(s.dev, 0), *r = fs_out(s.dev, 1); found = true;
            for (int i = 0; i < frames; i++) ms += 0.5 * ((double)l[i] * l[i] + (double)r[i] * r[i]);
        }
        ms *= own * own;
        e->watch_ms += ((found ? ms / std::max(1, frames) : 0) - e->watch_ms) * (1 - std::exp(-frames / (0.1 * e->sr)));
    }
}
/* timed as fs_process times a device (core.cpp) */
void fs_engine_process(fs_engine *e, int frames) {
    const auto t0 = std::chrono::steady_clock::now();
    engine_process(e, frames);
    const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (ms > e->slow_ms) e->slow_ms = ms;
    if (ms > 1000.0f * frames / e->sr) e->slow++;
}
void fs_engine_stats(fs_engine *e, fs_stats_t *out) {
    *out = fs_stats_t{}; out->underruns = e->slow; out->max_process_ms = e->slow_ms; e->slow_ms = 0;
}
/* 8a: the point the screen shows; its level (and a rhythm point's recent grains) through fs_engine_point */
void fs_engine_watch(fs_engine *e, const char *id) { e->watch = id ? id : ""; e->watch_ms = 0; }
int fs_engine_point(fs_engine *e, float *out, int max) {
    if (e->watch.empty() || !out) return -1;
    auto h = e->handle.find(e->watch);
    if (h != e->handle.end()) return fs_piece_point(e->piece, h->second, out, max);
    out[0] = (float)std::fmax(-120.0, 10 * std::log10(e->watch_ms + 1e-30)); out[1] = 0;
    return 0;
}
int fs_engine_form(fs_engine *e, float *out4) {
    if (e->watch.empty() || !out4) return -1;
    auto h = e->handle.find(e->watch);
    return h == e->handle.end() ? -1 : fs_piece_form(e->piece, h->second, out4);
}
float *fs_engine_out(fs_engine *e, int ch) { return fs_mix_out(e->mix, ch); }
const char *fs_engine_state(fs_engine *e) { return e->state.c_str(); }
void fs_engine_solo(fs_engine *e, const char *id) { e->solo = id ? id : ""; }
static std::vector<std::string> lines(const char *s) {
    std::vector<std::string> v; std::string cur;
    for (const char *c = s ? s : ""; ; c++) {
        if (*c == '\n' || !*c) { if (!cur.empty()) v.push_back(cur); cur.clear(); if (!*c) break; } else cur += *c;
    }
    return v;
}
void fs_engine_mixer(fs_engine *e, const char *mute, const char *solo) { e->mute_ids = lines(mute); e->solo_ids = lines(solo); }
void fs_engine_playback(fs_engine *e, int mode) { e->playback = mode >= 0 && mode <= 2 ? mode : 0; }
void fs_engine_role_source(fs_engine *e, int role, int channels, long long frames, const float *const *pcm) { fs_piece_role_source(e->piece, role, channels, frames, pcm); }
void fs_engine_role_analysis(fs_engine *e, int role, const char *json) { fs_piece_role_analysis(e->piece, role, json); }
int fs_engine_roles(fs_engine *e, float *out, int max_notes) { return fs_piece_roles(e->piece, out, max_notes); }
int fs_engine_route(fs_engine *e) { return e->route_name.empty() ? -1 : fs_piece_route(e->piece); }
int fs_engine_chord(fs_engine *e, int *count, char *label, int size) {
    feed_chord(e);   /* the screen reads this 30 times a second: a walker standing still still hears the chord change */
    if (e->route_name.empty()) { if (count) *count = 0; if (label && size) label[0] = 0; return -1; }
    return fs_piece_chord(e->piece, count, label, size);
}
int fs_engine_morphs(fs_engine *e, double *out, int max, double *clock, int *root, int *shown) {
    if (e->route_name.empty()) { if (clock) *clock = 0; if (root) *root = 0; if (shown) *shown = 0; return -1; }
    return fs_piece_morphs(e->piece, out, max, clock, root, shown);
}
int fs_engine_fx_live(fs_engine *e, int which, float *out32) {
    if (which != 0 || e->route_name.empty()) return 0;   /* 1: the watched point's FX, Part 2 */
    return fs_piece_fx_live(e->piece, out32);
}

}
