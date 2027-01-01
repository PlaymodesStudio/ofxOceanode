//
//  ofxOceanodeJazzWalk.h
//  ofxOceanode
//
//  The Jazz Walk as pure code: a melodic random walk over a scale, pulled
//  towards chord tones, with momentum, weighted durations and runs, phrase
//  rests (Activity), breathing silences, noise-shaped velocities, motifs
//  repeated (and shifted), trills and tremolos. The Jazz Walk node
//  (ofxSantiNodes) and the timeline piano roll's Walk tab
//  (ofxOceanodeTimeline) both run this, so they follow the same rules.
//
//  It is a clock-agnostic state machine. The caller owns the time: it asks
//  due(now) and calls fire(now); the walker sets its pitch and gate level
//  through onPitch / onVelGate and decides when it wants to be fired next.
//  Times are in the caller's units, which beatsToTime gives for a number of
//  beats (the node: milliseconds at the current tempo; the piano roll: beats). Every random
//  choice comes from `random` (the node: openFrameworks' generator; the piano
//  roll: a seeded one), every velocity contour from `noise`.
//
//  No node, no parameters, no GUI. Header only.
//

#pragma once

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <set>
#include <utility>
#include <vector>

namespace ofxOceanodeJazzWalk {

struct Settings {
    std::vector<int> scale = {0, 2, 4, 5, 7, 9, 11};
    std::vector<int> chord = {0, 4, 7};
    float chordStrength = 0.6f;
    int minPitch = 48, maxPitch = 84;
    float transpose = 0.0f;
    float chance = 0.9f;
    int maxStep = 3;
    std::vector<float> durations = {0.25f, 0.5f, 0.5f, 1.0f, 2.0f};   // beats
    float durBias = 0.0f, runProb = 0.35f, activity = 0.8f, silenceChance = 0.15f;
    float minVel = 0.4f, maxVel = 0.9f, expression = 0.7f;
    float repeatChance = 0.25f, motifMutation = 0.5f;
    float trillChance = 0.2f;
    int trillInterval = 0;      // 0 = 1st .. 4 = 5th scale step up
    int trillSpeed = 0;         // 0 = 1/8, 1 = 1/16, 2 = 1/32 of a beat per alternation
    float tremoloChance = 0.2f, tremoloDepth = 0.5f;
    int tremoloSpeed = 3;       // 0 = 1/8, 1 = 1/16, 2 = 1/32, 3 = random
};

class Walker {
public:
    Settings s;
    // A number in [min, max); a smooth value in 0..1 along x.
    std::function<float(float min, float max)> random;
    std::function<float(float x)> noise;
    // The pitch (MIDI, transposed) and the gate level (0: silent) it sets.
    std::function<void(int)> onPitch;
    std::function<void(float)> onVelGate;
    // Beats in the caller's time units (unset: the units are beats).
    std::function<float(float beats)> beatsToTime;
    bool wholeUnits = false;    // every span cut to whole units (a clock in milliseconds)

    // The scale and chord over the range: after s.scale, s.chord, s.minPitch
    // or s.maxPitch changed. The place in the walk is kept where it can be.
    void expandScales() {
        expandedScale.clear();
        expandedChord.clear();
        std::set<int> scalePCs, chordPCs;
        for (int p : s.scale) scalePCs.insert(p % 12);
        for (int p : s.chord) chordPCs.insert(p % 12);
        int lo = s.minPitch, hi = s.maxPitch;
        if (lo > hi) std::swap(lo, hi);
        for (int note = lo; note <= hi; note++) {
            int pc = note % 12;
            if (scalePCs.count(pc)) expandedScale.push_back(note);
            if (chordPCs.count(pc)) expandedChord.push_back(note);
        }
        if (!expandedScale.empty()) {
            currentScaleIndex = std::clamp(currentScaleIndex, 0, (int)expandedScale.size() - 1);
            currentPitch = expandedScale[currentScaleIndex];
        }
    }
    // Starts in the middle of the range, to be fired at `now`.
    void start(double now) {
        expandScales();
        if (!expandedScale.empty()) {
            currentScaleIndex = (int)expandedScale.size() / 2;
            currentPitch = expandedScale[currentScaleIndex];
        }
        nextNoteTime = now;
    }
    // Only the phase: momentum, motif and silence flow are kept. An ornament
    // under way ends by itself at the next fire.
    void resetPhase(double now) { nextNoteTime = now; }

    bool empty() const { return expandedScale.empty(); }
    bool due(double now) const { return now >= nextNoteTime; }
    double nextTime() const { return nextNoteTime; }
    // Whether the last fire began or continued an ornament, and which.
    bool inTrill() const { return ornamentMode == OrnamentMode::Trill; }
    bool inTremolo() const { return ornamentMode == OrnamentMode::Tremolo; }

    // What it does when it is due: an ornament's next step, a motif's next
    // note, or a new note, silence or phrase rest.
    void fire(double now) {
        switch (ornamentMode) {
            case OrnamentMode::TrillWaiting:   startTrill(now);   return;
            case OrnamentMode::Trill:          stepTrill(now);    return;
            case OrnamentMode::TremoloWaiting: startTremolo(now); return;
            case OrnamentMode::Tremolo:        stepTremolo(now);  return;
            default: break;
        }
        if (inMotif && !motifBuffer.empty()) { playMotifNote(now); return; }
        generateNewNote(now);
    }

private:
    // ── Expanded note sets ────────────────────────────────────────────────────
    std::vector<int> expandedScale;
    std::vector<int> expandedChord;

    // ── Walk state ────────────────────────────────────────────────────────────
    int   currentScaleIndex = 0;
    int   currentPitch      = 60;
    int   momentum          = 0;   // [-3 .. +3]

    double nextNoteTime = 0.0;
    float  velNoisePhase = 0.0f;

    // ── Silence state ─────────────────────────────────────────────────────────
    int   silenceStreak = 0;
    float lastDuration  = 0.5f;

    // ── Phrase activity state ─────────────────────────────────────────────────
    // A "phrase" is the span between two long notes (natural phrase boundaries).
    // Activity decides at each boundary whether the performer plays or rests.
    bool   phraseResting     = false;
    double phraseRestEndTime = 0.0;

    // ── Motif state ───────────────────────────────────────────────────────────
    struct NoteEvent {
        int   scaleIndex;  // -1 = silence
        float duration;    // beats
        float velocity;
    };
    std::deque<NoteEvent>  recentNotes;
    std::vector<NoteEvent> motifBuffer;
    int  motifIndex        = 0;
    int  motifRepeat       = 0;
    int  motifRepeatsTotal = 0;
    bool inMotif           = false;

    // ── Ornament state machine ────────────────────────────────────────────────
    enum class OrnamentMode { None, TrillWaiting, Trill, TremoloWaiting, Tremolo };
    OrnamentMode ornamentMode = OrnamentMode::None;

    double noteEndTime       = 0.0;   // end of the note slot containing the ornament
    double ornamentStartTime = 0.0;   // mid-note moment when trill/tremolo begins

    // Trill
    bool  trillAlternate   = false;   // false = base note, true = upper note
    int   trillTargetIndex = 0;
    float currentNoteVel   = 0.0f;

    // Tremolo
    float tremoloBaseVel = 0.0f;
    float tremoloSpeedTime = 0.0f;
    float tremoloTotalTime = 0.0f;

    // ── Low-level helpers ─────────────────────────────────────────────────────

    float rnd(float max) { return random(0.0f, max); }
    float beatToTime(float beats) const { return beatsToTime ? beatsToTime(beats) : beats; }
    // A span as the clock counts it.
    double span(float time) const { return wholeUnits ? (double)(uint64_t)time : (double)time; }
    void setPitch(int pitch) { if (onPitch) onPitch(pitch); }
    void setVelGate(float level) { if (onVelGate) onVelGate(level); }

    bool isChordTone(int midiNote) const {
        int pc = midiNote % 12;
        for (int c : s.chord) if (c % 12 == pc) return true;
        return false;
    }

    int transposedPitch(int midiNote) const {
        return std::clamp((int)std::round(midiNote + s.transpose), 0, 127);
    }

    // Beat-interval per trill alternation (beats)
    float trillSubdivBeats() const {
        switch (s.trillSpeed) {
            case 0:  return 0.5f;    // 1/8
            case 1:  return 0.25f;   // 1/16
            default: return 0.125f;  // 1/32
        }
    }

    float tremoloSpeedBeats() {
        switch (s.tremoloSpeed) {
            case 0:  return 0.5f;                       // 1/8
            case 1:  return 0.25f;                      // 1/16
            case 2:  return 0.125f;                     // 1/32
            default: return random(0.125f, 0.5f);       // rnd between 1/32 and 1/8
        }
    }

    // ── Note-selection helpers ────────────────────────────────────────────────

    bool shouldBeSilence() {
        // Within-phrase breathing only — Activity is handled at phrase level, not note level.
        float prob = 0.05f;
        if (lastDuration >= 1.0f) prob += 0.25f;                              // post-phrase breath
        if (silenceStreak > 0)    prob += 0.30f * std::min(silenceStreak, 2); // clustering
        if (expandedScale.size() > 1) {
            float rel = (float)currentScaleIndex / (float)(expandedScale.size() - 1);
            if (rel < 0.1f || rel > 0.9f) prob += 0.15f;                      // register extremes
        }
        return rnd(1.0f) < (prob * s.silenceChance);
    }

    // Called at each phrase boundary (long note fired). If Activity says rest,
    // schedules a silent period whose length grows with lower activity.
    void tryEnterPhraseRest(double noteEnd) {
        if (rnd(1.0f) < s.activity) return;  // performer keeps playing
        float act = s.activity;
        // Rest duration: 1–5 beats, longer when activity is lower
        float restBeats = random(1.0f, 1.0f + 4.0f * (1.0f - act));
        phraseResting     = true;
        phraseRestEndTime = noteEnd + span(beatToTime(restBeats));
    }

    int selectNextScaleIndex() {
        if (expandedScale.empty()) return 0;
        if (rnd(1.0f) > s.chance) return currentScaleIndex;

        int step = s.maxStep, size = (int)expandedScale.size();
        float cs = s.chordStrength;

        int nearestChordIdx = currentScaleIndex, minDist = INT_MAX;
        for (int si = 0; si < size; si++) {
            if (isChordTone(expandedScale[si])) {
                int d = std::abs(si - currentScaleIndex);
                if (d > 0 && d < minDist) { minDist = d; nearestChordIdx = si; }
            }
        }
        int gravDir = (nearestChordIdx > currentScaleIndex) ?  1 :
                      (nearestChordIdx < currentScaleIndex) ? -1 : 0;

        std::vector<std::pair<int,float>> candidates;
        for (int delta = -step; delta <= step; delta++) {
            if (delta == 0) continue;
            int idx = currentScaleIndex + delta;
            if (idx < 0 || idx >= size) continue;
            float w = 1.0f;
            if (momentum != 0) {
                int ms = (momentum > 0) ? 1 : -1;
                if ((delta > 0) == (ms > 0))
                    w *= 1.0f + std::min(std::abs(momentum), 3) * 0.25f;
            }
            if (isChordTone(expandedScale[idx]))
                w *= 1.0f + cs * 3.0f;
            if (gravDir != 0 && cs > 0 && (delta > 0) == (gravDir > 0))
                w *= 1.0f + cs * 1.5f;
            candidates.push_back({idx, w});
        }
        if (candidates.empty()) return currentScaleIndex;

        float total = 0; for (auto& c : candidates) total += c.second;
        float r = rnd(total), acc = 0;
        for (auto& c : candidates) { acc += c.second; if (r <= acc) return c.first; }
        return candidates.back().first;
    }

    float selectDuration(int scaleIndex) {
        const auto& durs = s.durations;
        if (durs.empty()) return 0.5f;
        bool isChord = (!expandedScale.empty() && scaleIndex >= 0) && isChordTone(expandedScale[scaleIndex]);
        float cs   = s.chordStrength;
        float bias = s.durBias;

        std::vector<float> weights;
        for (float d : durs) {
            // Harmonic shaping: sqrt(d) softens the long-note bias for chord tones
            float w = isChord ? (1.0f*(1.0f-cs) + std::sqrt(d)*cs)
                              : (1.0f*(1.0f-cs) + (1.0f/(d+0.01f))*cs);
            // DurBias: negative = favour short (d^neg = large for small d), positive = favour long
            w *= std::pow(d + 0.01f, bias);
            weights.push_back(std::max(w, 0.01f));
        }

        // RunProb: after a short note, probabilistically lock into short durations
        if (lastDuration <= 0.5f && rnd(1.0f) < s.runProb) {
            float total = 0;
            std::vector<std::pair<int,float>> shortCands;
            for (int i = 0; i < (int)durs.size(); i++) {
                if (durs[i] <= 0.5f) { shortCands.push_back({i, weights[i]}); total += weights[i]; }
            }
            if (!shortCands.empty()) {
                float r = rnd(total), acc = 0;
                for (auto& p : shortCands) { acc += p.second; if (r <= acc) return durs[p.first]; }
                return durs[shortCands.back().first];
            }
        }

        float total = 0; for (float w : weights) total += w;
        float r = rnd(total), acc = 0;
        for (int i = 0; i < (int)durs.size(); i++) { acc += weights[i]; if (r <= acc) return durs[i]; }
        return durs.back();
    }

    float selectSilenceDuration() {
        const auto& durs = s.durations;
        if (durs.empty()) return 0.5f;
        std::vector<float> weights;
        for (float d : durs) weights.push_back(1.0f / (d + 0.1f));
        float total = 0; for (float w : weights) total += w;
        float r = rnd(total), acc = 0;
        for (int i = 0; i < (int)durs.size(); i++) { acc += weights[i]; if (r <= acc) return durs[i]; }
        return durs.front();
    }

    float selectVelocity(int scaleIndex) {
        velNoisePhase += 0.07f;
        float noiseVal = noise(velNoisePhase);
        float lo = s.minVel, hi = s.maxVel;
        // (noise in 0..1 onto lo..hi)
        float base = lo + noiseVal * (hi - lo);
        float vel  = (lo+hi)*0.5f*(1.0f-s.expression) + base*s.expression;
        if (!expandedScale.empty() && scaleIndex >= 0 && isChordTone(expandedScale[scaleIndex]))
            vel += s.chordStrength * 0.15f * (hi - vel);
        return std::clamp(vel, lo, hi);
    }

    void updateMomentum(int oldIdx, int newIdx) {
        int d = newIdx - oldIdx;
        if      (d > 0) momentum = std::min(momentum + 1,  3);
        else if (d < 0) momentum = std::max(momentum - 1, -3);
        if (rnd(1.0f) < 0.25f) {
            if      (momentum > 0) momentum--;
            else if (momentum < 0) momentum++;
        }
    }

    void tryCaptureMotif() {
        if (inMotif || (int)recentNotes.size() < 2) return;
        if (rnd(1.0f) > s.repeatChance) return;
        int len = std::min(2 + (int)rnd(4.0f), (int)recentNotes.size());
        motifBuffer.clear();
        for (int i = (int)recentNotes.size() - len; i < (int)recentNotes.size(); i++)
            motifBuffer.push_back(recentNotes[i]);
        motifIndex = 0; motifRepeat = 0;
        motifRepeatsTotal = 1 + (int)rnd(3.0f);
        inMotif = true;
    }

    // ── Ornament scheduling ───────────────────────────────────────────────────

    // Called after firing a new note. May override nextNoteTime to schedule a
    // mid-note ornament start. Only when not in a motif.
    void tryScheduleOrnament(float duration, float vel, double now) {
        float noteDur = beatToTime(duration);
        float tc  = s.trillChance;
        float trc = s.tremoloChance;
        float roll = rnd(1.0f);

        int   steps     = s.trillInterval + 1;  // 1st=1 .. 5th=5
        int   trillTgt  = currentScaleIndex + steps;
        bool  canTrill  = (trillTgt < (int)expandedScale.size());
        bool  canTremolo = (duration >= 0.75f);

        if (roll < tc && canTrill) {
            // Trill: starts 30–60 % into the note
            float frac     = random(0.30f, 0.60f);
            ornamentStartTime = now + span(noteDur * frac);
            noteEndTime       = now + span(noteDur);
            trillTargetIndex  = trillTgt;
            trillAlternate    = false;
            currentNoteVel    = vel;
            ornamentMode      = OrnamentMode::TrillWaiting;
            nextNoteTime      = ornamentStartTime;

        } else if (roll < tc + trc && canTremolo) {
            // Tremolo: starts 10–35 % into the note
            float frac     = random(0.10f, 0.35f);
            ornamentStartTime = now + span(noteDur * frac);
            noteEndTime       = now + span(noteDur);
            tremoloBaseVel    = vel;
            tremoloTotalTime  = (float)(noteEndTime - ornamentStartTime);
            tremoloSpeedTime  = beatToTime(tremoloSpeedBeats());
            ornamentMode      = OrnamentMode::TremoloWaiting;
            nextNoteTime      = ornamentStartTime;
        }
    }

    // ── Trill ─────────────────────────────────────────────────────────────────

    void startTrill(double now) {
        if (now >= noteEndTime) { ornamentMode = OrnamentMode::None; generateNewNote(now); return; }
        ornamentMode   = OrnamentMode::Trill;
        trillAlternate = true;   // first event fires the upper note
        fireTrill(now);
    }

    void stepTrill(double now) {
        if (now >= noteEndTime) { ornamentMode = OrnamentMode::None; generateNewNote(now); return; }
        trillAlternate = !trillAlternate;
        fireTrill(now);
    }

    void fireTrill(double now) {
        int idx = std::clamp(trillAlternate ? trillTargetIndex : currentScaleIndex,
                             0, (int)expandedScale.size() - 1);
        setPitch(transposedPitch(expandedScale[idx]));
        setVelGate(currentNoteVel);
        nextNoteTime = now + span(beatToTime(trillSubdivBeats()));
    }

    // ── Tremolo ───────────────────────────────────────────────────────────────

    void startTremolo(double now) {
        if (now >= noteEndTime) { ornamentMode = OrnamentMode::None; generateNewNote(now); return; }
        ornamentMode = OrnamentMode::Tremolo;
        stepTremolo(now);
    }

    void stepTremolo(double now) {
        if (now >= noteEndTime) {
            setVelGate(tremoloBaseVel);   // restore before moving on
            ornamentMode = OrnamentMode::None;
            generateNewNote(now);
            return;
        }
        float elapsed  = (float)(now - ornamentStartTime);
        float envPhase = std::clamp(elapsed / tremoloTotalTime, 0.0f, 1.0f);
        float envelope = std::sin(envPhase * 3.14159265358979323846f);               // bell 0→1→0
        float osc      = std::sin(elapsed / tremoloSpeedTime * 2.0f * 3.14159265358979323846f); // ±1
        float swing    = (s.maxVel - s.minVel) * 0.5f;
        float vel      = tremoloBaseVel + osc * s.tremoloDepth * envelope * swing;
        setVelGate(std::clamp(vel, s.minVel, s.maxVel));
        nextNoteTime = now + span(tremoloSpeedTime);
    }

    // ── Main note generation ──────────────────────────────────────────────────

    void generateNewNote(double now) {
        // ── Phrase-level rest (Activity) ─────────────────────────────────────
        if (phraseResting) {
            if (now < phraseRestEndTime) {
                // Still resting: stay silent until rest period ends
                setVelGate(0.0f);
                nextNoteTime = phraseRestEndTime;
                return;
            }
            // Rest period over: roll again — performer may stay silent or return
            phraseResting = false;
            if (rnd(1.0f) >= s.activity) {
                // Still not ready to play: schedule another rest
                float restBeats = random(1.0f, 1.0f + 4.0f * (1.0f - s.activity));
                phraseResting     = true;
                phraseRestEndTime = now + span(beatToTime(restBeats));
                setVelGate(0.0f);
                nextNoteTime = phraseRestEndTime;
                return;
            }
            // Performer re-enters: clear silence streak so next note fires cleanly
            silenceStreak = 0;
        }

        // ── Within-phrase silence (SilenceCh) ────────────────────────────────
        if (shouldBeSilence()) {
            float dur = selectSilenceDuration();
            setVelGate(0.0f);
            silenceStreak++;
            lastDuration = dur;
            nextNoteTime = now + span(beatToTime(dur));
            NoteEvent evt{ -1, dur, 0.0f };
            recentNotes.push_back(evt);
            if (recentNotes.size() > 8) recentNotes.pop_front();
            return;
        }

        silenceStreak = 0;
        int   newIdx = selectNextScaleIndex();
        float dur    = selectDuration(newIdx);
        float vel    = selectVelocity(newIdx);

        updateMomentum(currentScaleIndex, newIdx);
        currentScaleIndex = newIdx;
        currentPitch      = expandedScale[newIdx];

        setPitch(transposedPitch(currentPitch));
        setVelGate(vel);
        lastDuration = dur;
        nextNoteTime = now + span(beatToTime(dur));

        NoteEvent evt{ newIdx, dur, vel };
        recentNotes.push_back(evt);
        if (recentNotes.size() > 8) recentNotes.pop_front();

        // Long note = phrase boundary: Activity decides whether to rest next
        if (dur >= 1.0f) {
            tryCaptureMotif();
            if (!inMotif) tryEnterPhraseRest(now + span(beatToTime(dur)));
        }

        // Ornaments only on plain notes (not inside motif playback)
        if (!inMotif) tryScheduleOrnament(dur, vel, now);
    }

    void playMotifNote(double now) {
        NoteEvent evt = motifBuffer[motifIndex];

        if (evt.scaleIndex >= 0 && s.motifMutation > 0.5f && momentum != 0) {
            int offset = motifRepeat * ((momentum > 0) ? 1 : -1);
            evt.scaleIndex = std::clamp(evt.scaleIndex + offset, 0, (int)expandedScale.size() - 1);
        }

        if (evt.scaleIndex >= 0 && !expandedScale.empty()) {
            // A motif captured under another scale may hold an index past the end of this one.
            currentScaleIndex = std::min(evt.scaleIndex, (int)expandedScale.size() - 1);
            currentPitch      = expandedScale[currentScaleIndex];
            setPitch(transposedPitch(currentPitch));
            setVelGate(evt.velocity);
        } else {
            setVelGate(0.0f);
        }

        lastDuration = evt.duration;
        nextNoteTime = now + span(beatToTime(evt.duration));

        motifIndex++;
        if (motifIndex >= (int)motifBuffer.size()) {
            motifIndex = 0; motifRepeat++;
            if (motifRepeat >= motifRepeatsTotal) {
                inMotif  = false;
                momentum = -momentum;
            }
        }
    }
};

}  // namespace ofxOceanodeJazzWalk
