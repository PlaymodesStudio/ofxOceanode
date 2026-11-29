//
//  ofxOceanodeTimelineAliases.h
//  ofxOceanode
//
//  Timelines name a node as its preset saved it ("Ranger_6/Min_Out"). A canvas
//  may run its nodes under other numbers than the preset its timelines belong
//  to: a MacroMixer graph that morphed in place keeps the numbers it had,
//  while the destination's timelines name the destination's (a running node
//  is matched to a saved one by the part it plays, not by its number).
//
//  Such a canvas has its pairs here, saved key -> running key
//  ("Ranger_6" -> "Ranger_5"), under its running canvas id. A Macro's pair
//  renames its canvas level in a path too ("Macro 7" -> "Macro 3").
//
//  Paths from the root (ofxOceanodeContainer::findTimelineParameter,
//  getTimelineParameterPath) are in running names. Whoever holds a path as a
//  timeline keeps it translates it with toRunning and toSaved where it meets
//  the graph. With no pairs anywhere (nearly always) both return the path as
//  it is, at the cost of one atomic read.
//
//  Text only, and header-only: it knows no container.
//

#pragma once

#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <string>

namespace ofxOceanodeTimelineAliases {

// Saved key -> running key, of one canvas.
using Pairs = std::map<std::string, std::string>;

namespace detail {
struct Entry { Pairs toRunning, toSaved; };
// (Never destroyed: a graph may go after the statics do, at exit.)
inline std::map<std::string, Entry>& registry() {
    static auto* entries = new std::map<std::string, Entry>();
    return *entries;
}
inline std::mutex& mutex() {
    static auto* guard = new std::mutex();
    return *guard;
}
inline std::atomic<int>& count() {
    static std::atomic<int> entries{0};
    return entries;
}
inline bool isRoot(const std::string& canvas) { return canvas.empty() || canvas == "Canvas" || canvas == "0"; }
inline bool isUnder(const std::string& canvas, const std::string& root) {
    return canvas == root || (canvas.size() > root.size() + 3 && canvas.compare(0, root.size(), root) == 0 &&
                              canvas.compare(root.size(), 3, " / ") == 0);
}
inline std::string translate(const std::string& baseCanvas, const std::string& path, bool toRunning) {
    if(count().load() == 0 || path.empty() || path.compare(0, 3, "../") == 0) return path;
    // A path from the root is in running names already: the root's own
    // timelines keep it so.
    if(isRoot(baseCanvas)) return path;
    std::lock_guard<std::mutex> lock(mutex());
    const auto& entries = registry();
    const size_t separator = path.find("::");
    const std::string canvasPart = separator == std::string::npos ? std::string() : path.substr(0, separator);
    std::string local = separator == std::string::npos ? path : path.substr(separator + 2);
    // The canvas being walked, in running names (what the registry is keyed by).
    std::string running = baseCanvas;
    std::string canvas;
    bool changed = false;
    for(size_t from = 0; !canvasPart.empty() && from <= canvasPart.size();) {
        const size_t cut = canvasPart.find(" / ", from);
        const std::string level = canvasPart.substr(from, cut == std::string::npos ? std::string::npos : cut - from);
        from = cut == std::string::npos ? canvasPart.size() + 1 : cut + 3;
        std::string translated = level;
        // A macro's canvas is "Macro <number>", its node "Macro_<number>".
        const auto entry = entries.find(running);
        if(entry != entries.end() && level.compare(0, 6, "Macro ") == 0) {
            const Pairs& pairs = toRunning ? entry->second.toRunning : entry->second.toSaved;
            const auto pair = pairs.find("Macro_" + level.substr(6));
            if(pair != pairs.end() && pair->second.compare(0, 6, "Macro_") == 0) {
                translated = "Macro " + pair->second.substr(6);
                changed = true;
            }
        }
        const std::string& runningLevel = toRunning ? translated : level;
        running = running.empty() ? runningLevel : running + " / " + runningLevel;
        canvas += (canvas.empty() ? "" : " / ") + translated;
    }
    const auto entry = entries.find(running);
    if(entry != entries.end()) {
        const Pairs& pairs = toRunning ? entry->second.toRunning : entry->second.toSaved;
        const size_t slash = local.find('/');
        const auto pair = pairs.find(local.substr(0, slash));
        if(pair != pairs.end()) {
            local = pair->second + (slash == std::string::npos ? std::string() : local.substr(slash));
            changed = true;
        }
    }
    if(!changed) return path;
    return canvas.empty() ? local : canvas + "::" + local;
}
} // namespace detail

// Whether the canvas `root`, or a canvas inside it, has pairs.
inline bool anyUnder(const std::string& root) {
    if(detail::count().load() == 0) return false;
    std::lock_guard<std::mutex> lock(detail::mutex());
    for(const auto& entry : detail::registry())
        if(detail::isUnder(entry.first, root)) return true;
    return false;
}

// Whether the pairs of `root` and of the canvases inside it are other than
// `canvases` (by running canvas id; a canvas with no pairs is left out).
inline bool differUnder(const std::string& root, const std::map<std::string, Pairs>& canvases) {
    if(detail::count().load() == 0) return !canvases.empty();
    std::lock_guard<std::mutex> lock(detail::mutex());
    size_t found = 0;
    for(const auto& entry : detail::registry()) {
        if(!detail::isUnder(entry.first, root)) continue;
        const auto same = canvases.find(entry.first);
        if(same == canvases.end() || same->second != entry.second.toRunning) return true;
        ++found;
    }
    return found != canvases.size();
}

// The pairs of `root` and of the canvases inside it become `canvases`: every
// other canvas there has none from now on. (All canvases of one graph at
// once, so none of a node that is gone stays behind.)
inline void replaceUnder(const std::string& root, const std::map<std::string, Pairs>& canvases) {
    std::lock_guard<std::mutex> lock(detail::mutex());
    auto& entries = detail::registry();
    for(auto entry = entries.begin(); entry != entries.end();)
        entry = detail::isUnder(entry->first, root) ? entries.erase(entry) : std::next(entry);
    for(const auto& canvas : canvases) {
        if(!detail::isUnder(canvas.first, root)) continue;
        detail::Entry entry;
        for(const auto& pair : canvas.second) {
            if(pair.first == pair.second) continue;
            entry.toRunning[pair.first] = pair.second;
            entry.toSaved[pair.second] = pair.first;
        }
        if(!entry.toRunning.empty()) entries[canvas.first] = std::move(entry);
    }
    detail::count().store(static_cast<int>(entries.size()));
}

// Forgets `root` and every canvas inside it: their graph is gone.
inline void dropUnder(const std::string& root) {
    if(detail::count().load() == 0) return;
    replaceUnder(root, {});
}

// A path relative to the canvas with the running id baseCanvas, from the
// names its timelines keep to the running ones, and back. A path naming no
// paired node comes back as it is; so does a path from the root (running
// names already) and a "../" path (translated from the canvas it starts in).
inline std::string toRunning(const std::string& baseCanvas, const std::string& path) {
    return detail::translate(baseCanvas, path, true);
}
inline std::string toSaved(const std::string& baseCanvas, const std::string& path) {
    return detail::translate(baseCanvas, path, false);
}

} // namespace ofxOceanodeTimelineAliases
