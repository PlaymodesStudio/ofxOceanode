#!/usr/bin/env python3
"""The Jazz Walk node plays what it played before its walk moved to ofxOceanodeJazzWalk.h.

ofxSantiNodes' jazzWalk.h as it was in commit a8037b3 (taken from git) and as
it is now, each compiled against the same small stand-in for openFrameworks
and the node base (a clock the test moves, one stream of random numbers, a
log of every value the node writes to its Pitch and VelGate outputs), then
driven through the same 400,000 frames with the same changes of parameters,
tempo and Reset along the way. The two logs must be identical, for 6 seeds.
Standard library only (a few seconds). Skipped when ofxSantiNodes or that
commit is not there.
"""
import subprocess, sys, tempfile
from pathlib import Path

CORE = Path(__file__).resolve().parents[1]
SANTI = CORE.parent / 'ofxSantiNodes'
COMMIT = 'a8037b3'

STUBS = r'''
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>
using namespace std;
struct Harness {
    uint64_t now = 1000, rng = 1, events = 0, hash = 1469598103934665603ULL;
    float unit() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (float)((rng >> 11) & 0xFFFFFF) / 16777216.0f; }
    void log(const string& name, double value) {
        ++events;
        auto mix = [&](uint64_t v) { hash ^= v; hash *= 1099511628211ULL; };
        mix(now); for(char c : name) mix((uint64_t)c); mix((uint64_t)llround(value * 100000.0));
    }
};
inline Harness& harness() { static Harness h; return h; }
inline uint64_t ofGetElapsedTimeMillis() { return harness().now; }
inline float ofRandom(float max) { return max * harness().unit(); }
inline float ofRandom(float a, float b) { return a + (b - a) * harness().unit(); }
inline float ofNoise(float x) { return 0.5f + 0.5f * sin(x * 1.7f) * cos(x * 0.31f); }
inline float ofMap(float v, float a, float b, float c, float d) { return (v - a) / (b - a) * (d - c) + c; }
struct ofEventArgs {};
struct ofColor { ofColor(int, int, int) {} };
struct ofEventListeners { template<typename T> void push(T) {} };
template<typename T> struct ofParameter {
    T value{}; string name; function<void(T&)> listener;
    ofParameter& set(const string& n, const T& v) { name = n; value = v; return *this; }
    ofParameter& set(const string& n, const T& v, const T&, const T&) { name = n; value = v; return *this; }
    const T& get() const { return value; }
    operator const T&() const { return value; }
    ofParameter& operator=(const T& v) { value = v; harness().log(name, (double)v); return *this; }   // (the node writes its outputs only)
    int newListener(function<void(T&)> f) { listener = f; return 0; }
    void poke(const T& v) { value = v; if(listener) listener(value); }   // (the patch changes a parameter)
};
template<> struct ofParameter<void> {
    string name; function<void()> listener;
    ofParameter& set(const string& n) { name = n; return *this; }
    int newListener(function<void()> f) { listener = f; return 0; }
    void poke() { if(listener) listener(); }
};
struct ofxOceanodeNodeModel {
    string description;
    ofxOceanodeNodeModel(const string&) {}
    virtual ~ofxOceanodeNodeModel() {}
    virtual void setup() {}
    virtual void update(ofEventArgs&) {}
    virtual void setBpm(float) {}
    template<typename P> void addParameter(P&) {}
    template<typename P> void addOutputParameter(P&) {}
    void addSeparator(const string&, ofColor) {}
    void addParameterDropdown(ofParameter<int>& p, const string& n, int v, vector<string>) { p.set(n, v); }
};
'''

DRIVER = r'''
#define private public
#include "jazzWalk.h"
#undef private
int main(int argc, char** argv) {
    harness().rng = 88172645463325252ULL + (uint64_t)atoi(argv[1]) * 7919;
    uint64_t driver = 0x9E3779B97F4A7C15ULL ^ (uint64_t)atoi(argv[1]);
    auto pick = [&](int n) { driver ^= driver << 13; driver ^= driver >> 7; driver ^= driver << 17; return (int)((driver >> 20) % (uint64_t)n); };
    auto frac = [&]() { return (float)pick(1001) / 1000.0f; };
    jazzWalk node;
    node.setup();
    ofEventArgs args;
    static const vector<vector<int>> scales = {{0,2,4,5,7,9,11}, {0,3,5,7,10}, {0,2,3,5,7,8,10}, {0,1,2,3,4,5,6,7,8,9,10,11}, {0, 7}};
    static const vector<vector<int>> chords = {{0,4,7}, {2,5,9}, {7,11,2,5}, {0}, {}};
    static const vector<vector<float>> durs = {{0.25f,0.5f,0.5f,1.0f,2.0f}, {0.125f,0.25f}, {1.0f,2.0f,4.0f}, {0.5f}, {0.25f,0.75f,1.5f}};
    for(int frame = 0; frame < 400000; ++frame) {
        harness().now += pick(10) == 0 ? (uint64_t)(1 + pick(60)) : 16;
        if(pick(1500) == 0) {
            switch(pick(16)) {
                case 0: node.scale.poke(scales[pick(5)]); break;
                case 1: node.chord.poke(chords[pick(5)]); break;
                case 2: node.minPitch.poke(24 + pick(48)); break;
                case 3: node.maxPitch.poke(48 + pick(60)); break;
                case 4: node.setBpm(pick(8) == 0 ? 0.0f : 40.0f + 200.0f * frac()); break;
                case 5: node.durations.poke(durs[pick(5)]); break;
                case 6: node.chance.poke(frac()); node.maxStep.poke(1 + pick(12)); break;
                case 7: node.chordStrength.poke(frac()); node.durBias.poke(2.0f * frac() - 1.0f); break;
                case 8: node.runProb.poke(frac()); node.activity.poke(frac()); node.silenceChance.poke(frac()); break;
                case 9: node.minVel.poke(frac() * 0.5f); node.maxVel.poke(0.5f + frac() * 0.5f); node.expression.poke(frac()); break;
                case 10: node.repeatChance.poke(frac()); node.motifMutation.poke(frac()); break;
                case 11: node.trillChance.poke(frac()); node.trillInterval.poke(pick(5)); node.trillSpeed.poke(pick(3)); break;
                case 12: node.tremoloChance.poke(frac()); node.tremoloDepth.poke(frac()); node.tremoloSpeed.poke(pick(4)); break;
                case 13: node.transpose.poke(96.0f * frac() - 48.0f); break;
                case 14: node.resetParam.poke(); break;
                default: break;
            }
        }
        node.update(args);
    }
    printf("%llu events, hash %llu\n", (unsigned long long)harness().events, (unsigned long long)harness().hash);
    return 0;
}
'''


def main():
    if not (SANTI / 'src/jazzWalk.h').exists():
        print('SKIP: ofxSantiNodes is not beside this addon')
        return 0
    shown = subprocess.run(['git', '-C', str(SANTI), 'show', f'{COMMIT}:src/jazzWalk.h'], capture_output=True, text=True)
    if shown.returncode != 0:
        print(f'SKIP: commit {COMMIT} is not in ofxSantiNodes')
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'stubs').mkdir()
        (tmp / 'stubs/ofxOceanodeNodeModel.h').write_text(STUBS)
        (tmp / 'before').mkdir()
        (tmp / 'before/jazzWalk.h').write_text(shown.stdout)
        (tmp / 'main.cpp').write_text(DRIVER)
        builds = {'before': ['-I' + str(tmp / 'before')], 'now': ['-I' + str(SANTI / 'src'), '-I' + str(CORE / 'src')]}
        for name, includes in builds.items():
            subprocess.run(['clang++', '-std=c++17', '-O1', '-w', '-I' + str(tmp / 'stubs'), *includes, str(tmp / 'main.cpp'), '-o', str(tmp / (name + '.bin'))], check=True)
        total = 0
        for seed in range(1, 7):
            out = {name: subprocess.run([str(tmp / (name + '.bin')), str(seed)], capture_output=True, text=True, check=True).stdout.strip() for name in builds}
            if out['before'] != out['now']:
                print(f"FAIL: seed {seed}: before {out['before']}; now {out['now']}")
                return 1
            total += int(out['now'].split()[0])
        print(f'Jazz Walk passed: {total} output writes over 6 runs identical to the node before, through parameter, tempo and Reset changes.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
