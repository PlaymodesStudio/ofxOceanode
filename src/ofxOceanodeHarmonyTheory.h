//
//  ofxOceanodeHarmonyTheory.h
//  ofxOceanode
//
//  Chord theory shared by HarmonyBox (ofxOceanodeSuperCollider) and the
//  timeline's harmony track (ofxOceanodeTimeline): chords (a root, intervals
//  above it, an optional slash bass), symbols that parse and print ("Dm9",
//  "F/C", "G7alt", "D(2,4,5)"), keys and modes, Roman numerals, tension and
//  chord scales. Moved here unchanged from HarmonyBox's engine; free of
//  openFrameworks. Header only.
//

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace harmonybox {

constexpr int MAX_CHORDS = 16, MAX_VOICES = 8, CANDIDATES = 160;

enum Style { STYLE_FUNCTIONAL, STYLE_JAZZ, STYLE_GLASS, STYLE_REICH, STYLE_NEORIEMANN, STYLE_NEOSOUL, STYLE_MODAL, NUM_STYLES };
// how freely a good candidate beats the best one (the phrase styles, wider)
inline float temperature(int style){ return style == STYLE_JAZZ || style == STYLE_NEOSOUL ? 0.6f : 0.35f; }

enum Mode { MODE_MAJOR, MODE_DORIAN, MODE_PHRYGIAN, MODE_LYDIAN, MODE_MIXOLYDIAN, MODE_MINOR, MODE_LOCRIAN,
            MODE_HARMONIC, MODE_MELODIC, NUM_MODES };
enum Shape { SHAPE_FREE, SHAPE_FLAT, SHAPE_RISE, SHAPE_FALL, SHAPE_ARC, SHAPE_WAVE, NUM_SHAPES };
enum Spread { SPREAD_CLOSE, SPREAD_DROP2, SPREAD_OPEN, SPREAD_WIDE, NUM_SPREADS };

inline const std::vector<std::string>& styleNames(){
    static const std::vector<std::string> v{"Functional", "Jazz", "Glass", "Reich", "Neo-Riemann", "Neo-Soul", "Modal Field"}; return v;
}
inline const std::vector<std::string>& modeNames(){
    static const std::vector<std::string> v{"Major", "Dorian", "Phrygian", "Lydian", "Mixolydian", "Minor", "Locrian",
                                            "Harmonic Minor", "Melodic Minor"}; return v;
}
inline const std::vector<std::string>& shapeNames(){
    static const std::vector<std::string> v{"Free", "Flat", "Rise", "Fall", "Arc", "Wave"}; return v;
}
inline const std::vector<std::string>& spreadNames(){
    static const std::vector<std::string> v{"Close", "Drop 2", "Open", "Wide"}; return v;
}
inline const std::vector<std::string>& keyNames(){
    static const std::vector<std::string> v{"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"}; return v;
}

inline const std::array<int, 7>& modeScale(int mode){
    static const std::array<std::array<int, 7>, NUM_MODES> s{{
        {0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 9, 10}, {0, 1, 3, 5, 7, 8, 10}, {0, 2, 4, 6, 7, 9, 11},
        {0, 2, 4, 5, 7, 9, 10}, {0, 2, 3, 5, 7, 8, 10}, {0, 1, 3, 5, 6, 8, 10}, {0, 2, 3, 5, 7, 8, 11},
        {0, 2, 3, 5, 7, 9, 11}}};
    return s[std::clamp(mode, 0, NUM_MODES - 1)];
}
inline bool minorMode(int mode){ return modeScale(mode)[2] == 3; }
inline int pc(int v){ return ((v % 12) + 12) % 12; }

// Flats or sharps: the key signature of the mode's relative major
inline bool flatKey(int tonic, int mode){
    static const int rel[NUM_MODES] = {0, 2, 4, 5, 7, 9, 11, 9, 9};
    const int major = pc(tonic - rel[std::clamp(mode, 0, NUM_MODES - 1)]);
    return major == 5 || major == 10 || major == 3 || major == 8 || major == 1 || major == 6;
}
inline std::string pcName(int p, bool flats){
    static const char* sh[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const char* fl[12] = {"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"};
    return (flats ? fl : sh)[pc(p)];
}

// ── Random ──────────────────────────────────────────────────────────────────
struct Rng {
    uint64_t state;
    // seeds next to each other must not give the same stream one step apart
    explicit Rng(uint64_t s) : state(0x632BE59BD9B4E019ull) { state ^= s; state = next(); state ^= s * 0xD1B54A32D192ED03ull; next(); }
    uint64_t next(){
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    float uniform(){ return (float)((next() >> 11) * (1.0 / 9007199254740992.0)); }
    int below(int n){ return n <= 1 ? 0 : (int)(next() % (uint64_t)n); }
    bool chance(float p){ return uniform() < p; }
    int weighted(const std::vector<float>& w){
        float sum = 0.0f;
        for(float x : w) sum += std::max(0.0f, x);
        if(sum <= 0.0f) return below((int)w.size());
        float r = uniform() * sum;
        for(size_t i = 0; i < w.size(); i++){ r -= std::max(0.0f, w[i]); if(r <= 0.0f) return (int)i; }
        return (int)w.size() - 1;
    }
};

// ── Chord qualities ─────────────────────────────────────────────────────────
struct Quality { std::string name; std::vector<int> iv; };

// Order matters: naming a set of notes takes the first match
inline const std::vector<Quality>& qualities(){
    static const std::vector<Quality> q{
        {"", {0, 4, 7}}, {"m", {0, 3, 7}}, {"dim", {0, 3, 6}}, {"aug", {0, 4, 8}}, {"sus4", {0, 5, 7}},
        {"sus2", {0, 2, 7}}, {"5", {0, 7}},
        {"maj7", {0, 4, 7, 11}}, {"m7", {0, 3, 7, 10}}, {"7", {0, 4, 7, 10}}, {"6", {0, 4, 7, 9}},
        {"m6", {0, 3, 7, 9}}, {"m7b5", {0, 3, 6, 10}}, {"dim7", {0, 3, 6, 9}}, {"mMaj7", {0, 3, 7, 11}},
        {"7sus4", {0, 5, 7, 10}}, {"maj7sus2", {0, 2, 7, 11}}, {"sus24", {0, 2, 5, 7}}, {"7#5", {0, 4, 8, 10}},
        {"maj7#5", {0, 4, 8, 11}}, {"7b5", {0, 4, 6, 10}}, {"add9", {0, 4, 7, 14}}, {"madd9", {0, 3, 7, 14}},
        {"add11", {0, 4, 7, 17}}, {"madd11", {0, 3, 7, 17}}, {"q", {0, 5, 10}}, {"q4", {0, 5, 10, 15}},
        {"maj9", {0, 4, 7, 11, 14}}, {"m9", {0, 3, 7, 10, 14}}, {"9", {0, 4, 7, 10, 14}}, {"6/9", {0, 4, 7, 9, 14}},
        {"m6/9", {0, 3, 7, 9, 14}}, {"7b9", {0, 4, 7, 10, 13}}, {"7#9", {0, 4, 7, 10, 15}}, {"9sus4", {0, 5, 7, 10, 14}},
        {"m9b5", {0, 3, 6, 10, 14}}, {"m7b9", {0, 3, 7, 10, 13}}, {"mMaj9", {0, 3, 7, 11, 14}},
        {"7#11", {0, 4, 7, 10, 18}}, {"maj7#11", {0, 4, 7, 11, 18}}, {"7b13", {0, 4, 7, 10, 20}},
        {"m11", {0, 3, 7, 10, 14, 17}}, {"11", {0, 7, 10, 14, 17}}, {"maj9#11", {0, 4, 7, 11, 14, 18}},
        {"9#11", {0, 4, 7, 10, 14, 18}}, {"13", {0, 4, 7, 10, 14, 21}}, {"maj13", {0, 4, 7, 11, 14, 21}},
        {"m13", {0, 3, 7, 10, 14, 21}}, {"13b9", {0, 4, 10, 13, 21}}, {"7b9b13", {0, 4, 10, 13, 20}},
        {"7alt", {0, 4, 10, 13, 15, 20}}, {"m13", {0, 3, 7, 10, 14, 17, 21}}, {"maj13#11", {0, 4, 7, 11, 14, 18, 21}},
        {"13#11", {0, 4, 7, 10, 14, 18, 21}}};
    return q;
}
inline const Quality* findQuality(const std::string& name){
    for(const auto& q : qualities()) if(q.name == name) return &q;
    return nullptr;
}
inline const std::map<std::string, std::string>& qualityAliases(){
    static const std::map<std::string, std::string> a{
        {"M", ""}, {"maj", ""}, {"major", ""}, {"min", "m"}, {"mi", "m"}, {"-", "m"}, {"minor", "m"},
        {"M7", "maj7"}, {"Maj7", "maj7"}, {"ma7", "maj7"}, {"Δ", "maj7"}, {"Δ7", "maj7"}, {"^7", "maj7"},
        {"-7", "m7"}, {"min7", "m7"}, {"mi7", "m7"}, {"ø", "m7b5"}, {"ø7", "m7b5"}, {"m7(b5)", "m7b5"},
        {"-7b5", "m7b5"}, {"°", "dim"}, {"o", "dim"}, {"°7", "dim7"}, {"o7", "dim7"}, {"+", "aug"},
        {"+7", "7#5"}, {"aug7", "7#5"}, {"sus", "sus4"}, {"M9", "maj9"}, {"Maj9", "maj9"}, {"Δ9", "maj9"},
        {"-9", "m9"}, {"min9", "m9"}, {"add2", "add9"}, {"madd2", "madd9"}, {"-add9", "madd9"}, {"mM7", "mMaj7"},
        {"m(maj7)", "mMaj7"}, {"-maj7", "mMaj7"}, {"mmaj7", "mMaj7"}, {"69", "6/9"}, {"m69", "m6/9"}, {"alt", "7alt"},
        {"7(b9)", "7b9"}, {"7(#9)", "7#9"}, {"7(#11)", "7#11"}, {"maj7(#11)", "maj7#11"}, {"-11", "m11"},
        {"min11", "m11"}, {"-13", "m13"}, {"M13", "maj13"}, {"7sus", "7sus4"}, {"9sus", "9sus4"},
        {"sus2sus4", "sus24"}, {"susb9", "7b9"}, {"-6", "m6"}, {"min6", "m6"}, {"M7#11", "maj7#11"},
        {"Maj7#11", "maj7#11"}, {"quartal", "q"}, {"4ths", "q4"}};
    return a;
}

inline std::vector<int> pcSetOf(const std::vector<int>& iv){
    std::set<int> s;
    for(int v : iv) s.insert(pc(v));
    return {s.begin(), s.end()};
}

// Pitch-class bits of intervals from 0, and the table's, computed once
inline uint16_t ivMask(const std::vector<int>& iv){
    uint16_t m = 0;
    for(int v : iv) m |= (uint16_t)(1u << pc(v));
    return m;
}
inline const std::vector<uint16_t>& qualityMasks(){
    static const std::vector<uint16_t> m = [](){
        std::vector<uint16_t> v;
        for(const auto& q : qualities()) v.push_back(ivMask(q.iv));
        return v;
    }();
    return m;
}
// bits seen from another root (bit p -> bit p - r)
inline uint16_t rotateMask(uint16_t m, int r){
    r = pc(r);
    return (uint16_t)(((m >> r) | (m << (12 - r))) & 0xFFF);
}

// Fallback interval names (and what parses back): semitones above the root
inline std::string degreeLabel(int semis){
    static const char* l[12] = {"1", "b2", "2", "b3", "3", "4", "b5", "5", "b6", "6", "b7", "7"};
    return l[pc(semis)];
}
inline int parseDegree(const std::string& s){
    static const std::map<std::string, int> d{
        {"1", 0}, {"b2", 1}, {"2", 2}, {"#2", 3}, {"b3", 3}, {"3", 4}, {"4", 5}, {"#4", 6}, {"b5", 6}, {"5", 7},
        {"#5", 8}, {"b6", 8}, {"6", 9}, {"bb7", 9}, {"b7", 10}, {"7", 11}, {"b9", 13}, {"9", 14}, {"#9", 15},
        {"11", 17}, {"#11", 18}, {"b13", 20}, {"13", 21}};
    auto it = d.find(s);
    return it == d.end() ? -1 : it->second;
}

// ── Chord ───────────────────────────────────────────────────────────────────
struct Chord {
    int root = 0;
    int bass = -1;                    // slash bass pitch class, -1 = the root
    std::vector<int> iv{0, 4, 7};     // semitones above the root, sorted, with 0
    std::string quality;              // its symbol after the root

    int bassPc() const { return bass < 0 ? root : bass; }
    std::vector<int> pcs() const {
        std::set<int> s;
        for(int v : iv) s.insert(pc(root + v));
        s.insert(bassPc());
        return {s.begin(), s.end()};
    }
    // the notes as 12 bits (bit p = pitch class p), bass included
    uint16_t mask() const {
        uint16_t m = (uint16_t)(1u << bassPc());
        for(int v : iv) m |= (uint16_t)(1u << pc(root + v));
        return m;
    }
    bool has(int semis) const { for(int v : iv) if(pc(v) == pc(semis)) return true; return false; }
    bool isMinor() const { return has(3) && !has(4); }
    bool isDiminished() const { return has(3) && has(6) && !has(7); }
    bool isDominant() const { return has(4) && has(10); }
    std::string name(bool flats) const {
        std::string n = pcName(root, flats) + quality;
        if(bass >= 0 && pc(bass) != pc(root)) n += "/" + pcName(bass, flats);
        return n;
    }
    bool same(const Chord& o) const { return mask() == o.mask() && bassPc() == o.bassPc(); }
};

inline Chord makeChord(int root, const std::string& quality, int bass = -1){
    Chord c;
    c.root = pc(root);
    const Quality* q = findQuality(quality);
    if(!q) q = &qualities()[0];
    c.iv = q->iv;
    c.quality = q->name;
    c.bass = bass < 0 || pc(bass) == c.root ? -1 : pc(bass);
    return c;
}

// A chord from intervals: the table's name for the same notes, else "(2,4,5)"
inline Chord fromIntervals(int root, std::vector<int> iv, int bass = -1){
    iv.push_back(0);
    const auto set = pcSetOf(iv);
    const uint16_t m = ivMask(iv);
    for(size_t i = 0; i < qualities().size(); i++)
        if(qualityMasks()[i] == m) return makeChord(root, qualities()[i].name, bass);
    Chord c;
    c.root = pc(root);
    std::sort(iv.begin(), iv.end());
    iv.erase(std::unique(iv.begin(), iv.end()), iv.end());
    c.iv = iv;
    std::string q = "(";
    bool first = true;
    for(int v : set) if(v != 0){ q += (first ? "" : ",") + degreeLabel(v); first = false; }
    c.quality = q + ")";
    c.bass = bass < 0 || pc(bass) == c.root ? -1 : pc(bass);
    return c;
}

// The chord that a set of pitch classes over a bass is: the bass as root
// first, then any other root with the bass as slash
inline Chord fromPcs(const std::vector<int>& pcsIn, int bassPc){
    uint16_t all = (uint16_t)(1u << pc(bassPc));
    for(int p : pcsIn) all |= (uint16_t)(1u << pc(p));
    const auto& qm = qualityMasks();
    const uint16_t fromBass = rotateMask(all, bassPc);
    for(size_t i = 0; i < qm.size(); i++) if(qm[i] == fromBass) return makeChord(bassPc, qualities()[i].name);
    for(size_t i = 0; i < qm.size(); i++){
        if(qualities()[i].iv.size() < 3) continue;
        for(int r = 0; r < 12; r++){
            if(r == pc(bassPc) || !(all >> r & 1)) continue;
            if(qm[i] == rotateMask(all, r)) return makeChord(r, qualities()[i].name, bassPc);
        }
    }
    std::vector<int> iv;
    for(int v = 1; v < 12; v++) if(fromBass >> v & 1) iv.push_back(v);
    return fromIntervals(bassPc, iv);
}

inline std::string trim(const std::string& s){
    size_t a = 0, b = s.size();
    while(a < b && std::isspace((unsigned char)s[a])) a++;
    while(b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
inline std::string lower(std::string s){ for(auto& ch : s) ch = (char)std::tolower((unsigned char)ch); return s; }

// A note name at the start: C, C#, Db, Bb... (UTF-8 ♯ ♭ too). -1 when none
inline int parseNote(const std::string& s, size_t& pos){
    if(pos >= s.size()) return -1;
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};
    const char ch = (char)std::toupper((unsigned char)s[pos]);
    if(ch < 'A' || ch > 'G') return -1;
    int v = base[ch - 'A'];
    pos++;
    while(pos < s.size()){
        if(s[pos] == '#'){ v++; pos++; }
        else if(s[pos] == 'b'){ v--; pos++; }
        else if(s.compare(pos, 3, "♯") == 0){ v++; pos += 3; }
        else if(s.compare(pos, 3, "♭") == 0){ v--; pos += 3; }
        else break;
    }
    return pc(v);
}

inline bool parseQuality(const std::string& qIn, std::string& out, std::vector<int>& custom){
    custom.clear();
    std::string q = qIn;
    if(findQuality(q)){ out = q; return true; }
    auto a = qualityAliases().find(q);
    if(a != qualityAliases().end()){ out = a->second; return true; }
    if(q.size() > 1){   // case-insensitive, never for the lone m / M
        const std::string lq = lower(q);
        for(const auto& x : qualities()) if(lower(x.name) == lq){ out = x.name; return true; }
        for(const auto& [k, v] : qualityAliases()) if(k.size() > 1 && lower(k) == lq){ out = v; return true; }
    }
    // "(2,4,5)": intervals by name
    if(q.size() >= 2 && q.front() == '(' && q.back() == ')'){
        std::string body = q.substr(1, q.size() - 2), tok;
        custom.push_back(0);
        for(size_t i = 0; i <= body.size(); i++){
            if(i == body.size() || body[i] == ',' || body[i] == ' '){
                if(!tok.empty()){ const int d = parseDegree(tok); if(d < 0) return false; custom.push_back(d); }
                tok.clear();
            }else tok += body[i];
        }
        return custom.size() > 1;
    }
    return false;
}

inline bool parseChord(const std::string& textIn, Chord& out){
    std::string text;
    for(char ch : trim(textIn)) if(ch != ' ') text += ch;
    size_t pos = 0;
    const int root = parseNote(text, pos);
    if(root < 0) return false;
    std::string rest = text.substr(pos);
    int bass = -1;
    const size_t slash = rest.rfind('/');
    if(slash != std::string::npos){
        size_t p = 0;
        const std::string after = rest.substr(slash + 1);
        const int b = parseNote(after, p);
        if(b >= 0 && p == after.size()){ bass = b; rest = rest.substr(0, slash); }
    }
    std::string q;
    std::vector<int> custom;
    if(!parseQuality(rest, q, custom)) return false;
    out = custom.empty() ? makeChord(root, q, bass) : fromIntervals(root, custom, bass);
    return true;
}

// A progression in text (one per line, or separated by spaces , | ;), as the
// AI or a paste gives it. An optional "Key: A minor" line sets key and mode.
inline std::vector<Chord> parseProgression(const std::string& text, int* keyOut = nullptr, int* modeOut = nullptr){
    std::vector<Chord> out;
    size_t start = 0;
    while(start <= text.size()){
        size_t end = text.find('\n', start);
        if(end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(start, end - start));
        start = end + 1;
        if(line.empty()) continue;
        const std::string ll = lower(line);
        if(ll.rfind("key", 0) == 0){
            size_t c = line.find(':');
            std::string v = trim(c == std::string::npos ? line.substr(3) : line.substr(c + 1));
            size_t p = 0;
            const int k = parseNote(v, p);
            if(k >= 0 && keyOut) *keyOut = k;
            const std::string m = lower(trim(v.substr(p)));
            if(modeOut && !m.empty()){
                int best = -1;
                for(int i = 0; i < NUM_MODES; i++) if(lower(modeNames()[i]) == m) best = i;
                if(best < 0){
                    if(m == "major" || m == "ionian") best = MODE_MAJOR;
                    else if(m == "minor" || m == "aeolian" || m == "natural minor" || m == "m") best = MODE_MINOR;
                    else for(int i = 0; i < NUM_MODES; i++) if(m.find(lower(modeNames()[i])) != std::string::npos) best = i;
                }
                if(best >= 0) *modeOut = best;
            }
            continue;
        }
        std::string tok;
        auto flush = [&](){
            std::string t = tok;
            tok.clear();
            while(!t.empty() && (t.back() == '.' || t.back() == '"' || t.back() == '\'' || t.back() == ']' || t.back() == '*')) t.pop_back();
            while(!t.empty() && (t.front() == '"' || t.front() == '\'' || t.front() == '[' || t.front() == '*')) t.erase(0, 1);
            Chord c;
            if(!t.empty() && parseChord(t, c) && (int)out.size() < MAX_CHORDS) out.push_back(c);
        };
        for(char ch : line){
            if(std::isspace((unsigned char)ch) || ch == ',' || ch == '|' || ch == ';') flush();
            else tok += ch;
        }
        flush();
    }
    return out;
}

// ── Key ─────────────────────────────────────────────────────────────────────
struct Key {
    int tonic = 0, mode = MODE_MAJOR;
    std::array<int, 7> scale() const { auto s = modeScale(mode); for(auto& v : s) v = pc(v + tonic); return s; }
    bool contains(int p) const { for(int v : scale()) if(v == pc(p)) return true; return false; }
    bool flats() const { return flatKey(tonic, mode); }
};

// The chord built in thirds on a degree of a scale (pitch classes from the
// tonic), `size` notes, leaving out the avoid notes (b9 and b13 off
// dominants, the 11th over a major third)
inline Chord diatonic(int tonic, const std::array<int, 7>& rel, int degree, int size){
    std::vector<int> iv;
    const int base = rel[degree % 7];
    const bool major3 = pc(rel[(degree + 2) % 7] - base) == 4;
    const bool dom = major3 && size >= 4 && pc(rel[(degree + 6) % 7] - base) == 10;
    for(int k = 0; k < size; k++){
        const int step = degree + 2 * k;
        int v = rel[step % 7] + 12 * (step / 7) - base;
        while(v < 0) v += 12;
        if(k >= 4) while(v < 12) v += 12;
        if(k == 4 && v == 13 && !dom) continue;
        if(k == 5 && v == 17 && major3) continue;
        if(k == 6 && v == 20 && !dom) continue;
        iv.push_back(v);
    }
    return fromIntervals(tonic + base, iv);
}

// Roman numeral of a chord in a key (degree of the mode, b / # when outside)
inline std::string roman(const Chord& c, const Key& k){
    static const char* up[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
    const auto rel = modeScale(k.mode);
    const int r = pc(c.root - k.tonic);
    std::string acc, num;
    int deg = -1;
    for(int i = 0; i < 7; i++) if(rel[i] == r) deg = i;
    if(deg < 0){
        // flat, except a flat tonic: the raised seventh is #VII
        int fl = -1, sh = -1;
        for(int i = 0; i < 7; i++){ if(pc(rel[i] - 1) == r) fl = i; if(pc(rel[i] + 1) == r) sh = i; }
        if(fl > 0 || (fl == 0 && sh < 0)){ deg = fl; acc = "b"; }
        else if(sh >= 0){ deg = sh; acc = "#"; }
        else deg = 0;
    }
    num = up[deg];
    if(c.isMinor()) for(auto& ch : num) ch = (char)std::tolower((unsigned char)ch);
    std::string suf;
    if(c.quality == "m7b5" || c.quality == "m9b5") suf = "ø";
    else if(c.isDiminished()) suf = c.has(9) ? "°7" : "°";
    else if(c.quality.rfind("aug", 0) == 0 || c.quality == "7#5" || c.quality == "maj7#5") suf = "+";
    if(c.has(10) && suf != "ø") suf += "7";
    else if(c.has(11)) suf += "Δ";
    else if(c.quality.find("sus") != std::string::npos) suf += "sus";
    std::string out = acc + num + suf;
    if(c.bass >= 0){
        // inversion figures for chord tones, else the bass as a degree
        const int b = pc(c.bass - c.root);
        if(b == 3 || b == 4) out += "6";
        else if(b == 7) out += "64";
        else out += "/" + pcName(c.bass, k.flats());
    }
    return out;
}

// Flats or sharps for a chord in a key: the key's for its own notes, a
// chromatic root by how its numeral reads (bVI flat, #vii° sharp)
inline bool spellFlats(const Chord& c, const Key& k){
    if(k.contains(c.root)) return k.flats();
    return roman(c, k).find('#') == std::string::npos;
}

// ── Measures ────────────────────────────────────────────────────────────────

// How far two chords' notes are, on average (0 = same notes)
inline int maskCount(uint16_t m){ int n = 0; for(; m; m &= (uint16_t)(m - 1)) n++; return n; }
inline float pcDistance(const Chord& a, const Chord& b){
    const uint16_t A = a.mask(), B = b.mask();
    // nearest note of the other set, by rings of 0..6 semitones
    auto nearest = [](int p, uint16_t S){
        for(int d = 0; d <= 6; d++) if((S >> pc(p + d) & 1) || (S >> pc(p - d) & 1)) return d;
        return 6;
    };
    int sum = 0;
    for(int p = 0; p < 12; p++){
        if(A >> p & 1) sum += nearest(p, B);
        if(B >> p & 1) sum += nearest(p, A);
    }
    const int bassMove = pc(a.bassPc() - b.bassPc());
    return (float)sum / (float)(maskCount(A) + maskCount(B)) + 0.05f * (float)std::min(bassMove, 12 - bassMove);
}

// 0..1: notes outside the key, semitone clashes, tritones, dominant function
inline float tensionOf(const Chord& c, const Key& k){
    const uint16_t m = c.mask();
    uint16_t keyMask = 0;
    for(int v : k.scale()) keyMask |= (uint16_t)(1u << v);
    const int outside = maskCount((uint16_t)(m & ~keyMask));
    int clashes = 0, tritones = 0;
    for(int p = 0; p < 12; p++){
        if(!(m >> p & 1)) continue;
        if(m >> pc(p + 1) & 1) clashes++;
        if(p < 6 && (m >> (p + 6) & 1)) tritones++;
    }
    const int size = maskCount(m);
    float t = 0.16f * outside + 0.07f * clashes + 0.09f * tritones + (c.isDominant() ? 0.18f : 0.0f)
            + 0.04f * std::max(0, size - 3) + (pc(c.root) != pc(k.tonic) ? 0.12f : 0.0f)
            + (c.bass >= 0 ? 0.05f : 0.0f) + (c.isDiminished() ? 0.12f : 0.0f);
    return std::clamp(t, 0.0f, 1.0f);
}

// The scale to play over a chord: the key's, bent to the chord's own notes.
// Pitch classes relative to the chord's root.
inline std::vector<float> chordScale(const Chord& c, const Key& k){
    std::set<int> s;
    for(int v : k.scale()) s.insert(v);
    const auto C = c.pcs();
    std::set<int> cs(C.begin(), C.end());
    // three chromatic notes in a row: how un-scale-like a set is
    auto clusters = [](const std::set<int>& x){
        int n = 0;
        for(int p : x) if(x.count(pc(p + 1)) && x.count(pc(p + 2))) n++;
        return n;
    };
    for(int p : C){
        if(s.count(p)) continue;
        s.insert(p);
        // drop the neighbour it replaces (F for F#): the choice with fewest clusters
        std::set<int> best = s;
        int bestScore = clusters(s) * 10 + 1;
        for(int n : {pc(p - 1), pc(p + 1)}){
            if(cs.count(n) || !s.count(n)) continue;
            std::set<int> t = s;
            t.erase(n);
            const int sc = clusters(t) * 10;
            if(sc < bestScore){ bestScore = sc; best = t; }
        }
        s = best;
    }
    std::vector<float> out;
    for(int p : s) out.push_back((float)pc(p - c.root));
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace harmonybox
