//
//  modulationLfo.h
//  ofxOceanode
//
//  The Modulation Matrix's LFO: the Box synths' LFO (ofxOceanodeSuperCollider,
//  scModulation and its ModLfoX synth) run on the CPU once per frame, with
//  the same controls and the same maths: a waveform morphed by Round / Skew /
//  Width, Noise, three kinds of Random, Gain, S&H, Pow, BiPow, Steps, Smooth,
//  gate triggering, transport lock, and an Indexer spreading the voices'
//  phases. Pure arithmetic and no ImGui: the node draws its card.
//

#ifndef modulationLfo_h
#define modulationLfo_h

#include "ofMain.h"
#include "baseIndexer.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace modulationLfoMaths {

inline float map(float x, float a, float b, float c, float d){
    const float t = (x - a) / (b - a);
    return c + (d - c) * std::min(std::max(t, 0.0f), 1.0f);
}

inline float customPow(float value, float pow){
    const float k1 = 2.0f * pow * 0.99999f;
    const float k2 = k1 / ((-pow * 0.999999f) + 1.0f);
    const float k3 = k2 * std::abs(value) + 1.0f;
    return value * (k2 + 1.0f) / std::max(k3, 1.0e-6f);
}

inline float reflectUnit(float v){ return v + ((v < 0.0f) * (0.0f - v)) + ((v > 1.0f) * (1.0f - v)); }

inline float biPow(float value, float b){ return reflectUnit((customPow(value * 2.0f - 1.0f, b) + 1.0f) * 0.5f); }

// That many levels, both ends included; a fractional count blends neighbours.
inline float quantize(float value, float steps){
    const float q = std::min(std::max(steps, 1.0f), 32.0f), low = std::floor(q), mix = q - low;
    const auto levels = [value](float count){
        return count < 2.0f ? value : std::min(std::floor(value * count), count - 1.0f) / (count - 1.0f);
    };
    return levels(low) * (1.0f - mix) + levels(std::min(32.0f, low + 1.0f)) * mix;
}

// The Classic waveform: triangle .. cosine .. square by Round, leaning by
// Skew, narrowed or held by Width.
inline float morph(float ph, float roundness, float skew, float pulseWidth, bool pulseCentered){
    float lin = std::fmod(ph, 1.0f);
    if(lin < 0.0f) lin += 1.0f;
    pulseWidth = std::min(std::max(pulseWidth, 0.001f), 1.0f);
    if(pulseWidth < 0.5f){
        if(pulseCentered) lin = map(lin, 0.5f - pulseWidth, 0.5f + pulseWidth, 0.0f, 1.0f);
        else lin = map(lin, 0.0f, std::max(pulseWidth * 2.0f, 1.0e-7f), 0.0f, 1.0f);
        if(skew < 0.0f && lin >= 1.0f - 1.0e-6f) lin = 0.0f;
    }else if(pulseWidth >= 1.0f - 1.0e-6f){
        lin = map(skew, -1.0f, 1.0f, 1.0f, 0.0f);
    }else{
        const float mid = map(skew, -1.0f, 1.0f, 1.0f, 0.0f);
        if(lin < mid) lin = map(lin, 0.0f, std::max(map(1.0f - pulseWidth, 0.0f, 0.5f, 0.0f, mid), 1.0e-7f), 0.0f, mid);
        else lin = map(lin, std::min(map(pulseWidth, 0.5f, 1.0f, mid, 1.0f), 1.0f - 1.0e-7f), 1.0f, mid, 1.0f);
    }
    const float threshold = std::min(std::max(0.5f - skew * 0.5f, 0.0f), 1.0f);
    lin = lin < threshold ? map(lin, 0.0f, std::max(threshold, 1.0e-7f), 0.0f, 0.5f)
                          : map(lin, std::min(threshold, 1.0f - 1.0e-7f), 1.0f, 0.5f, 1.0f);
    const float w = lin * 6.283185307179586f;
    const float tri = std::max(0.0f, 1.0f - std::abs(2.0f * lin - 1.0f));
    const float cosRaw = std::cos(w + 3.141592653589793f);
    const float cosMapped = map(cosRaw, -1.0f, 1.0f, 0.0f, 1.0f);
    float v;
    if(roundness >= 1.0f) v = (lin >= 0.25f && lin < 0.75f) ? 1.0f : 0.0f;
    else if(roundness >= 0.5f) v = map(customPow(cosRaw, (roundness - 0.5f) * 2.0f), -1.0f, 1.0f, 0.0f, 1.0f);
    else v = tri + (cosMapped - tri) * roundness * 2.0f;
    return std::min(std::max(v, 0.0f), 1.0f);
}

inline float morphCentered(float ph, float round, float skew, float pw, float centered){
    return morph(ph, round, skew, pw, false) * (1.0f - centered) + morph(ph, round, skew, pw, true) * centered;
}

inline float fraction(float x){ return x - std::floor(x); }

// Smooth 2D value noise: x moves it, y is each voice's own lane.
inline float noise2(float x, float y, float salt){
    x += 0.371f - y * 0.754877666f;
    y += 0.619f;
    const auto value = [salt](float cx, float cy){
        const float a = std::fmod(cx, 4096.0f), b = std::fmod(cy, 4096.0f);
        return fraction(std::sin((a < 0 ? a + 4096.0f : a) * 12.9898f + (b < 0 ? b + 4096.0f : b) * 78.233f + salt) * 43758.5453f);
    };
    const float ix = std::floor(x), iy = std::floor(y), fx = x - ix, fy = y - iy;
    const float u = fx * fx * fx * (fx * (fx * 6 - 15) + 10), v = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    const float n00 = value(ix, iy), n10 = value(ix + 1, iy);
    const float n01 = value(ix, iy + 1), n11 = value(ix + 1, iy + 1);
    const float a = n00 + (n10 - n00) * u, b = n01 + (n11 - n01) * u;
    return std::min(std::max(a + (b - a) * v, 0.0f), 1.0f);
}

// The curve through four values a cycle apart, at f of the way from v1 to v2.
inline float cubic(float v0, float v1, float v2, float v3, float f){
    return std::min(std::max(v1 + 0.5f * f * ((v2 - v0) + f * ((2 * v0 - 5 * v1 + 4 * v2 - v3) + f * (3 * (v1 - v2) + v3 - v0))), 0.0f), 1.0f);
}

inline float freshSalt(){
    return 1.0f + float(std::random_device{}() >> 8) * (8191.0f / 16777216.0f);
}

} // namespace modulationLfoMaths

struct modulationLfo {
    static constexpr int MaxVoices = 256;
    enum { TriggerFree = 0, TriggerRestart, TriggerOneShot };
    enum { RandomOff = 0, RandomStepped, RandomSmooth, RandomJumps };

    // What the transport gives it each frame.
    struct Clock {
        double dt = 0.0;            // seconds since the last frame
        float bpm = 120.0f;
        double beat = 0.0;          // the transport's position
        double runningBeat = 0.0;   // the same without loop wraps: it only goes forward
        bool playing = false;
        bool restarted = false;     // playback started, or jumped, this frame
    };

    // ---- Timing ----
    bool sync = true;               // Beats (on) or Hz (off)
    bool transport = false;         // with Sync: locked to the transport's beats
    float beats = 4.0f;             // 0.125..512
    float hz = 1.0f;                // 0..50
    float detune = 0.0f;            // 0..8 Hz, a random share of it per voice
    float wander = 0.0f;            // 0..16 Hz of slow random drift per voice
    float wanderRate = 0.5f;        // 0.0001..4 Hz
    float phase = 0.0f;             // 0..1
    int trigger = TriggerFree;
    float restartBeats = 0.0f;      // 0..512; 0: no periodic restart
    float phasePower = 1.0f;        // 0.125..8
    // ---- Shape ----
    bool noise = false;
    int randomType = RandomOff;
    bool randomSame = false;        // every voice the same random values
    float randomSmooth = 0.0f;      // 0..10 s
    float noiseScale = 1.0f;        // 0..10
    float round = 0.5f;             // 0..1
    float skew = 0.0f;              // -1..1
    float width = 0.5f;             // 0..1
    bool centered = true;
    float gain = 1.0f;              // 1..16
    float pow = 0.0f;               // -1..1
    float biPow = 0.0f;             // -1..1
    int seed = 0;                   // 0: a fresh sequence
    bool randomRepeat = false;      // transport: the same sequence every loop
    float sampleHold = 0.0f;        // 0..32 steps per beat (Sync) or second
    float sampleHoldGlide = 0.0f;   // 0..10 s
    int steps = 0;                  // 0..32
    // ---- Output ----
    float smooth = 0.0f;            // 0..4 s
    // ---- Voices (an Indexer) ----
    float numWaves = 1.0f;
    float invert = 0.0f;
    int symmetry = 0;
    float shuffle = 0.0f;
    float random = 0.0f;
    float offset = 0.0f;
    int quantize = MaxVoices;       // MaxVoices: every voice its own step
    float combination = 0.0f;
    int modulo = MaxVoices;         // MaxVoices: no wrap
    bool normalize = false;
    bool damp = false;
    bool dampInvert = false;
    float dampCurve = 0.0f;         // -1..1

    // ---- what it produces ----
    std::vector<float> value;       // one per voice, 0..1
    std::vector<float> cyclePhase;  // where each voice is in its cycle, 0..1
    std::vector<float> phases;      // each voice's phase offset (the Indexer's)

    modulationLfo(){
        indexer.indexShuffle_Param = 0.0f;
        indexer.indexRand_Param = 0.0f;
        indexer.wrapShuffle_Param = false;
        indexer.discrete_Param = false;
    }

    bool isRandom() const { return randomType != RandomOff; }
    bool isNoise() const { return !isRandom() && noise; }
    bool followsTransport() const { return transport && sync; }

    // The seed in the range the noise and the random hashes take.
    float noiseSeed() const {
        if(seed == 0) return freshSeed;
        std::uint32_t x = std::uint32_t(seed);
        x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
        return 1.0f + float(x & 0x7fffffU) * (8191.0f / 8388607.0f);
    }

    // Restarts it (the node's phase reset).
    void reset(){ pendingReset = true; if(seed == 0) freshSeed = modulationLfoMaths::freshSalt(); }

    // One frame. gate: the node's Gate, any width.
    void update(int voices, const Clock& clock, const std::vector<float>& gate){
        using namespace modulationLfoMaths;
        const int nv = std::min(std::max(voices, 1), int(MaxVoices));
        bool first = false;
        if(int(value.size()) != nv){
            value.assign(nv, 0.0f); cyclePhase.assign(nv, 0.0f);
            sweep.assign(nv, 0.0); elapsed.assign(nv, 0.0); origin.assign(nv, 0.0); cycleMax.assign(nv, 0.0);
            holdClock.assign(nv, 0.0); holdStep.assign(nv, 0.0);
            detuneShare.assign(nv, 0.0f); stepped.assign(nv, 0.0f); held.assign(nv, 0.0f); heldGlide.assign(nv, 0.0f);
            smoothed.assign(nv, 0.0f); gateWas.assign(nv, 0);
            first = true;
        }
        updatePhases(nv);
        const bool linked = followsTransport();
        if(clock.restarted && clock.playing && linked && seed == 0) freshSeed = freshSalt();
        const float bps = std::max(1.0f, clock.bpm) / 60.0f;
        const double cyclesPerBeat = 1.0 / std::max(0.0001f, beats);
        const double frequency = sync ? bps * cyclesPerBeat : hz;
        const double restartSeconds = restartBeats * 60.0 / std::max(1.0f, clock.bpm);
        const float sourceSeed = noiseSeed();
        const float randomSalt = sourceSeed * 7.13f;
        const bool repeats = randomRepeat || seed > 0;
        const bool manual = pendingReset;
        pendingReset = false;
        wanderTime += clock.dt;
        const float dt = float(clock.dt);
        for(int v = 0; v < nv; ++v){
            const bool open = !gate.empty() && gate[std::min(size_t(v), gate.size() - 1)] > 0.0f;
            const bool rise = open && !gateWas[v] && trigger != TriggerFree;
            gateWas[v] = open ? 1 : 0;
            // every Restart beats since the gate, while it is open
            if(rise || manual) elapsed[v] = 0.0;
            const double before = restartSeconds > 0.0 ? std::floor(elapsed[v] / std::max(restartSeconds, 0.001)) : 0.0;
            elapsed[v] += (linked ? (clock.playing ? clock.dt : 0.0) : clock.dt);
            const bool periodic = restartSeconds > 0.0 && trigger != TriggerFree && open &&
                                  std::floor(elapsed[v] / std::max(restartSeconds, 0.001)) > before;
            const bool restart = manual || rise || periodic || first;
            // its own clock: Rate + a random share of Detune + the slow Wander
            if(restart){
                sweep[v] = 0.0;
                detuneShare[v] = ofRandom(1.0f);
            }else{
                const float drift = wander > 0.0f ? wander * (noise2(float(wanderTime) * wanderRate, v * 3.17f, 91.7f) * 2.0f - 1.0f) : 0.0f;
                sweep[v] += clock.dt * (frequency + detuneShare[v] * detune + drift);
            }
            // the transport's clock: beats x cycles per beat, from the gate when triggered
            const double absolute = clock.beat * cyclesPerBeat;
            if(restart || (clock.restarted && clock.playing)) origin[v] = std::ceil(absolute);
            const double locked = trigger != TriggerFree ? std::max(0.0, absolute - origin[v]) : absolute;
            const double position = linked ? locked : sweep[v];
            double randomPosition = (linked && trigger == TriggerFree && !repeats) ? clock.runningBeat * cyclesPerBeat : position;
            if(trigger == TriggerOneShot) randomPosition = std::min(std::max(randomPosition, 0.0), 0.999999);
            const double offsetNow = v < int(phases.size()) ? phases[v] : 0.0;
            const double randomOffset = (isRandom() && randomSame && v < int(travel.size())) ? travel[v] : offsetNow;

            // Random: a new value each cycle, at the voice's own phase
            const double rpos = randomPosition + phase + randomOffset;
            double rcycle = std::floor(rpos);
            if(linked){
                if(restart || clock.restarted) cycleMax[v] = rcycle;
                else cycleMax[v] = std::max(cycleMax[v], rcycle);
                rcycle = cycleMax[v];
            }
            const float rfrac = float(std::min(std::max(rpos - rcycle, 0.0), 1.0));
            const auto hash = [&](double cycle){
                const float salt = float(std::fmod(std::fmod(cycle, 8192.0) + 8192.0, 8192.0)) * 12.9898f + randomSalt;
                return fraction(std::sin(randomSame ? salt : salt + float(v) * 3.7193f) * 43758.5453f);
            };
            const float v3 = hash(rcycle), v2 = hash(rcycle - 1), v1 = hash(rcycle - 2), v0 = hash(rcycle - 3);
            const float glide = randomSmooth > 0.0f ? std::exp(-dt / std::max(randomSmooth, 1.0e-4f)) : 0.0f;
            stepped[v] = first ? v3 : (1.0f - glide) * v3 + glide * stepped[v];
            const float curved = cubic(v0, v1, v2, v3, rfrac);

            // Classic: the waveform at the voice's phase
            const double raw = position + phase + offsetNow;
            float ph = trigger == TriggerOneShot ? float(std::min(std::max(raw, 0.0), 0.999999)) : float(raw - std::floor(raw));
            cyclePhase[v] = ph;
            ph = std::pow(ph, std::max(phasePower, 0.001f));

            float shape;
            if(randomType == RandomStepped) shape = stepped[v];
            else if(randomType == RandomSmooth) shape = curved;
            else if(randomType == RandomJumps) shape = fraction(stepped[v] + curved - 1.0f);
            else if(noise) shape = noise2(float(randomPosition) + phase, float(v) * noiseScale, sourceSeed);
            else shape = morphCentered(ph, round, skew, width, centered ? 1.0f : 0.0f);

            // Gain: stretched around the middle, clipped (before S&H, Pow, BiPow)
            shape = std::min(std::max((shape - 0.5f) * gain + 0.5f, 0.0f), 1.0f);

            // Sample & hold, with its glide
            if(sampleHold > 0.0f){
                bool sample = first;
                if(linked){
                    const double step = std::floor(clock.beat * sampleHold);
                    if(step != holdStep[v] || clock.restarted) sample = true;
                    holdStep[v] = step;
                }else{
                    holdClock[v] += clock.dt * (sync ? sampleHold * bps : sampleHold);
                    if(holdClock[v] >= 1.0){ holdClock[v] -= std::floor(holdClock[v]); sample = true; }
                }
                if(sample) held[v] = shape;
                if(sampleHoldGlide > 0.0f && !first) heldGlide[v] += (held[v] - heldGlide[v]) * (1.0f - std::exp(-6.9078f * dt / sampleHoldGlide));
                else heldGlide[v] = held[v];
                shape = heldGlide[v];
            }

            float out = std::abs(pow) > 1.0e-4f ? reflectUnit(customPow(shape, pow)) : shape;
            if(std::abs(biPow) > 1.0e-4f) out = modulationLfoMaths::biPow(out, biPow);
            out = modulationLfoMaths::quantize(out, float(steps));
            if(!std::isfinite(out)) out = 0.0f;

            // Smooth: a one-pole low-pass of that time
            if(smooth > 0.0f && !first){
                const float pole = std::exp(-6.2831853f * dt / std::max(smooth, 1.0e-4f));
                smoothed[v] = (1.0f - pole) * out + pole * smoothed[v];
                out = smoothed[v];
            }else smoothed[v] = out;

            out *= dampGain(v, nv);
            // a triggered LFO is silent while its gate is closed
            if(trigger != TriggerFree && !open) out = 0.0f;
            value[v] = out;
        }
    }

    // One cycle of the shape for the card's picture (Random: two cycles), 0..1.
    float preview(float ph) const {
        using namespace modulationLfoMaths;
        float v;
        if(isRandom()){
            const float seedNow = noiseSeed();
            const auto at = [seedNow](int cycle){ return fraction(std::sin(cycle * 12.9898f + seedNow * 7.13f) * 43758.5453f); };
            const float pos = ph * 2.0f;
            const int c = int(std::floor(pos));
            const float f = pos - c;
            float held = at(c);
            if(randomSmooth > 0.0f) held = at(c - 1) + (held - at(c - 1)) * (1.0f - std::exp(-f * 0.5f / std::max(1.0e-3f, randomSmooth)));
            const float curve = cubic(at(c - 2), at(c - 1), at(c), at(c + 1), f);
            v = randomType == RandomStepped ? held : randomType == RandomSmooth ? curve : fraction(held + curve - 1.0f);
        }else if(noise){
            v = noise2(ph * 3.0f, 0.0f, noiseSeed());
        }else{
            v = morphCentered(std::pow(std::min(ph, 0.999999f), phasePower), round, skew, width, centered ? 1.0f : 0.0f);
        }
        v = std::min(std::max((v - 0.5f) * gain + 0.5f, 0.0f), 1.0f);
        if(std::abs(pow) > 1.0e-4f) v = reflectUnit(customPow(v, pow));
        if(std::abs(biPow) > 1.0e-4f) v = modulationLfoMaths::biPow(v, biPow);
        return modulationLfoMaths::quantize(v, float(steps));
    }

    // ---- saving ----
    void save(ofJson& j) const {
        j["sync"] = sync; j["transport"] = transport; j["beats"] = beats; j["hz"] = hz; j["detune"] = detune;
        j["wander"] = wander; j["wanderRate"] = wanderRate; j["phase"] = phase; j["trigger"] = trigger;
        j["restartBeats"] = restartBeats; j["phasePower"] = phasePower;
        j["noise"] = noise; j["randomType"] = randomType; j["randomSame"] = randomSame; j["randomSmooth"] = randomSmooth;
        j["noiseScale"] = noiseScale; j["round"] = round; j["skew"] = skew; j["width"] = width; j["centered"] = centered;
        j["gain"] = gain; j["pow"] = pow; j["biPow"] = biPow; j["seed"] = seed; j["randomRepeat"] = randomRepeat;
        j["sampleHold"] = sampleHold; j["sampleHoldGlide"] = sampleHoldGlide; j["steps"] = steps; j["smooth"] = smooth;
        j["numWaves"] = numWaves; j["invert"] = invert; j["symmetry"] = symmetry; j["shuffle"] = shuffle;
        j["random"] = random; j["offset"] = offset; j["quantize"] = quantize; j["combination"] = combination;
        j["modulo"] = modulo; j["normalize"] = normalize; j["damp"] = damp; j["dampInvert"] = dampInvert;
        j["dampCurve"] = dampCurve;
    }

    void load(const ofJson& j){
        get(j, "sync", sync); get(j, "transport", transport); get(j, "beats", beats); get(j, "hz", hz); get(j, "detune", detune);
        get(j, "wander", wander); get(j, "wanderRate", wanderRate); get(j, "phase", phase); get(j, "trigger", trigger);
        get(j, "restartBeats", restartBeats); get(j, "phasePower", phasePower);
        get(j, "noise", noise); get(j, "randomType", randomType); get(j, "randomSame", randomSame); get(j, "randomSmooth", randomSmooth);
        get(j, "noiseScale", noiseScale); get(j, "round", round); get(j, "skew", skew); get(j, "width", width); get(j, "centered", centered);
        get(j, "gain", gain); get(j, "pow", pow); get(j, "biPow", biPow); get(j, "seed", seed); get(j, "randomRepeat", randomRepeat);
        get(j, "sampleHold", sampleHold); get(j, "sampleHoldGlide", sampleHoldGlide); get(j, "steps", steps); get(j, "smooth", smooth);
        get(j, "numWaves", numWaves); get(j, "invert", invert); get(j, "symmetry", symmetry); get(j, "shuffle", shuffle);
        get(j, "random", random); get(j, "offset", offset); get(j, "quantize", quantize); get(j, "combination", combination);
        get(j, "modulo", modulo); get(j, "normalize", normalize); get(j, "damp", damp); get(j, "dampInvert", dampInvert);
        get(j, "dampCurve", dampCurve);
        trigger = std::min(std::max(trigger, 0), 2);
        randomType = std::min(std::max(randomType, 0), 3);
        phaseKeyValid = false;
        if(seed == 0) freshSeed = modulationLfoMaths::freshSalt();
    }

private:
    template<typename T>
    static void get(const ofJson& j, const char* key, T& out){
        if(!j.is_object() || !j.contains(key)) return;
        try{ out = j[key].get<T>(); }catch(...){}
    }

    // Damp: a fixed gain across the voices, 1 at the first, bent by its curve.
    float dampGain(int v, int count) const {
        if(!damp) return 1.0f;
        const float k = 0.999f * std::min(std::max(dampCurve, -1.0f), 1.0f), a = 2.0f * k / (1.0f - k);
        const float d = 1.0f - float(v) / float(count);
        const float bent = d * (1.0f + a) / std::max(1.0e-6f, 1.0f + a * std::abs(d));
        return dampInvert ? 1.0f - bent : bent;
    }

    // Each voice's phase offset: the Indexer over the voices, recomputed only
    // when one of its inputs moved.
    void updatePhases(int nv){
        const bool resized = int(indexer.getIndexs().size()) != nv;
        if(resized) indexer.indexCountChanged(nv);
        indexer.numWaves_Param = numWaves;
        indexer.normalize_Param = normalize;
        indexer.indexInvert_Param = invert;
        indexer.symmetry_Param = std::min(std::max(symmetry, 0), nv / 2);
        indexer.indexOffset_Param = offset;
        indexer.indexQuant_Param = quantize >= MaxVoices ? nv : std::min(std::max(quantize, 1), nv);
        indexer.combination_Param = combination;
        indexer.modulo_Param = modulo >= MaxVoices ? nv : std::min(std::max(modulo, 1), nv);
        indexer.wrapShuffle_Param = false;
        indexer.discrete_Param = false;
        if(indexer.indexShuffle_Param != shuffle){ indexer.indexShuffle_Param = shuffle; indexer.indexShuffleChanged(shuffle); }
        if(indexer.indexRand_Param != random){ indexer.indexRand_Param = random; indexer.indexRandChanged(random); }
        const std::vector<float> key{float(nv), indexer.numWaves_Param, indexer.normalize_Param ? 1.0f : 0.0f, indexer.indexInvert_Param,
            float(indexer.symmetry_Param), indexer.indexOffset_Param, float(indexer.indexQuant_Param), indexer.combination_Param,
            float(indexer.modulo_Param), indexer.indexShuffle_Param, indexer.indexRand_Param};
        if(!resized && phaseKeyValid && key == phaseKey) return;
        phaseKey = key; phaseKeyValid = true;
        indexer.recomputeIndexs();
        phases = indexer.getIndexs();
        phases.resize(nv, phases.empty() ? 0.0f : phases.back());
        // The same offsets unwrapped: a Random "Same voices" LFO reads one
        // series at each voice's offset, so several waves must travel on
        // across the voices instead of repeating. The Indexer is linear in
        // its wave count: run it with fewer waves (no wrap) and scale back.
        baseIndexer unwrapped = indexer;
        const float k = std::ceil(std::max(1.0f, indexer.numWaves_Param * float(indexer.symmetry_Param + 1)
                                           * float(nv) / float(std::max(1, indexer.indexQuant_Param)))) + 1.0f;
        unwrapped.numWaves_Param = indexer.numWaves_Param / k;
        unwrapped.recomputeIndexs();
        travel = unwrapped.getIndexs();
        travel.resize(nv, travel.empty() ? 0.0f : travel.back());
        for(auto& x : travel) x *= k;
    }

    baseIndexer indexer{1};
    std::vector<float> travel, phaseKey;
    bool phaseKeyValid = false;
    std::vector<double> sweep, elapsed, origin, cycleMax, holdClock, holdStep;
    std::vector<float> detuneShare, stepped, held, heldGlide, smoothed;
    std::vector<char> gateWas;
    double wanderTime = 0.0;
    float freshSeed = modulationLfoMaths::freshSalt();
    bool pendingReset = false;
};

// The Box synths' Ramp source (scRamp and the ModRamp synth) on the CPU: a
// trajectory From -> To over Time, started by the Gate or free running, that
// holds, loops or carries on at its end rate. "Integrate rate" reads From and
// To as rates and integrates them (acceleration, tape braking, scan ramps).
namespace modulationRampMaths {
inline double shape(double t, double curve){
    return std::abs(curve) < 0.01 ? t : std::expm1(curve * t) / std::expm1(curve);
}
inline double integral(double t, double curve){
    return std::abs(curve) < 0.01 ? t * t * 0.5 : (std::expm1(curve * t) / curve - t) / std::expm1(curve);
}
inline double tension(double p){
    p = std::min(std::max(p, -0.9999), 0.9999);
    return 2 * p * 0.99999 / (1 - p * 0.999999);
}
// The LFO's Pow / BiPow easing, on time: the ends stay where they are.
inline double ease(double t, double pow, double bipow){
    const auto bend = [](double x, double p){ const double k = tension(p); return x * (k + 1) / (k * std::abs(x) + 1); };
    t = bend(t, pow);
    return std::min(std::max((bend(2 * t - 1, bipow) + 1) * 0.5, 0.0), 1.0);
}
inline double tail(double from, double to, double curve, bool rate, double pow, double bipow){
    const double slope = rate ? to : (to - from) * (std::abs(curve) < 0.01 ? 1 : curve * std::exp(curve) / std::expm1(curve));
    return slope / ((tension(pow) + 1) * (tension(bipow) + 1));
}
// end: 0 hold, 1 loop, 2 continue at the end rate. bounds: 0 none, 1 clamp, 2 wrap.
inline double value(double phase, double from, double to, double curve, double offset, bool rate, int end, int bounds,
                    double pow, double bipow){
    double u = std::max(0.0, phase);
    if(end == 1) u -= std::floor(u);
    const double t = ease(std::min(1.0, u), pow, bipow);
    double v = offset + (rate ? from * t + (to - from) * integral(t, curve) : from + (to - from) * shape(t, curve));
    if(end == 2) v += std::max(0.0, u - 1) * tail(from, to, curve, rate, pow, bipow);
    if(bounds == 1) v = std::min(std::max(v, 0.0), 1.0);
    if(bounds == 2) v -= std::floor(v);
    return v;
}
} // namespace modulationRampMaths

struct modulationRamp {
    enum { EndHold = 0, EndLoop, EndContinue };
    enum { BoundsNone = 0, BoundsClamp, BoundsWrap };

    bool enabled = true;
    bool sync = true;               // Time in beats (on) or seconds (off)
    float duration = 1.0f;          // 0.01..512
    bool integrate = false;         // From / To are rates
    float from = 0.0f;              // -8..8
    float to = 1.0f;                // -8..8
    float pow = 0.0f;               // -1..1
    float biPow = 0.0f;             // -1..1
    float curve = 0.0f;             // -8..8
    float offset = 0.0f;            // -32..32
    int ending = EndHold;
    int bounds = BoundsNone;
    bool gated = true;              // starts at the Gate (off: free running)
    float restartBeats = 0.0f;      // 0..512; 0: no periodic restart
    bool transport = false;         // with Beats: locked to the transport

    std::vector<float> value;       // one per voice; not limited to 0..1 unless bounded

    void reset(){ pendingReset = true; }

    float at(float phase) const {
        return float(modulationRampMaths::value(phase, from, to, curve, offset, integrate, ending, bounds, pow, biPow));
    }

    void update(int voices, const modulationLfo::Clock& clock, const std::vector<float>& gate){
        const int nv = std::min(std::max(voices, 1), int(modulationLfo::MaxVoices));
        bool first = false;
        if(int(value.size()) != nv){
            value.assign(nv, 0.0f);
            sweep.assign(nv, 0.0); elapsed.assign(nv, 0.0); origin.assign(nv, 0.0);
            gateWas.assign(nv, 0);
            first = true;
        }
        const bool linked = transport && sync;
        const float bps = std::max(1.0f, clock.bpm) / 60.0f;
        const double cyclesPerBeat = 1.0 / std::max(0.01f, duration);
        const double frequency = (sync ? bps : 1.0f) / std::max(0.01f, duration);
        const double restartSeconds = restartBeats * 60.0 / std::max(1.0f, clock.bpm);
        const bool manual = pendingReset;
        pendingReset = false;
        for(int v = 0; v < nv; ++v){
            const bool open = !gate.empty() && gate[std::min(size_t(v), gate.size() - 1)] > 0.0f;
            const bool rise = open && !gateWas[v] && gated;
            gateWas[v] = open ? 1 : 0;
            const bool restart = manual || rise || first;
            if(restart) elapsed[v] = 0.0;
            const double before = restartSeconds > 0.0 ? std::floor(elapsed[v] / std::max(restartSeconds, 0.001)) : 0.0;
            elapsed[v] += (linked ? (clock.playing ? clock.dt : 0.0) : clock.dt);
            const bool periodic = restartSeconds > 0.0 && gated && open &&
                                  std::floor(elapsed[v] / std::max(restartSeconds, 0.001)) > before;
            if(restart || periodic) sweep[v] = 0.0;
            else sweep[v] += clock.dt * frequency;
            const double absolute = clock.beat * cyclesPerBeat;
            if(restart || periodic || (clock.restarted && clock.playing)) origin[v] = std::ceil(absolute);
            // a gated one, or one that does not loop, counts from its start
            const double locked = (gated || ending != EndLoop) ? std::max(0.0, absolute - origin[v]) : absolute;
            float out = at(float(linked ? locked : sweep[v]));
            if(!std::isfinite(out)) out = 0.0f;
            if((gated && !open) || !enabled) out = 0.0f;
            value[v] = out;
        }
    }

    void save(ofJson& j) const {
        j["enabled"] = enabled; j["sync"] = sync; j["duration"] = duration; j["integrate"] = integrate;
        j["from"] = from; j["to"] = to; j["pow"] = pow; j["biPow"] = biPow; j["curve"] = curve; j["offset"] = offset;
        j["ending"] = ending; j["bounds"] = bounds; j["gated"] = gated; j["restartBeats"] = restartBeats;
        j["transport"] = transport;
    }

    void load(const ofJson& j){
        get(j, "enabled", enabled); get(j, "sync", sync); get(j, "duration", duration); get(j, "integrate", integrate);
        get(j, "from", from); get(j, "to", to); get(j, "pow", pow); get(j, "biPow", biPow); get(j, "curve", curve);
        get(j, "offset", offset); get(j, "ending", ending); get(j, "bounds", bounds); get(j, "gated", gated);
        get(j, "restartBeats", restartBeats); get(j, "transport", transport);
        ending = std::min(std::max(ending, 0), 2);
        bounds = std::min(std::max(bounds, 0), 2);
    }

private:
    template<typename T>
    static void get(const ofJson& j, const char* key, T& out){
        if(!j.is_object() || !j.contains(key)) return;
        try{ out = j[key].get<T>(); }catch(...){}
    }

    std::vector<double> sweep, elapsed, origin;
    std::vector<char> gateWas;
    bool pendingReset = false;
};

#endif /* modulationLfo_h */
