//
//  ofxOceanodeChordNames.h
//  ofxOceanode
//
//  Chord and scale names as ChordBox reads them, for anything that reads a
//  typed chord: the pitch-class libraries (chords.txt and scales.txt: "<n>,
//  <name> <semitone> <semitone> ...;") and the aliases (cypher_aliases.json:
//  "maj7" -> "M7", "ø" -> "m7b5"...) of a Pitchclass folder, and the reading
//  of a chord symbol ("Cmaj7#11", "Ebm(maj7)", "Fsus", "C/E") or a scale ("D
//  hirajoshi") against them.
//
//  ChordBox's engine is one (it inherits this); shared() is one for whoever
//  else reads names (the timeline's Harmony track), loaded by the addon that
//  has the folder (ofxOceanodeSuperCollider). Header only, no
//  openFrameworks: only nlohmann::json.
//

#pragma once

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

class ofxOceanodeChordNames {
public:
    struct Item { std::string name; std::vector<float> values; };
    // A name read: its root (a pitch class), its semitones above the root
    // (0 first; extensions keep their octave: 14 is a ninth), whether it is
    // a scale, and a chord's slash bass (a pitch class; -1 the root).
    struct Reading { int root = 0; std::vector<int> steps; bool scale = false; int bass = -1; };

    std::vector<Item> chordLibrary, scaleLibrary;
    std::unordered_map<std::string, std::string> aliases;

    // The one instance for readers with no libraries of their own: empty
    // until loaded (loadNames).
    static ofxOceanodeChordNames& shared() {
        static ofxOceanodeChordNames names;
        return names;
    }
    bool loaded() const { return !chordLibrary.empty(); }

    // dir: the Pitchclass folder (with a trailing slash). Missing files leave
    // their part empty.
    void loadNames(const std::string& dir) {
        chordLibrary = parsePitchClassFile(dir + "chords.txt");
        scaleLibrary = parsePitchClassFile(dir + "scales.txt");
        aliases.clear();
        try {
            std::ifstream in(dir + "cypher_aliases.json");
            if(in) {
                nlohmann::json j;
                in >> j;
                if(j.is_object())
                    for(auto it = j.begin(); it != j.end(); ++it) {
                        if(!it.value().is_string()) continue;
                        aliases[it.key()] = it.value().get<std::string>();
                        aliases[normalizeLookupKey(it.key())] = it.value().get<std::string>();
                    }
            }
        } catch(...) {}
    }

    // ── The libraries ───────────────────────────────────────────────────────
    static std::vector<Item> parsePitchClassFile(const std::string& path) {
        // "<n>, <name> <v> <v> ...; comment"
        std::vector<Item> out;
        std::ifstream in(path);
        std::string raw;
        while(std::getline(in, raw)) {
            const std::string line = trimmed(raw);
            if(line.empty()) continue;
            const auto beforeSemicolon = splitOn(line, ';');
            if(beforeSemicolon.empty()) continue;
            const auto commaSplit = splitOn(beforeSemicolon[0], ',');
            if(commaSplit.size() < 2) continue;
            std::istringstream words(trimmed(commaSplit[1]));
            std::vector<std::string> tokens;
            for(std::string w; words >> w;) tokens.push_back(w);
            if(tokens.empty()) continue;
            Item item;
            item.name = tokens[0];
            for(size_t i = 1; i < tokens.size(); i++) {
                try { item.values.push_back(std::stof(tokens[i])); } catch(...) { item.values.push_back(0.0f); }
            }
            out.push_back(item);
        }
        return out;
    }
    static int findItem(const std::vector<Item>& lib, const std::string& name) {
        for(size_t i = 0; i < lib.size(); i++) if(lib[i].name == name) return static_cast<int>(i);
        return -1;
    }
    // A scale of the library by name, whatever its case (nullptr: none).
    const Item* scaleNamed(const std::string& name) const {
        const std::string wanted = lowered(trimmed(name));
        for(const auto& item : scaleLibrary) if(lowered(item.name) == wanted) return &item;
        return nullptr;
    }

    // ── Reading a chord symbol ──────────────────────────────────────────────
    static std::string normalizeLookupKey(const std::string& v) {
        std::string n = trimmed(v);
        n.erase(std::remove(n.begin(), n.end(), ' '), n.end());
        return lowered(n);
    }
    static bool supplementalChord(const std::string& name, std::vector<float>& values) {
        static const std::map<std::string, std::vector<float>> defs = {{"13sus2", {0.0f, 2.0f, 7.0f, 10.0f, 21.0f}}};
        auto it = defs.find(name);
        if(it == defs.end()) return false;
        values = it->second;
        return true;
    }
    static int noteValue(const std::string& n) {
        static const std::map<std::string, int> m = {{"C", 0}, {"C#", 1}, {"Db", 1}, {"D", 2}, {"D#", 3}, {"Eb", 3}, {"E", 4}, {"Fb", 4},
            {"F", 5}, {"E#", 5}, {"F#", 6}, {"Gb", 6}, {"G", 7}, {"G#", 8}, {"Ab", 8}, {"A", 9}, {"A#", 10}, {"Bb", 10}, {"B", 11}, {"Cb", 11}};
        auto it = m.find(n);
        return it == m.end() ? 0 : it->second;
    }
    std::string resolveAlias(const std::string& v) const {
        auto a = aliases.find(v);
        if(a != aliases.end()) return a->second;
        auto b = aliases.find(normalizeLookupKey(v));
        if(b != aliases.end()) return b->second;
        return v;
    }
    // A quality as the chord library names it ("maj7" -> "M7"); what reads as
    // none comes back resolved as far as it goes (knownQuality says).
    std::string normalizeQuality(const std::string& quality) const {
        std::string q = trimmed(quality);
        q.erase(std::remove(q.begin(), q.end(), ' '), q.end());
        if(q.empty()) return "M";
        auto exists = [this](const std::string& name) {
            std::vector<float> v;
            if(supplementalChord(name, v)) return true;
            return findItem(chordLibrary, name) >= 0;
        };
        if(findItem(chordLibrary, q) >= 0) return q;
        auto exact = aliases.find(q);
        if(exact != aliases.end() && findItem(chordLibrary, exact->second) >= 0) return exact->second;
        // a capital M is major ("Madd9"): the aliases' case-blind lookup would read it as "madd9"
        if(q.size() > 1 && q[0] == 'M' && std::isalpha(static_cast<unsigned char>(q[1])) && q.compare(0, 3, "Maj") != 0 && q.compare(0, 3, "MAJ") != 0)
            return normalizeQuality(q.substr(1));
        const std::string resolved = resolveAlias(q);
        if(findItem(chordLibrary, resolved) >= 0) return resolved;
        if(q.size() > 3 && q.compare(q.size() - 3, 3, "sus") == 0) {
            const std::string sus4 = q.substr(0, q.size() - 3) + "sus4";
            if(exists(sus4)) return sus4;
        }
        return resolved;
    }
    // A symbol's root and quality ("Ebm7": 3, "m7"); no note letter first
    // ("madd9"): the quality alone, on C. The slash part is left out.
    bool parseCypher(const std::string& input, float& root, std::string& quality) const {
        std::string t = trimmed(input);
        if(t.empty()) { root = 0.0f; quality = "M"; return false; }
        const size_t slash = t.find_first_of("/\\");
        if(slash != std::string::npos) t = t.substr(0, slash);
        if(t.empty()) { root = 0.0f; quality = "M"; return false; }
        const char first = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
        if(first < 'A' || first > 'G') { root = 0.0f; quality = normalizeQuality(t); return true; }
        std::string r;
        r += first;
        size_t off = 1;
        if(t.size() > 1 && (t[1] == '#' || t[1] == 'b')) { r += t[1]; off = 2; }
        root = static_cast<float>(noteValue(r));
        quality = normalizeQuality(t.substr(off));
        return true;
    }
    // "madd9"-like compounds: a base quality and an add9/11/13 suffix.
    bool resolveCompoundQuality(const std::string& quality, std::vector<float>& values) const {
        struct Rule { std::string token, base; };
        static const std::vector<Rule> rules = {{"min", "m"}, {"m", "m"}, {"maj", "M"}, {"M", "M"}, {"dim", "dim"}, {"aug", "aug"}};
        for(const auto& rule : rules) {
            if(quality.size() <= rule.token.size() || quality.compare(0, rule.token.size(), rule.token) != 0) continue;
            const std::string suffix = normalizeQuality(quality.substr(rule.token.size()));
            if(suffix != "add9" && suffix != "add11" && suffix != "add13") continue;
            const int base = findItem(chordLibrary, rule.base);
            if(base < 0) continue;
            std::vector<float> sv;
            const int si = findItem(chordLibrary, suffix);
            if(si >= 0) sv = chordLibrary[si].values;
            else if(!supplementalChord(suffix, sv)) continue;
            if(sv.empty()) continue;
            values = chordLibrary[base].values;
            values.push_back(sv.back());
            return true;
        }
        return false;
    }
    // A quality's semitones: the library's, a supplemental chord's or a
    // compound's. False when it is none of them.
    bool knownQuality(const std::string& quality, std::vector<float>& values) const {
        const int index = findItem(chordLibrary, quality);
        if(index >= 0) { values = chordLibrary[index].values; return true; }
        return supplementalChord(quality, values) || resolveCompoundQuality(quality, values);
    }

    // ── Reading a typed name ────────────────────────────────────────────────
    // A note then a scale of the library ("D hirajoshi"), or a chord symbol
    // with a note first and maybe a slash bass ("Cmaj7#11", "Ebm(maj7)",
    // "C/E"). False when it reads as neither (or nothing is loaded).
    bool read(const std::string& text, Reading& out) const {
        const std::string t = trimmed(text);
        if(t.empty() || !loaded()) return false;
        const char first = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
        if(first < 'A' || first > 'G') return false;
        auto steps = [](const std::vector<float>& values) {
            std::vector<int> v;
            for(float x : values) v.push_back(static_cast<int>(std::lround(x)));
            return v;
        };
        const size_t space = t.find(' ');
        if(space != std::string::npos) {
            std::string note = t.substr(0, space);
            note[0] = first;
            const bool isNote = note.size() == 1 || (note.size() == 2 && (note[1] == '#' || note[1] == 'b'));
            if(const auto* item = isNote ? scaleNamed(t.substr(space + 1)) : nullptr) {
                out = {};
                out.root = noteValue(note);
                out.steps = steps(item->values);
                out.scale = true;
                return !out.steps.empty();
            }
        }
        float root = 0.0f;
        std::string quality;
        std::vector<float> values;
        if(!parseCypher(t, root, quality) || !knownQuality(quality, values) || values.empty()) return false;
        out = {};
        out.root = static_cast<int>(std::lround(root)) % 12;
        out.steps = steps(values);
        // The slash bass: a note after the slash.
        const size_t slash = t.find_first_of("/\\");
        if(slash != std::string::npos && slash + 1 < t.size()) {
            std::string note = trimmed(t.substr(slash + 1));
            if(!note.empty()) note[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(note[0])));
            if(note.size() > 2) note.resize(2);
            if(note.size() == 2 && note[1] != '#' && note[1] != 'b') note.resize(1);
            if(!note.empty() && note[0] >= 'A' && note[0] <= 'G') {
                const int bass = noteValue(note);
                if(bass != out.root) out.bass = bass;
            }
        }
        return true;
    }

private:
    static std::string trimmed(const std::string& s) {
        size_t a = 0, b = s.size();
        while(a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
        while(b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
        return s.substr(a, b - a);
    }
    static std::string lowered(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }
    static std::vector<std::string> splitOn(const std::string& s, char d) {
        std::vector<std::string> out;
        std::string cur;
        for(char c : s) {
            if(c == d) { cur = trimmed(cur); if(!cur.empty()) out.push_back(cur); cur.clear(); }
            else cur += c;
        }
        cur = trimmed(cur);
        if(!cur.empty()) out.push_back(cur);
        return out;
    }
};
