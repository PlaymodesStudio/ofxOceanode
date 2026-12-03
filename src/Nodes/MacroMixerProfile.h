#pragma once

// Timing of what a MacroMixer builds inside one call (MacroMixerRuntime::present):
// reading a source, creating nodes, loading their settings, cables and blends.
// A Session opens around the call; Scopes anywhere below it (the runtime, the
// source loader, the container's preset load, a node's own load) add their
// time to a label. Outside a Session a Scope costs one test and measures
// nothing. When the Session took long enough it logs one table, slowest label
// first:
//
//   self ms   what the label spent itself, without the Scopes inside it
//   total ms  with them (a label open inside itself, as a nested Macro's
//             preset load is, counts once)
//
// Each thread has its own: a Scope on another thread than the Session's (the
// target of a morph aligned on a worker) measures nothing.
// Header only, so it needs no entry in a project file.

#include "ofLog.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <optional> // Callers keep one Scope per phase in an optional.
#include <string>
#include <utility>
#include <vector>

namespace MacroMixerProfile {

using Clock = std::chrono::steady_clock;
inline double msSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Entry { double self = 0, total = 0; int calls = 0, open = 0; };
struct State {
    bool active = false;
    std::map<std::string, Entry> entries;
    std::vector<double> children; // Time of the Scopes inside each open Scope.
    // Set by a Session that logged: the next update and the next draw of a
    // runtime are timed once too (the first frame of what was just built).
    bool followUpdate = false, followDraw = false;
};
inline State& state() { static thread_local State s; return s; }

inline bool takeFollowUpdate() { auto& s = state(); const bool was = s.followUpdate; s.followUpdate = false; return was; }
inline bool takeFollowDraw() { auto& s = state(); const bool was = s.followDraw; s.followDraw = false; return was; }

class Scope {
public:
    explicit Scope(const char* what) { if(state().active) begin(what); }
    // prefix + name, joined only while a Session is open.
    Scope(const char* prefix, const std::string& name) { if(state().active) begin(std::string(prefix) + name); }
    ~Scope() {
        if(!on) return;
        auto& s = state();
        const double elapsed = msSince(start);
        const double inside = s.children.empty() ? 0.0 : s.children.back();
        if(!s.children.empty()) s.children.pop_back();
        if(!s.children.empty()) s.children.back() += elapsed;
        if(!s.active) return; // (Its Session closed first: nothing to add to.)
        auto& entry = s.entries[label];
        entry.self += std::max(0.0, elapsed - inside);
        if(--entry.open <= 0) { entry.open = 0; entry.total += elapsed; }
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    void begin(std::string name) {
        on = true; label = std::move(name);
        auto& s = state();
        auto& entry = s.entries[label];
        ++entry.calls; ++entry.open;
        s.children.push_back(0.0);
        start = Clock::now();
    }
    bool on = false;
    std::string label;
    Clock::time_point start;
};

class Session {
public:
    // describe: what the call was about ("4--A -> 5--B"), asked only when the
    // table is logged. reportAboveMs: shorter calls log nothing. enabled:
    // false makes it measure nothing (as does a Session already open).
    Session(const char* name, std::function<std::string()> describe = nullptr, double reportAboveMs = 5.0, bool enabled = true)
        : name(name), describe(std::move(describe)), threshold(reportAboveMs) {
        auto& s = state();
        if(!enabled || s.active) return;
        on = true; s.active = true; s.entries.clear(); s.children.clear();
        start = Clock::now();
    }
    ~Session() {
        if(!on) return;
        const double elapsed = msSince(start);
        auto& s = state();
        s.active = false;
        if(elapsed < threshold) { s.entries.clear(); s.children.clear(); return; }
        try { log(elapsed); } catch(...) {}
        s.entries.clear(); s.children.clear();
        if(follows) { s.followUpdate = true; s.followDraw = true; }
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    // The runtime's next update and draw are timed after this one logs.
    void followUp() { follows = true; }
private:
    void log(double elapsed) const {
        auto& s = state();
        std::vector<std::pair<std::string, Entry>> rows(s.entries.begin(), s.entries.end());
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second.self > b.second.self; });
        char line[512];
        std::string text = name;
        if(describe) { const auto what = describe(); if(!what.empty()) text += " " + what; }
        std::snprintf(line, sizeof(line), ": %.1f ms", elapsed);
        text += line;
        if(!rows.empty()) text += "\n   self ms  total ms  calls  what";
        const size_t shown = std::min<size_t>(rows.size(), 40);
        double measured = 0, rest = 0; int restCalls = 0;
        for(size_t i = 0; i < rows.size(); ++i) {
            const auto& entry = rows[i].second;
            measured += entry.self;
            if(i >= shown) { rest += entry.self; restCalls += entry.calls; continue; }
            std::snprintf(line, sizeof(line), "\n  %8.2f  %8.2f  %5d  %s", entry.self, entry.total, entry.calls, rows[i].first.c_str());
            text += line;
        }
        if(rows.size() > shown) {
            std::snprintf(line, sizeof(line), "\n  %8.2f            %5d  (%d more labels)", rest, restCalls, int(rows.size() - shown));
            text += line;
        }
        if(!rows.empty()) {
            std::snprintf(line, sizeof(line), "\n  %8.2f                   (outside every label)", std::max(0.0, elapsed - measured));
            text += line;
        }
        ofLogNotice("MacroMixer profile") << text;
    }
    bool on = false, follows = false;
    std::string name;
    std::function<std::string()> describe;
    double threshold = 5.0;
    Clock::time_point start;
};

}
