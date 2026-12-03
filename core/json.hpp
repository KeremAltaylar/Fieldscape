/* Just enough JSON to read a feature's patch and rhythm. On the web it runs on the AUDIO thread (the worklet's message handler:
   fs_engine_upsert, fs_piece_rhythm_config, a setter's edit) - keep it cheap; seq 1b measured it (core/test.cpp "seq 1b"). */
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Kind { NUL, BOOL, NUM, STR, ARR, OBJ } kind = NUL;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json *get(const char *k) const {
        if (kind != OBJ) return nullptr;
        for (auto &p : obj) if (p.first == k) return &p.second;
        return nullptr;
    }
    const Json *at(size_t i) const { return kind == ARR && i < arr.size() ? &arr[i] : nullptr; }
    size_t size() const { return kind == ARR ? arr.size() : 0; }
    /* the JS reads: a missing key or the wrong type falls back */
    double n(const char *k, double def) const { const Json *j = get(k); return j && j->kind == NUM ? j->num : def; }
    bool flag(const char *k, bool def) const { const Json *j = get(k); return j ? (j->kind == BOOL ? j->b : (j->kind == NUM ? j->num != 0 : (j->kind != NUL))) : def; }
    std::string s(const char *k, const char *def) const { const Json *j = get(k); return j && j->kind == STR ? j->str : def; }

    static Json parse(const char *text) { const char *p = text; Json j; if (text) value(p, j); return j; }

private:
    static void ws(const char *&p) { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++; }
    static bool value(const char *&p, Json &out) {
        ws(p);
        if (*p == '{') {
            p++; out.kind = OBJ; ws(p);
            if (*p == '}') { p++; return true; }
            for (;;) {
                ws(p); Json key;
                if (*p != '"' || !value(p, key)) return false;
                ws(p); if (*p != ':') return false; p++;
                out.obj.emplace_back(std::move(key.str), Json());   /* seq 1b: built in place, not built then moved */
                if (!value(p, out.obj.back().second)) { out.obj.pop_back(); return false; }
                ws(p);
                if (*p == ',') { p++; continue; }
                if (*p == '}') { p++; return true; }
                return false;
            }
        }
        if (*p == '[') {
            p++; out.kind = ARR; ws(p);
            if (*p == ']') { p++; return true; }
            for (;;) {
                out.arr.emplace_back();
                if (!value(p, out.arr.back())) { out.arr.pop_back(); return false; }
                ws(p);
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; return true; }
                return false;
            }
        }
        if (*p == '"') {
            p++; out.kind = STR;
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
        if (!std::strncmp(p, "true", 4)) { p += 4; out.kind = BOOL; out.b = true; return true; }
        if (!std::strncmp(p, "false", 5)) { p += 5; out.kind = BOOL; out.b = false; return true; }
        if (!std::strncmp(p, "null", 4)) { p += 4; out.kind = NUL; return true; }
        {   /* seq 1b: a whole number of <= 15 digits ends at a delimiter - exact as a double, without strtod (slow in wasm) */
            const char *q = p + (*p == '-'); long long v = 0; int nd = 0;
            while (*q >= '0' && *q <= '9' && nd < 16) { v = v * 10 + (*q++ - '0'); nd++; }
            if (nd && nd <= 15 && (*q == ',' || *q == ']' || *q == '}' || *q == ' ' || *q == '\n' || *q == '\r' || *q == '\t' || !*q)) {
                out.num = *p == '-' ? -(double)v : (double)v; out.kind = NUM; p = q; return true;
            }
        }
        char *end = nullptr;
        out.num = std::strtod(p, &end);
        if (end == p) return false;
        out.kind = NUM; p = end;
        return true;
    }
};

/* back to text (the piece reads a rhythm or patch as text): one buffer appended to, integers without the float formatter.
   seq 1b: the recursive string-returning version cost 0.35 ms on a form melody's rhythm, on the audio thread (a setter's edit).
   The text is the same as before: %.17g of an integer below 1e15 prints it whole; -0 keeps the float path. */
inline void json_dump_to(const Json *j, std::string &o) {
    if (!j) { o += "{}"; return; }
    switch (j->kind) {
    case Json::NUL: o += "null"; return;
    case Json::BOOL: o += j->b ? "true" : "false"; return;
    case Json::NUM: {
        char b[32]; const double x = j->num;
        if (std::fabs(x) < 1e15 && x == (double)(long long)x && !(x == 0 && std::signbit(x))) {   /* digits by hand: snprintf is slow in wasm */
            long long v = (long long)x; int n = 0; const bool neg = v < 0; if (neg) v = -v;
            do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
            if (neg) o += '-';
            while (n) o += b[--n];
            return;
        }
        std::snprintf(b, sizeof b, "%.17g", x);
        o += b; return; }
    case Json::STR: o += '"'; for (char c : j->str) { if (c == '"' || c == '\\') o += '\\'; o += c; } o += '"'; return;
    case Json::ARR: o += '['; for (size_t i = 0; i < j->arr.size(); i++) { if (i) o += ','; json_dump_to(&j->arr[i], o); } o += ']'; return;
    default:
        o += '{';
        for (size_t i = 0; i < j->obj.size(); i++) {
            if (i) o += ',';
            Json k; k.kind = Json::STR; k.str = j->obj[i].first; json_dump_to(&k, o); o += ':'; json_dump_to(&j->obj[i].second, o);
        }
        o += '}';
    }
}
inline std::string json_dump(const Json *j) { std::string o; o.reserve(512); json_dump_to(j, o); return o; }
