#!/usr/bin/env python3
"""Verify Global Pitch's scale table: quantization, Shift (degrees, carried across octaves) and Scale Root,
and its scopes: the state a destination follows by canvas (All Levels, This Level, This Level + Submacros).

Compiles the real ofxOceanodeGlobalPitch.h against a stub node model, so no
openFrameworks app is needed. Requires Python 3 and clang++.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

# What ofxOceanodeGlobalPitch.h takes from the node model and OF.
STUB_MODEL = r'''
#pragma once
#include <sstream>
#include <string>
#include <vector>
class ofxOceanodeNodeModel {
public:
    std::string parents = "Canvas";
    std::string getParents() const { return parents; }
    std::string nodeName() const { return "Stub"; }
    int getNumIdentifier() const { return 1; }
};
inline unsigned long long ofGetElapsedTimeMicros() { return 0; }
inline std::string ofToString(int v) { std::ostringstream s; s << v; return s.str(); }
inline std::vector<std::string> ofSplitString(const std::string& text, const std::string& sep, bool, bool) {
    std::vector<std::string> out;
    size_t from = 0;
    while(from <= text.size()) {
        const size_t at = text.find(sep, from);
        const std::string part = text.substr(from, at == std::string::npos ? std::string::npos : at - from);
        if(!part.empty()) out.push_back(part);
        if(at == std::string::npos) break;
        from = at + sep.size();
    }
    return out;
}
'''

CASES = r'''
#include "ofxOceanodeGlobalPitch.h"
#include <cassert>
#include <cmath>
#include <iostream>
using GP = ofxOceanodeGlobalPitch;
static void nearAt(float a, float b, int line) {
    if(std::abs(a - b) >= 1e-5f) { std::cerr << "line " << line << ": expected " << b << ", got " << a << "\n"; assert(false); }
}
#define near(a, b) nearAt((a), (b), __LINE__)
int main() {
    const std::vector<float> pentatonic = {0, 3, 5, 7, 10}; // C minor pentatonic
    // No shift: the nearest degree (the lower one on a tie).
    auto plain = GP::offsetsFor(pentatonic);
    near(plain[0], 0); near(plain[2], 1); near(plain[4], -1); near(plain[11], -1); near(plain[8], -1);
    // Shift +1: every degree to the next one; past the top degree it carries
    // into the octave above, so a melody keeps its contour.
    auto up = GP::offsetsFor(pentatonic, 1);
    near(up[0], 3);   // C  -> Eb
    near(up[3], 2);   // Eb -> F
    near(up[5], 2);   // F  -> G
    near(up[7], 3);   // G  -> Bb
    near(up[10], 2);  // Bb -> C of the next octave
    near(up[2], 3);   // D quantizes to Eb, then -> F
    // Shift -1 carries below the first degree; shifting by the scale's size is an octave.
    near(GP::offsetsFor(pentatonic, -1)[0], -2); // C -> Bb of the octave below
    near(GP::offsetsFor(pentatonic, -1)[3], -3); // Eb -> C
    for(int pc = 0; pc < 12; pc++) {
        near(GP::offsetsFor(pentatonic, 5)[pc], plain[pc] + 12);
        near(GP::offsetsFor(pentatonic, -5)[pc], plain[pc] - 12);
        near(GP::offsetsFor(pentatonic, 4)[pc], GP::offsetsFor(pentatonic, -1)[pc] + 12);
        near(GP::offsetsFor(pentatonic, 7)[pc], GP::offsetsFor(pentatonic, 2)[pc] + 12);
    }
    assert(GP::distinctDegrees({4, 0, 2, 12, 5, 7, 9, 11}).size() == 7);
    // Degrees given unsorted, repeated or above 11 are one scale.
    auto major = GP::offsetsFor({4, 0, 2, 12, 5, 7, 9, 11}, 2);
    near(major[0], 4); near(major[11], 3); // C -> E, B -> D of the next octave
    // A one-degree scale: every note is that degree (G: the C above); a shift moves it by octaves.
    near(GP::offsetsFor({0})[7], 5);
    near(GP::offsetsFor({0}, 1)[7], 17);
    // Scale Root: the degrees count from it (a D major triad is D, F#, A).
    auto dMajor = GP::offsetsFor({0, 4, 7}, 0, 2);
    near(dMajor[2], 0); near(dMajor[3], -1); near(dMajor[5], 1); near(dMajor[9], 0);
    near(GP::offsetsFor({0, 4, 7}, 1, 2)[9], 5); // A -> D of the next octave

    // Through apply(): scale, shift, then transpose, for a following node.
    ofxOceanodeNodeModel node;
    GP::follow(&node, true, {});
    GP::setScale(pentatonic, true);
    GP::setShift(1);
    near(GP::apply(&node, 60), 63);  // C4 -> Eb4
    near(GP::apply(&node, 65), 67);  // F4 -> G4
    near(GP::apply(&node, 70), 72);  // Bb4 -> C5 (next octave)
    // A fractional note keeps its fraction: quantized by its nearest semitone.
    near(GP::apply(&node, 61.37f), 63.37f); // C#4 (nearest C) -> Eb, +0.37
    near(GP::apply(&node, 70.5f), 71.5f); // rounds to B, which quantizes to Bb (tie: the lower) -> C5, keeping +0.5
    GP::setTranspose(2);
    near(GP::apply(&node, 60), 65);  // shifted to Eb, then +2
    GP::setTranspose(0);
    // The low scale has its own shift, along its own degrees, below the split.
    GP::setLowScale({0, 7}, 60, true);
    near(GP::apply(&node, 48), 48);  // the main shift leaves the low scale alone
    GP::setLowShift(1);
    near(GP::apply(&node, 48), 55);  // C3 -> G3 (low scale: C, G)
    near(GP::apply(&node, 55), 60);  // G3 -> C4 (next octave)
    near(GP::apply(&node, 60), 63);  // at the split: the main scale, its own shift
    GP::setLowShift(0);
    // A bypassed scale shifts nothing.
    GP::setScale(pentatonic, false);
    GP::setLowScale({}, 0, false);
    near(GP::apply(&node, 61), 61);
    GP::setShift(0);

    // Scopes. Canvas paths: a macro is not inside another whose name it starts with.
    assert(GP::within("Macro 1 / Macro 2", "Macro 1") && GP::within("Macro 1", "Canvas"));
    assert(!GP::within("Macro 10", "Macro 1") && !GP::within("Canvas", "Macro 1"));
    ofxOceanodeNodeModel inMacro, inSub, inOther;
    inMacro.parents = "Macro 1"; inSub.parents = "Macro 1 / Macro 2"; inOther.parents = "Macro 10";
    for(auto* n : {&inMacro, &inSub, &inOther}) GP::follow(n, true, {});
    GP::setTranspose(1);                                   // All Levels
    for(auto* n : {&node, &inMacro, &inSub, &inOther}) near(GP::apply(n, 60), 61);
    const int tree = GP::claim(GP::Subtree, "Macro 1");    // Macro 1 and its submacros
    assert(tree > 0 && GP::claim(GP::Subtree, "Macro 1") == tree && GP::holders(tree) == 2);
    GP::release(tree);
    GP::setTranspose(5, tree);
    near(GP::apply(&node, 60), 61); near(GP::apply(&inOther, 60), 61);
    near(GP::apply(&inMacro, 60), 65); near(GP::apply(&inSub, 60), 65);
    const int level = GP::claim(GP::Level, "Macro 1");     // nearer than the Subtree, for its own canvas only
    assert(level > 0 && level != tree);
    GP::setTranspose(7, level);
    near(GP::apply(&inMacro, 60), 67); near(GP::apply(&inSub, 60), 65);
    const int sub = GP::claim(GP::Level, "Macro 1 / Macro 2");
    GP::setTranspose(-2, sub);
    near(GP::apply(&inSub, 60), 58);
    // Ticks live in the state a destination follows, under a name relative to its canvas.
    GP::setFollows(&inSub, GP::Transpose, false);
    near(GP::apply(&inSub, 60), 60);
    assert(GP::overridesText(GP::Transpose, sub) == "Stub 1=0\n" && GP::overridesText(GP::Transpose).empty());
    // A scope leaving: its destinations fall back to the next one out.
    GP::release(sub);
    near(GP::apply(&inSub, 60), 65);
    GP::release(level);
    near(GP::apply(&inMacro, 60), 65);
    GP::release(tree);
    near(GP::apply(&inMacro, 60), 61);
    // Every slot taken: -1, and nothing changes.
    std::vector<int> taken;
    for(int i = 0; i < GP::MaxScopes + 2; i++) taken.push_back(GP::claim(GP::Level, "Macro " + ofToString(20 + i)));
    assert(taken[GP::MaxScopes - 2] > 0 && taken[GP::MaxScopes - 1] == -1);
    for(int slot : taken) GP::release(slot);
    // Glide (the transpose's) and Shift Glide (the scale's and its shifts') run
    // on their own: one jumps while the other is still on its way.
    GP::setTranspose(0); GP::setScaleRoot(0); GP::setNegative(false, 0); GP::setShortestPath(false);
    GP::setTransposeWrap(false, 0); GP::setScale({0, 2, 4, 5, 7, 9, 11}, true); GP::setShift(0);
    GP::setGlide(0); GP::setShiftGlide(0); GP::advance();
    const float rest = GP::apply(&node, 60, 0, false);
    GP::setGlide(5); GP::setShiftGlide(0);
    GP::setTranspose(12); GP::setShift(1);
    float gliding = GP::apply(&node, 60, 0, false);
    assert(gliding > rest + 1.99f && gliding < rest + 3.0f);   // the shift landed (C to D), the transpose has not
    GP::setGlide(0);
    near(GP::apply(&node, 60, 0, false), rest + 14);
    GP::setShiftGlide(5);
    GP::setTranspose(0); GP::setShift(0);
    gliding = GP::apply(&node, 60, 0, false);
    assert(gliding > rest + 1.0f && gliding < rest + 2.01f);   // the transpose landed, the shift slides back
    GP::setShiftGlide(0);
    near(GP::apply(&node, 60, 0, false), rest);
    for(auto* n : {&node, &inMacro, &inSub, &inOther}) GP::unfollow(n);
    std::cout << "Global Pitch passed: nearest degree, Shift across octaves, Scale Root, low scale, bypass, transpose order, scopes, independent glides.\n";
}
'''


def main():
    with tempfile.TemporaryDirectory(prefix="oceanode-global-pitch-") as folder:
        folder = Path(folder)
        (folder / "ofxOceanodeNodeModel.h").write_text(STUB_MODEL)
        # A copy of the header next to the stub, so its quoted include finds the stub first.
        (folder / "ofxOceanodeGlobalPitch.h").write_text((ROOT / "src/Nodes/ofxOceanodeGlobalPitch.h").read_text())
        cpp = folder / "regression.cpp"
        cpp.write_text(CASES)
        binary = folder / "regression"
        subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++17", "-O1", "-g",
                        "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                        "-I" + str(folder), str(cpp),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
