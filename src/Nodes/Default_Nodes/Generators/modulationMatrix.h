//
//  modulationMatrix.h
//  ofxOceanode
//
//  Modulation Matrix: LFOs, envelopes, velocity, random, external inputs and
//  voice spread routed onto any numeric parameter of the patch, each route
//  with a signed amount (docs/modulation-matrix.md). Sources are computed on
//  the CPU once per frame; the parameters keep their own value as the base
//  (ofxOceanodeModulation.h).
//
//  Header-only: it is compiled with the other default nodes and adds no file
//  to a host project.
//

#ifndef modulationMatrix_h
#define modulationMatrix_h

#include "ofxOceanodeNodeModel.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeModulation.h"
#include "modulationLfo.h"
#include "ofxOceanodeShared.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

class modulationMatrix : public ofxOceanodeNodeModel, public ofxOceanodeModulationHost {
public:
    enum SourceType { SourceLfo = 0, SourceEnvelope, SourceVelocity, SourceRandom, SourceExternal, SourceVoice, SourceRamp, SourceTypeCount };
    static constexpr int MaxExternal = 4;
    static constexpr int MaxVoices = 256;

    modulationMatrix() : ofxOceanodeNodeModel("Modulation Matrix") {}

    ~modulationMatrix(){
        ofxOceanodeModulation::removeHost(this);
        // Teardown: the parameters go back to their base without running
        // listeners, which may belong to nodes already being destroyed.
        for(auto& destination : destinations) ofxOceanodeModulation::release(destination.target, this, false);
    }

    void setup() override {
        color = ofColor(255, 190, 60);
        description = "Modulates any numeric parameter of the patch. Show opens the editor: add LFOs, envelopes, "
                      "Velocity, Random, External and Voice sources, then set how much each one moves each "
                      "parameter in the Routing grid. Right-click a parameter in the patch and choose Modulate "
                      "with to add it. A modulated parameter keeps its own value as the base; the modulation is "
                      "added on top. Gate drives the envelopes, Velocity and Random (its level is the velocity). "
                      "Every source has its own Voices, and every routed parameter can take its own number of "
                      "them. Ext 1-4 take any -1..1 signal as a source.";
        addParameter(gate.set("Gate", {0.0f}, {0.0f}, {1.0f}));
        for(int i = 0; i < MaxExternal; ++i)
            addParameter(external[i].set("Ext " + ofToString(i + 1), {0.0f}, {-1.0f}, {1.0f}));
        addParameter(showWindow.set("Show", false));
        addTimeSourceParameter();
        runSalt = std::uint32_t(ofRandom(1.0f, 1000000.0f));
        ofxOceanodeModulation::addHost(this);
    }

    // It works through its routes, not through cables: never an unused node.
    bool isSink() const override { return true; }

    std::string getWindowTitle() override {
        const std::string prefix = (canvasID.empty() || canvasID == "Canvas") ? std::string() : canvasID + "/";
        return prefix + "Modulation Matrix " + ofToString(getNumIdentifier());
    }
    ofParameter<bool>* getWindowToggle() override { return &showWindow; }

    void resetPhase() override {
        for(auto& source : sources){ source->lfo.reset(); source->ramp.reset(); }
    }

    void presetHasLoaded() override {
        for(auto& destination : destinations) destination.retryFrame = 0;
    }

    // ---- persistence ----

    void presetSave(ofJson& json) override { json["modulation"] = saveState(); }

    // Output pins must exist before the patch's cables are restored.
    void loadBeforeConnections(ofJson& json) override {
        loadState(json);
        stateFromBeforeConnections = json.contains("modulation") ? json["modulation"] : ofJson();
        loadedBeforeConnections = true;
    }

    void presetRecallAfterSettingParameters(ofJson& json) override {
        const ofJson state = json.contains("modulation") ? json["modulation"] : ofJson();
        const bool already = loadedBeforeConnections && state == stateFromBeforeConnections;
        loadedBeforeConnections = false;
        if(!already) loadState(json);
    }

    // ---- per frame ----

    void update(ofEventArgs&) override {
        const auto frameTime = getFrameGlobalTimeState();
        const double dt = std::min(0.25, std::max(0.0, frameTime.current.time - frameTime.previous.time));
        const auto transport = getFrameTransportState();
        const float bpm = transport.current.bpm > 0.0f ? transport.current.bpm : 120.0f;
        if(transport.current.isPlaying &&
           (!transport.previous.isPlaying || transport.current.generation != transport.previous.generation)) ++playCount;

        modulationLfo::Clock clock;
        clock.dt = dt;
        clock.bpm = bpm;
        clock.beat = transport.current.beatPosition;
        // Without loop wraps: every pass of a loop carries on from the last.
        clock.runningBeat = transport.current.beatPosition + (transport.current.loopActive()
            ? double(transport.current.loopCount) * (transport.current.loopEndBeat - transport.current.loopStartBeat) : 0.0);
        clock.playing = transport.current.isPlaying;
        clock.restarted = transport.current.isPlaying &&
            (!transport.previous.isPlaying || transport.current.generation != transport.previous.generation);
        for(auto& source : sources) updateSource(*source, voicesOf(*source), clock);

        const std::uint64_t frame = ofGetFrameNum();
        for(auto& destination : destinations){
            if(destination.target && !destination.target->alive()){
                ofxOceanodeModulation::release(destination.target, this, false);
                destination.target.reset();
            }
            if(!destination.target){
                if(frame < destination.retryFrame) continue;
                destination.retryFrame = frame + 20;
                resolve(destination);
                if(!destination.target) continue;
            }
            float low = 0.0f, high = 0.0f;
            const bool bounded = destination.target->getBounds(low, high);
            const float span = destination.range > 0.0f ? destination.range : (bounded ? high - low : 1.0f);
            // How many values this parameter receives: its own setting, or
            // as many as the widest source routed to it. A source with fewer
            // voices repeats across them.
            int count = destination.voices;
            if(count <= 0){
                count = 1;
                for(const auto& route : destination.routes){
                    if(std::abs(route.amount) < 1e-4f) continue;
                    if(const Source* source = findSource(route.source)) count = std::max(count, int(source->value.size()));
                }
            }
            count = std::min(count, int(MaxVoices));
            offsets.assign(count, 0.0f);
            float reachLow = 0.0f, reachHigh = 0.0f;
            for(const auto& route : destination.routes){
                if(std::abs(route.amount) < 1e-4f) continue;
                const Source* source = findSource(route.source);
                if(source == nullptr || source->value.empty()) continue;
                const float depth = route.amount * span;
                const int voicesOfSource = int(source->value.size());
                for(int v = 0; v < count; ++v) offsets[v] += depth * factor(*source, v % voicesOfSource, route.bipolar);
                if(source->type == SourceExternal){
                    reachLow -= std::abs(depth); reachHigh += std::abs(depth);
                }else if(source->type == SourceVoice || route.bipolar){
                    reachLow -= std::abs(depth) * 0.5f; reachHigh += std::abs(depth) * 0.5f;
                }else{
                    reachLow += std::min(0.0f, depth); reachHigh += std::max(0.0f, depth);
                }
            }
            if(destination.labelDirty) rebuildLabel(destination);
            destination.target->setContribution(this, destination.label, offsets, reachLow, reachHigh);
            destination.target->apply();
        }

        for(auto& source : sources)
            if(source->pin && source->out) source->out->set(source->value);
    }

    void draw(ofEventArgs&) override {
        if(!showWindow.get()) return;
        ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f), ImGuiCond_FirstUseEver);
        bool open = true;
        const std::string title = getWindowId();
        if(ImGui::Begin(title.c_str(), &open)){
            if(ImGui::BeginTabBar("##modulationMatrixTabs")){
                if(ImGui::BeginTabItem("Sources")){ drawSources(); ImGui::EndTabItem(); }
                if(ImGui::BeginTabItem("Routing")){ drawRouting(); ImGui::EndTabItem(); }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
        if(!open) showWindow = false;
    }

    // ---- the parameter right-click menu ----

    void drawModulationMenu(ofxOceanodeAbstractParameter& parameter) override {
        if(hostContainer == nullptr || parameter.getNodeModel() == nullptr || parameter.getNodeModel() == this) return;
        // Empty: the parameter lives outside this node's canvas and its Macros.
        const std::string path = hostContainer->getTimelineParameterPath(parameter, *hostContainer);
        if(path.empty()) return;
        // Only a parameter of this node's own patch: a matrix built outside it
        // (a node pool, a help preview) resolves nothing and offers nothing.
        if(hostContainer->findTimelineParameter(path) != &parameter) return;
        ImGui::Separator();
        if(!ImGui::BeginMenu(("Modulate with " + getWindowTitle()).c_str())) return;
        int index = findDestination(path);
        for(auto& source : sources){
            const float current = index >= 0 ? amountOf(destinations[index], source->id) : 0.0f;
            const bool routed = std::abs(current) > 1e-4f;
            char amount[16] = "";
            if(routed) std::snprintf(amount, sizeof(amount), "%+.2f", current);
            if(ImGui::MenuItem(source->name.c_str(), amount, routed)){
                if(index < 0) index = addDestination(parameter, path);
                setAmount(destinations[index], source->id, routed ? 0.0f : 0.5f);
            }
        }
        if(!sources.empty()) ImGui::Separator();
        static const char* const newLabels[SourceTypeCount] = {
            "New LFO", "New Envelope", "New Velocity", "New Random", "New External", "New Voice spread", "New Ramp"};
        for(int type = 0; type < SourceTypeCount; ++type){
            if(!canAddSource(type)) continue;
            if(ImGui::MenuItem(newLabels[type])){
                const int id = addSource(type);
                if(index < 0) index = addDestination(parameter, path);
                setAmount(destinations[index], id, 0.5f);
            }
        }
        ImGui::Separator();
        if(index >= 0 && ImGui::MenuItem("Remove from matrix")){
            removeDestination(index);
            index = -1;
        }
        if(ImGui::MenuItem("Show matrix")) showWindow = true;
        ImGui::EndMenu();
    }

private:
    struct EnvelopeVoice {
        int stage = 0;          // 0 idle, 1 attack, 2 decay, 3 sustain, 4 release
        float level = 0.0f;
        float start = 0.0f;
        float time = 0.0f;
        float velocity = 1.0f;
    };

    struct Source {
        int id = 0;
        int type = SourceLfo;
        std::string name;
        int voices = 1;             // how many values it produces (External: as many as its input)
        // LFO: the Box synths' LFO, on the CPU (modulationLfo.h)
        modulationLfo lfo;
        // Ramp: the Box synths' Ramp source
        modulationRamp ramp;
        bool rampMore = false;      // its rarely needed controls are shown
        int seed = 0;               // Random: 0 draws differently each run
        // Envelope
        float attack = 0.01f, decay = 0.2f, sustain = 0.7f, release = 0.3f;
        float envelopeCurve = 0.0f;
        float velocityTracking = 0.0f;
        bool envelopeBeats = false;
        // External
        int input = 0;
        // Runtime
        std::vector<float> value;       // one per voice
        std::vector<float> held;        // Velocity, Random
        std::vector<float> previousGate;
        std::vector<std::uint32_t> notes;
        std::vector<EnvelopeVoice> envelope;
        // Output pin
        std::shared_ptr<ofParameter<std::vector<float>>> out;
        std::shared_ptr<ofxOceanodeParameter<std::vector<float>>> pin;
    };

    struct Route {
        int source = 0;
        float amount = 0.0f;
        bool bipolar = false;
    };

    struct Destination {
        std::string path;           // relative to this node's canvas
        std::string name;
        float range = 0.0f;         // what amount 1 moves it by; 0: the parameter's whole range
        int voices = 0;             // how many values it receives; 0: as many as its widest source
        std::vector<Route> routes;
        std::shared_ptr<ofxOceanodeModulationTarget> target;
        std::uint64_t retryFrame = 0;
        std::string label;
        bool labelDirty = true;
    };

    ofParameter<std::vector<float>> gate;
    ofParameter<std::vector<float>> external[MaxExternal];
    ofParameter<bool> showWindow;

    std::vector<std::shared_ptr<Source>> sources;
    std::vector<Destination> destinations;
    int nextSourceId = 1;
    std::uint32_t runSalt = 1;
    std::uint32_t playCount = 0;
    std::vector<float> currentGate, offsets;
    ofJson stateFromBeforeConnections;
    bool loadedBeforeConnections = false;

    // ---- maths ----

    static float hash01(std::uint32_t a, std::uint32_t b, std::uint32_t c){
        std::uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (c + 0x165667B1u) * 0xC2B2AE35u;
        h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
        return float(h & 0xFFFFFFu) / float(0x1000000);
    }

    // 0..1 to 0..1; curve above 0 bends it down (slow start), below 0 up.
    static float curved(float x, float curve){
        x = std::min(std::max(x, 0.0f), 1.0f);
        if(std::abs(curve) < 1e-4f) return x;
        const float exponent = curve > 0.0f ? 1.0f + curve * 4.0f : 1.0f / (1.0f - curve * 4.0f);
        return std::pow(x, exponent);
    }

    void updateSource(Source& source, int nv, const modulationLfo::Clock& clock){
        const double dt = clock.dt;
        const float bpm = clock.bpm;
        // The gate of each of this source's voices; a narrower Gate repeats its last value.
        const auto& gateValues = gate.get();
        currentGate.assign(nv, 0.0f);
        if(!gateValues.empty())
            for(int v = 0; v < nv; ++v) currentGate[v] = gateValues[std::min(size_t(v), gateValues.size() - 1)];
        if(int(source.value.size()) != nv){
            source.previousGate.assign(nv, 0.0f);
            source.value.assign(nv, 0.0f);
            source.held.assign(nv, 0.0f);
            source.notes.assign(nv, 0u);
            source.envelope.assign(nv, EnvelopeVoice());
        }
        switch(source.type){
            case SourceLfo:
                source.lfo.update(nv, clock, gateValues);
                source.value = source.lfo.value;
                break;
            case SourceRamp:
                source.ramp.update(nv, clock, gateValues);
                source.value = source.ramp.value;
                break;
            case SourceEnvelope: {
                const float scale = source.envelopeBeats ? 60.0f / bpm : 1.0f;
                for(int v = 0; v < nv; ++v){
                    auto& voice = source.envelope[v];
                    const float level = currentGate[v];
                    if(level > 0.0f && source.previousGate[v] <= 0.0f){
                        voice.stage = 1; voice.start = voice.level; voice.time = 0.0f; voice.velocity = level;
                    }else if(level <= 0.0f && source.previousGate[v] > 0.0f && voice.stage != 0){
                        voice.stage = 4; voice.start = voice.level; voice.time = 0.0f;
                    }
                    voice.time += float(dt);
                    const auto progress = [&](float seconds){
                        const float duration = seconds * scale;
                        return duration <= 1e-5f ? 1.0f : std::min(1.0f, voice.time / duration);
                    };
                    if(voice.stage == 1){
                        const float u = progress(source.attack);
                        voice.level = voice.start + (1.0f - voice.start) * curved(u, source.envelopeCurve);
                        if(u >= 1.0f){ voice.stage = 2; voice.time = 0.0f; }
                    }else if(voice.stage == 2){
                        const float u = progress(source.decay);
                        voice.level = 1.0f + (source.sustain - 1.0f) * curved(u, -source.envelopeCurve);
                        if(u >= 1.0f) voice.stage = 3;
                    }else if(voice.stage == 3){
                        voice.level = source.sustain;
                    }else if(voice.stage == 4){
                        const float u = progress(source.release);
                        voice.level = voice.start * (1.0f - curved(u, -source.envelopeCurve));
                        if(u >= 1.0f){ voice.stage = 0; voice.level = 0.0f; }
                    }
                    source.value[v] = voice.level * (1.0f - source.velocityTracking + source.velocityTracking * voice.velocity);
                }
                break;
            }
            case SourceVelocity:
                for(int v = 0; v < nv; ++v){
                    if(currentGate[v] > 0.0f && source.previousGate[v] <= 0.0f) source.held[v] = currentGate[v];
                    source.value[v] = source.held[v];
                }
                break;
            case SourceRandom:
                for(int v = 0; v < nv; ++v){
                    if(currentGate[v] > 0.0f && source.previousGate[v] <= 0.0f)
                        source.held[v] = source.seed != 0
                            ? hash01(std::uint32_t(source.seed), ++source.notes[v], std::uint32_t(v))
                            : ofRandom(1.0f);
                    source.value[v] = source.held[v];
                }
                break;
            case SourceExternal: {
                const auto& in = external[std::min(std::max(source.input, 0), MaxExternal - 1)].get();
                for(int v = 0; v < nv; ++v)
                    source.value[v] = in.empty() ? 0.0f
                        : std::min(std::max(in[std::min(size_t(v), in.size() - 1)], -1.0f), 1.0f);
                break;
            }
            case SourceVoice:
                for(int v = 0; v < nv; ++v) source.value[v] = nv > 1 ? float(v) / float(nv - 1) : 0.5f;
                break;
            default: break;
        }
        source.previousGate = currentGate;
    }

    // An External source is as wide as its input; the others as their Voices.
    int voicesOf(const Source& source) const {
        if(source.type == SourceExternal){
            const auto& in = external[std::min(std::max(source.input, 0), MaxExternal - 1)].get();
            return std::min(int(MaxVoices), std::max(1, int(in.size())));
        }
        return std::min(int(MaxVoices), std::max(1, source.voices));
    }

    // How a source moves a parameter, per unit of amount x range.
    static float factor(const Source& source, int voice, bool bipolar){
        const float x = source.value[voice];
        if(source.type == SourceExternal) return x;            // -1..1 as it comes
        if(source.type == SourceVoice) return x - 0.5f;        // spread around the base
        return bipolar ? x - 0.5f : x;                         // 0..1 up from the base, or around it
    }

    // ---- sources ----

    static const char* typeName(int type){
        static const char* const names[SourceTypeCount] = {"LFO", "Env", "Velocity", "Random", "Ext", "Voice", "Ramp"};
        return type >= 0 && type < SourceTypeCount ? names[type] : "Source";
    }

    int countOf(int type) const {
        int count = 0;
        for(const auto& source : sources) if(source->type == type) ++count;
        return count;
    }

    bool canAddSource(int type) const {
        if(type == SourceLfo || type == SourceRamp) return countOf(type) < 8;
        if(type == SourceEnvelope) return countOf(type) < 4;
        if(type == SourceExternal) return countOf(type) < MaxExternal;
        return countOf(type) < 1;   // Velocity, Random and Voice: one each
    }

    Source* findSource(int id){
        for(auto& source : sources) if(source->id == id) return source.get();
        return nullptr;
    }

    int addSource(int type){
        auto source = std::make_shared<Source>();
        source->id = nextSourceId++;
        source->type = type;
        // The lowest free number of its type: names stay unique after removals.
        for(int number = 1; ; ++number){
            const bool single = type == SourceVelocity || type == SourceRandom || type == SourceVoice;
            const std::string candidate = single ? std::string(typeName(type)) : std::string(typeName(type)) + " " + ofToString(number);
            bool taken = false;
            for(const auto& other : sources) if(other->name == candidate){ taken = true; break; }
            if(!taken){
                source->name = candidate;
                if(type == SourceExternal) source->input = std::min(number - 1, MaxExternal - 1);
                break;
            }
        }
        sources.push_back(source);
        return source->id;
    }

    void removeSource(int id){
        for(size_t i = 0; i < sources.size(); ++i){
            if(sources[i]->id != id) continue;
            setOutput(*sources[i], false);
            sources.erase(sources.begin() + i);
            break;
        }
        for(auto& destination : destinations){
            auto& routes = destination.routes;
            routes.erase(std::remove_if(routes.begin(), routes.end(), [id](const Route& r){ return r.source == id; }), routes.end());
            destination.labelDirty = true;
        }
    }

    // The source as an output pin, for ordinary cables.
    void setOutput(Source& source, bool publish){
        if(bool(source.pin) == publish) return;
        if(publish){
            source.out = std::make_shared<ofParameter<std::vector<float>>>();
            source.out->set(source.name + " Out", std::vector<float>(1, 0.0f),
                            std::vector<float>(1, source.type == SourceExternal ? -1.0f : 0.0f), std::vector<float>(1, 1.0f));
            source.pin = addOutputParameter(source.out,
                ofxOceanodeParameterFlags_DisableSavePreset | ofxOceanodeParameterFlags_DisableSaveProject);
        }else{
            removeParameter(source.out->getName());
            source.pin.reset();
            source.out.reset();
        }
        parameterGroupChanged.notify(this);
    }

    // ---- destinations ----

    int findDestination(const std::string& path) const {
        for(size_t i = 0; i < destinations.size(); ++i) if(destinations[i].path == path) return int(i);
        return -1;
    }

    int addDestination(ofxOceanodeAbstractParameter& parameter, const std::string& path){
        Destination destination;
        destination.path = path;
        auto* model = parameter.getNodeModel();
        destination.name = (model ? model->nodeName() + " " + ofToString(model->getNumIdentifier()) + " / " : std::string())
                           + parameter.getName();
        destinations.push_back(destination);
        return int(destinations.size()) - 1;
    }

    void removeDestination(int index){
        if(index < 0 || index >= int(destinations.size())) return;
        auto& target = destinations[index].target;
        ofxOceanodeModulation::release(target, this, target && target->alive());
        destinations.erase(destinations.begin() + index);
    }

    void clearDestinations(){
        for(auto& destination : destinations)
            ofxOceanodeModulation::release(destination.target, this, destination.target && destination.target->alive());
        destinations.clear();
    }

    void resolve(Destination& destination){
        if(hostContainer == nullptr) return;
        std::weak_ptr<void> alive;
        auto* parameter = hostContainer->findTimelineParameter(destination.path, alive);
        if(parameter == nullptr || parameter->getNodeModel() == this) return;
        destination.target = ofxOceanodeModulation::acquire(*parameter, alive);
    }

    static Route* findRoute(Destination& destination, int source){
        for(auto& route : destination.routes) if(route.source == source) return &route;
        return nullptr;
    }

    static float amountOf(Destination& destination, int source){
        const Route* route = findRoute(destination, source);
        return route ? route->amount : 0.0f;
    }

    static void setAmount(Destination& destination, int source, float amount){
        Route* route = findRoute(destination, source);
        if(route == nullptr){
            destination.routes.emplace_back();
            route = &destination.routes.back();
            route->source = source;
        }
        route->amount = std::min(std::max(amount, -1.0f), 1.0f);
        destination.labelDirty = true;
    }

    // The parameter's hover text: which sources move it and by how much.
    void rebuildLabel(Destination& destination){
        destination.labelDirty = false;
        std::string label;
        for(const auto& route : destination.routes){
            if(std::abs(route.amount) < 1e-4f) continue;
            const Source* source = findSource(route.source);
            if(source == nullptr) continue;
            char amount[24];
            std::snprintf(amount, sizeof(amount), " %+.2f", route.amount);
            label += (label.empty() ? "" : ", ") + source->name + amount;
        }
        destination.label = label.empty() ? std::string() : "Modulation Matrix " + ofToString(getNumIdentifier()) + ": " + label;
    }

    // ---- state ----

    ofJson saveState() const {
        ofJson state;
        state["nextSourceId"] = nextSourceId;
        state["sources"] = ofJson::array();
        for(const auto& source : sources){
            ofJson s;
            s["id"] = source->id; s["type"] = source->type; s["name"] = source->name; s["voices"] = source->voices;
            s["seed"] = source->seed;
            if(source->type == SourceLfo){
                ofJson lfo;
                source->lfo.save(lfo);
                s["lfo"] = lfo;
            }
            if(source->type == SourceRamp){
                ofJson ramp;
                source->ramp.save(ramp);
                s["ramp"] = ramp;
            }
            s["attack"] = source->attack; s["decay"] = source->decay; s["sustain"] = source->sustain;
            s["release"] = source->release; s["envelopeCurve"] = source->envelopeCurve;
            s["velocityTracking"] = source->velocityTracking; s["envelopeBeats"] = source->envelopeBeats;
            s["input"] = source->input; s["output"] = bool(source->pin);
            state["sources"].push_back(s);
        }
        state["destinations"] = ofJson::array();
        for(const auto& destination : destinations){
            ofJson d;
            d["path"] = destination.path; d["name"] = destination.name; d["range"] = destination.range;
            d["voices"] = destination.voices;
            d["routes"] = ofJson::array();
            for(const auto& route : destination.routes){
                if(std::abs(route.amount) < 1e-4f && !route.bipolar) continue;
                ofJson r;
                r["source"] = route.source; r["amount"] = route.amount; r["bipolar"] = route.bipolar;
                d["routes"].push_back(r);
            }
            state["destinations"].push_back(d);
        }
        return state;
    }

    template<typename T>
    static void read(const ofJson& json, const char* key, T& value){
        if(!json.is_object() || !json.contains(key)) return;
        try{ value = json[key].get<T>(); }catch(...){}
    }

    // Replaces sources and routes. A source that keeps its id keeps its output
    // pin, so the cables leaving it survive a preset load.
    void loadState(const ofJson& json){
        const std::vector<std::shared_ptr<Source>> previous = sources;
        sources.clear();
        clearDestinations();
        nextSourceId = 1;
        const ofJson state = json.is_object() && json.contains("modulation") ? json["modulation"] : ofJson();
        if(state.is_object()){
            read(state, "nextSourceId", nextSourceId);
            if(state.contains("sources") && state["sources"].is_array()){
                for(const auto& s : state["sources"]){
                    if(!s.is_object()) continue;
                    auto source = std::make_shared<Source>();
                    read(s, "id", source->id); read(s, "type", source->type); read(s, "name", source->name);
                    read(s, "voices", source->voices);
                    read(s, "seed", source->seed);
                    if(s.contains("lfo") && s["lfo"].is_object()) source->lfo.load(s["lfo"]);
                    if(s.contains("ramp") && s["ramp"].is_object()) source->ramp.load(s["ramp"]);
                    read(s, "attack", source->attack); read(s, "decay", source->decay); read(s, "sustain", source->sustain);
                    read(s, "release", source->release); read(s, "envelopeCurve", source->envelopeCurve);
                    read(s, "velocityTracking", source->velocityTracking); read(s, "envelopeBeats", source->envelopeBeats);
                    read(s, "input", source->input);
                    if(source->type < 0 || source->type >= SourceTypeCount || source->id <= 0) continue;
                    if(source->name.empty()) source->name = std::string(typeName(source->type)) + " " + ofToString(source->id);
                    bool output = false;
                    read(s, "output", output);
                    for(const auto& old : previous){
                        if(old->id == source->id && old->name == source->name && old->pin){
                            source->out = old->out; source->pin = old->pin;
                            old->out.reset(); old->pin.reset();
                            break;
                        }
                    }
                    nextSourceId = std::max(nextSourceId, source->id + 1);
                    sources.push_back(source);
                    setOutput(*source, output);
                }
            }
            if(state.contains("destinations") && state["destinations"].is_array()){
                for(const auto& d : state["destinations"]){
                    if(!d.is_object()) continue;
                    Destination destination;
                    read(d, "path", destination.path); read(d, "name", destination.name); read(d, "range", destination.range);
                    read(d, "voices", destination.voices);
                    if(destination.path.empty()) continue;
                    if(d.contains("routes") && d["routes"].is_array()){
                        for(const auto& r : d["routes"]){
                            if(!r.is_object()) continue;
                            Route route;
                            read(r, "source", route.source); read(r, "amount", route.amount); read(r, "bipolar", route.bipolar);
                            destination.routes.push_back(route);
                        }
                    }
                    destinations.push_back(destination);
                }
            }
        }
        // Pins of sources the new state does not have.
        bool removed = false;
        for(const auto& old : previous){
            if(!old->pin) continue;
            removeParameter(old->out->getName());
            old->pin.reset(); old->out.reset();
            removed = true;
        }
        if(removed) parameterGroupChanged.notify(this);
    }

    // ---- editor ----

    static void drawBars(const std::vector<float>& values, float low, float high, float width, float height){
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(width, height));
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(ImGuiCol_FrameBg));
        if(values.empty() || !(high > low)) return;
        const float step = width / float(values.size());
        for(size_t i = 0; i < values.size(); ++i){
            const float t = std::min(std::max((values[i] - low) / (high - low), 0.0f), 1.0f);
            const float zero = std::min(std::max((0.0f - low) / (high - low), 0.0f), 1.0f);
            const float y0 = origin.y + height * (1.0f - zero), y1 = origin.y + height * (1.0f - t);
            drawList->AddRectFilled(ImVec2(origin.x + step * float(i) + 1.0f, std::min(y0, y1)),
                                    ImVec2(origin.x + step * float(i + 1) - 1.0f, std::max(y0, y1) + 1.0f),
                                    ImGui::GetColorU32(ImGuiCol_PlotHistogram));
        }
    }

    // As the Box synths' LFO display: a bar per voice at its value now, the
    // shape drawn over them, and a dot per voice at its phase.
    void drawLfoPreview(const Source& source, float width){
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float height = 64.0f, inset = 4.0f;
        ImGui::Dummy(ImVec2(width, height));
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 end(origin.x + width, origin.y + height);
        drawList->AddRectFilled(origin, end, ImGui::GetColorU32(ImGuiCol_FrameBg));
        const float bottom = end.y - inset, travel = height - inset * 2.0f;
        const int bars = int(source.value.size());
        if(bars > 0){
            const float barWidth = (width - inset * 2.0f) / float(bars);
            const float gap = barWidth > 4.0f ? 1.0f : 0.0f;
            const ImU32 fill = ImGui::GetColorU32(ImGuiCol_PlotHistogram, 0.35f);
            const ImU32 top = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
            for(int v = 0; v < bars; ++v){
                const float value = std::min(std::max(source.value[v], 0.0f), 1.0f);
                const float x0 = origin.x + inset + barWidth * float(v) + gap, x1 = origin.x + inset + barWidth * float(v + 1) - gap;
                const float y = bottom - value * travel;
                drawList->AddRectFilled(ImVec2(x0, y), ImVec2(std::max(x0 + 1.0f, x1), bottom), fill);
                drawList->AddLine(ImVec2(x0, y), ImVec2(std::max(x0 + 1.0f, x1), y), top, 2.0f);
            }
        }
        const int points = 96;
        ImVec2 line[points + 1];
        for(int i = 0; i <= points; ++i)
            line[i] = ImVec2(origin.x + width * float(i) / points, bottom - source.lfo.preview(float(i) / points) * travel);
        drawList->AddPolyline(line, points + 1, ImGui::GetColorU32(ImGuiCol_Text, 0.5f), 0, 1.5f);
        // each voice's phase offset
        const int marks = std::min(bars, std::min(64, int(source.lfo.phases.size())));
        if(bars > 1)
            for(int v = 0; v < marks; ++v)
                drawList->AddCircleFilled(ImVec2(origin.x + width * std::min(std::max(source.lfo.phases[v], 0.0f), 1.0f), origin.y + 5.0f),
                                          2.0f, ImGui::GetColorU32(ImGuiCol_Text));
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip(bars > 1 ? "Bars: each voice's value now. Line: the shape. Dots: each voice's phase offset"
                                       : "Bar: the value now. Line: the shape");
    }

    // ---- the LFO card's controls, laid out as the Box synths' LFO card ----

    static void lfoLabel(const char* label, float width){
        const float x0 = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine();
        ImGui::SetCursorPosX(x0 + 50.0f);
        ImGui::SetNextItemWidth(std::max(30.0f, width - 50.0f));
    }
    static bool lfoSlider(const char* label, float& value, float low, float high, float width,
                          const char* format = "%.2f", bool logarithmic = false){
        ImGui::PushID(&value);
        lfoLabel(label, width);
        const bool changed = ImGui::SliderFloat("##v", &value, low, high, format, logarithmic ? ImGuiSliderFlags_Logarithmic : 0);
        ImGui::PopID();
        return changed;
    }
    static bool lfoSliderInt(const char* label, int& value, int low, int high, float width){
        ImGui::PushID(&value);
        lfoLabel(label, width);
        const bool changed = ImGui::SliderInt("##v", &value, low, high);
        ImGui::PopID();
        return changed;
    }
    // A button that stays lit while on.
    static bool lfoToggle(const char* label, bool& value){
        if(value) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool was = value;
        const bool pressed = ImGui::SmallButton(label);
        if(was) ImGui::PopStyleColor();
        if(pressed) value = !value;
        return pressed;
    }

    void drawLfoControls(Source& source, float w){
        modulationLfo& lfo = source.lfo;
        const int voicesNow = std::max(1, source.voices);
        const bool random = lfo.isRandom();
        const bool classic = !random && !lfo.noise;
        lfoToggle("Transport", lfo.transport);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("With Sync enabled: lock the generator to transport beats, including Random steps.\nStop holds the position; seeks and loops follow the transport.");
        ImGui::SameLine(0.0f, 4.0f);
        lfoToggle("Sync", lfo.sync);
        const float gap = 8.0f, half = (w - gap) * 0.5f;
        const ImVec2 columns = ImGui::GetCursorScreenPos();
        ImGui::BeginGroup();
        ImGui::TextDisabled("Timing");
        if(lfo.sync) lfoSlider("Beats", lfo.beats, 0.125f, 512.0f, half, "%.3f", true);
        else lfoSlider("Rate", lfo.hz, 0.0f, 50.0f, half, "%.3fHz", true);
        if(!lfo.followsTransport()){
            lfoSlider("Detune", lfo.detune, 0.0f, 8.0f, half, "%.2f");
            lfoSlider("Wander", lfo.wander, 0.0f, 16.0f, half, "%.3fHz", true);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Rate Wander: each voice's rate drifts by up to this many Hz,\nfollowing a slow random curve of its own (0: off; free-running only)");
            lfoSlider("W.Rate", lfo.wanderRate, 0.0001f, 4.0f, half, "%.4fHz", true);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How fast the rate wander moves");
        }
        lfoSlider("Phase", lfo.phase, 0.0f, 1.0f, half, "%.2f");
        ImGui::SetNextItemWidth(half);
        ImGui::Combo("##triggerMode", &lfo.trigger, "Free running\0Gate: restart + loop\0Gate: one shot + hold\0");
        if(lfo.trigger != modulationLfo::TriggerFree){
            lfoSlider("Restart", lfo.restartBeats, 0.0f, 512.0f, half, "%.3f b");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: no periodic reset; otherwise restart every N beats since Gate. Gate off returns output to zero.");
        }
        if(classic){
            lfoSlider("Pow", lfo.phasePower, 0.125f, 8.0f, half, "%.2f");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Power of the phase progression (1: linear).\nThe Shape Pow / BiPow controls below reshape output values.");
            const float buttonWidth = (half - 4.0f) * 0.5f;
            if(ImGui::Button("Up", ImVec2(buttonWidth, 0.0f))){ lfo.round = 0.0f; lfo.skew = -1.0f; lfo.width = 0.5f; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Set a rising ramp waveform");
            ImGui::SameLine(0.0f, 4.0f);
            if(ImGui::Button("Down", ImVec2(buttonWidth, 0.0f))){ lfo.round = 0.0f; lfo.skew = 1.0f; lfo.width = 0.5f; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Set a falling ramp waveform");
        }
        ImGui::Spacing();
        ImGui::TextDisabled("Shape");
        if(!random){
            lfoToggle("Noise", lfo.noise);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Smooth random values instead of a waveform");
        }
        lfoLabel("Rnd", half);
        ImGui::Combo("##randomType", &lfo.randomType, "Off\0Stepped\0Smooth\0Jumps\0");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Random instead of the waveform: each voice draws a new value every cycle,\n"
                                                     "at its own phase. Stepped: held (Smooth glides it); Smooth: a curve through\n"
                                                     "the values; Jumps: both added, wrapped (sudden leaps).");
        if(random){
            lfoToggle("Same voices", lfo.randomSame);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Off: each voice its own random values\nOn: every voice the same values (at its own phase)");
        }
        if(lfo.randomType == modulationLfo::RandomStepped || lfo.randomType == modulationLfo::RandomJumps){
            lfoSlider("Smooth", lfo.randomSmooth, 0.0f, 10.0f, half, "%.3f s", true);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("The stepped values glide (one-pole) over this time (0: they jump)");
        }
        if(random){
        }else if(lfo.noise){
            lfoSlider("Scale", lfo.noiseScale, 0.0f, 10.0f, half, "%.2f");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How different the voices' noises are: each voice reads the noise at\n"
                                                         "its own seed (its index x Scale). 0: all the same; 1 and up: independent.\n"
                                                         "Rate / Beats: how fast it moves.");
        }else{
            lfoSlider("Round", lfo.round, 0.0f, 1.0f, half, "%.2f");
            lfoSlider("Skew", lfo.skew, -1.0f, 1.0f, half, "%+.2f");
            lfoSlider("Width", lfo.width, 0.0f, 1.0f, half, "%.2f");
        }
        lfoSlider("Gain", lfo.gain, 1.0f, 16.0f, half, "%.2f", true);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Stretches the shape around its middle and clips it at 0 and 1\n"
                                                     "(noise rarely reaches them). Before S&H, Pow and BiPow.");
        lfoSlider("Pow", lfo.pow, -1.0f, 1.0f, half, "%+.2f");
        lfoSlider("BiPow", lfo.biPow, -1.0f, 1.0f, half, "%+.2f");
        if(random || lfo.noise){
            const int seedBefore = lfo.seed;
            lfoSliderInt("Seed", lfo.seed, 0, 8388607, half);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: no fixed seed; fresh sequence on creation, recall, Reset and transport restart/seek.\nA positive seed repeats the same sequence, every transport loop too. Shared by all voices.");
            if(lfo.seed != seedBefore && lfo.seed == 0) lfo.reset();
        }
        if(lfo.followsTransport() && lfo.trigger == modulationLfo::TriggerFree && (random || lfo.noise) && lfo.seed == 0){
            lfoToggle("Repeat loop", lfo.randomRepeat);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("On: replay the same random sequence each transport loop.\nOff: fresh random draws each loop; jump timing remains on transport beats.\nA positive Seed always repeats.");
        }
        lfoSlider("S&H", lfo.sampleHold, 0.0f, 32.0f, half, "%.2f");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(lfo.sync ? "Sample & hold: steps per beat" : "Sample & hold: steps per second");
        lfoSliderInt("Steps", lfo.steps, 0, 32, half);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Quantize to this many levels, including both endpoints (0: smooth).");
        if(lfo.sampleHold > 0.0f){
            lfoSlider("Glide", lfo.sampleHoldGlide, 0.0f, 10.0f, half, "%.3f s", true);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("S&H glide: each held value slides to the next over this time (0: steps)");
        }
        if(classic) lfoToggle("Centered", lfo.centered);
        ImGui::Spacing();
        ImGui::TextDisabled("Output");
        lfoSlider("Smooth", lfo.smooth, 0.0f, 4.0f, half, "%.3f s", true);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Low-pass on the LFO's output (after Steps): a one-pole of this time,\ncutoff 1 / time Hz, per voice (0: off)");
        ImGui::EndGroup();

        // The voices' column: an Indexer spreading their phases
        ImGui::SameLine();
        ImGui::SetCursorScreenPos(ImVec2(columns.x + half + gap, columns.y));
        ImGui::BeginGroup();
        ImGui::TextDisabled("Voices");
        lfoSlider("NWaves", lfo.numWaves, 0.0f, float(voicesNow), half, "%.2f");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("How many cycles are spread across the voices, as the Indexer's NWaves.\n0: every voice in phase. 1: one whole cycle from the first voice to the last.");
        lfoSlider("Invert", lfo.invert, 0.0f, 1.0f, half, "%.2f");
        lfoSliderInt("Sym", lfo.symmetry, 0, std::max(0, voicesNow / 2), half);
        lfoSlider("Shuf", lfo.shuffle, 0.0f, 1.0f, half, "%.2f");
        lfoSlider("Rand", lfo.random, 0.0f, 1.0f, half, "%.2f");
        lfoSlider("Offset", lfo.offset, -voicesNow * 0.5f, voicesNow * 0.5f, half, "%.2f");
        {   // at its top, every voice its own step / no wrap
            int quant = std::min(lfo.quantize, voicesNow);
            if(lfoSliderInt("Quant", quant, 1, voicesNow, half)) lfo.quantize = quant >= voicesNow ? int(modulationLfo::MaxVoices) : quant;
            lfoSlider("Comb", lfo.combination, 0.0f, 1.0f, half, "%.2f");
            int modulo = std::min(lfo.modulo, voicesNow);
            if(lfoSliderInt("Mod", modulo, 1, voicesNow, half)) lfo.modulo = modulo >= voicesNow ? int(modulationLfo::MaxVoices) : modulo;
        }
        lfoToggle("Normalize", lfo.normalize);
        lfoToggle("Damp", lfo.damp);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("A fixed gain across the voices: 1 at voice 1, falling towards the last");
        if(lfo.damp){
            ImGui::SameLine(0.0f, 4.0f);
            lfoToggle("Invert##damp", lfo.dampInvert);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Invert the taper: 0 at voice 1, rising towards the last");
            lfoSlider("Curve", lfo.dampCurve, -1.0f, 1.0f, half, "%+.2f");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Bends the taper (0: linear)");
        }
        ImGui::EndGroup();
    }

    // ---- the Ramp card, as the Box synths' Ramp card ----

    void drawRampPreview(const Source& source, float width){
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float height = 100.0f, inset = 4.0f;
        ImGui::Dummy(ImVec2(width, height));
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(ImGuiCol_FrameBg));
        const int points = 96;
        float values[points + 1];
        float low = 0.0f, high = 1.0f;
        for(int i = 0; i <= points; ++i){
            values[i] = source.ramp.at(float(i) / points);
            low = std::min(low, values[i]); high = std::max(high, values[i]);
        }
        ImVec2 line[points + 1];
        for(int i = 0; i <= points; ++i)
            line[i] = ImVec2(origin.x + width * float(i) / points,
                             origin.y + height - inset - (values[i] - low) / (high - low) * (height - inset * 2.0f));
        drawList->AddPolyline(line, points + 1, ImGui::GetColorU32(ImGuiCol_PlotHistogram), 0, 1.5f);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("One pass of the Ramp, From to To over Time");
        ImGui::Text("Output %.3f", source.value.empty() ? 0.0f : source.value[0]);
    }

    void drawRampControls(Source& source, float w){
        modulationRamp& ramp = source.ramp;
        lfoToggle("Enabled", ramp.enabled);
        ImGui::SameLine(0.0f, 4.0f);
        lfoToggle("Beats", ramp.sync);
        lfoSlider("Time", ramp.duration, 0.01f, 512.0f, w, ramp.sync ? "%.3f b" : "%.3f s", true);
        lfoToggle("Integrate rate", ramp.integrate);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Off: ramp directly from From to To.\nOn: integrate From/To rates, in spans per cycle; useful for scan acceleration and tape braking.");
        lfoSlider(ramp.integrate ? "R.from" : "From", ramp.from, -8.0f, 8.0f, w, "%.3f");
        lfoSlider(ramp.integrate ? "R.to" : "To", ramp.to, -8.0f, 8.0f, w, "%.3f");
        lfoSlider("Pow", ramp.pow, -1.0f, 1.0f, w, "%+.2f");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Ease the progression in time. Zero is linear; positive starts faster, negative starts slower.\nIn rate mode this also changes the instantaneous speed.");
        ImGui::TextUnformatted("After Time");
        ImGui::SetNextItemWidth(w);
        ImGui::Combo("##rampEnd", &ramp.ending, "Hold end\0Loop\0Continue end rate\0");
        ImGui::TextUnformatted("Trigger");
        ImGui::SetNextItemWidth(w);
        int trigger = ramp.gated ? 1 : 0;
        if(ImGui::Combo("##rampTrigger", &trigger, "Free running\0Gate\0")) ramp.gated = trigger != 0;
        lfoSlider("Restart", ramp.restartBeats, 0.0f, 512.0f, w, "%.3f b");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: no extra reset. Otherwise restart every N beats after Gate.");
        // the rarely needed shaping, folded away; marked when any is in use
        const bool shaped = ramp.curve != 0.0f || ramp.offset != 0.0f || ramp.bounds != 0 || ramp.transport || ramp.biPow != 0.0f;
        if(ImGui::SmallButton(source.rampMore ? "Less" : (shaped ? "More *" : "More"))) source.rampMore = !source.rampMore;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Curve, BiPow, Offset, Output bounds and Transport%s", shaped ? "\n*: some are in use" : "");
        if(source.rampMore){
            lfoSlider("Curve", ramp.curve, -8.0f, 8.0f, w, "%.2f");
            lfoSlider("BiPow", ramp.biPow, -1.0f, 1.0f, w, "%+.2f");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Bend both halves of the progression around its midpoint.\nCombine with Pow for ease-in / ease-out; zero leaves timing unchanged.");
            lfoSlider("Offset", ramp.offset, -32.0f, 32.0f, w, "%.3f");
            ImGui::TextUnformatted("Output");
            ImGui::SetNextItemWidth(w);
            ImGui::Combo("##rampBounds", &ramp.bounds, "Unbounded\0Clamp 0..1\0Wrap 0..1\0");
            lfoToggle("Transport", ramp.transport);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("With Beats enabled: follow transport position, play/stop, seeks and loops.\nGate starts at the next cycle boundary; Free running stays on the global grid.");
        }
        ImGui::TextDisabled("Route %s in Routing", source.name.c_str());
    }

    // As the Box synths' modulation tabs: every source is a card of a fixed
    // width, as many to a row as the window has room for.
    void drawSources(){
        static const char* const addLabels[SourceTypeCount] = {"+ LFO", "+ Envelope", "+ Velocity", "+ Random", "+ External", "+ Voice", "+ Ramp"};
        for(int type = 0; type < SourceTypeCount; ++type){
            if(type > 0) ImGui::SameLine();
            const bool possible = canAddSource(type);
            if(!possible) ImGui::BeginDisabled();
            if(ImGui::Button(addLabels[type])) addSource(type);
            if(!possible) ImGui::EndDisabled();
        }
        ImGui::Separator();
        if(sources.empty()){
            ImGui::TextDisabled("No sources yet. Add one above, or right-click a parameter in the patch.");
            return;
        }
        int removeId = 0;
        ImGui::BeginChild("##modulationSources");
        const float gap = 16.0f;
        const float available = std::max(120.0f, ImGui::GetContentRegionAvail().x);
        const int columns = std::min(std::max(int((available + gap) / (280.0f + gap)), 1), 4);
        const float cardWidth = (available - gap * float(columns - 1)) / float(columns);
        const float labelWidth = std::min(104.0f, cardWidth * 0.42f);
        float previousBottom = 0.0f;
        for(size_t index = 0; index < sources.size(); ++index){
            Source& source = *sources[index];
            if(index % columns) ImGui::SameLine(0.0f, gap);
            else if(index) ImGui::Spacing();
            ImGui::PushID(source.id);
            ImGui::BeginGroup();
            // A row of the card: its label, then a control that fills the rest.
            const auto row = [&](const char* label){
                const float x0 = ImGui::GetCursorPosX();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(label);
                ImGui::SameLine();
                ImGui::SetCursorPosX(x0 + labelWidth);
                ImGui::SetNextItemWidth(cardWidth - labelWidth);
            };
            {   // header: the name, and its removal at the card's right edge
                const float x0 = ImGui::GetCursorPosX();
                ImFont* bold = ofxOceanodeShared::getCurrentBoldFont();
                if(bold) ImGui::PushFont(bold);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(source.name.c_str());
                if(bold) ImGui::PopFont();
                ImGui::SameLine();
                ImGui::SetCursorPosX(x0 + cardWidth - ImGui::CalcTextSize("Remove").x - ImGui::GetStyle().FramePadding.x * 2.0f);
                if(ImGui::SmallButton("Remove")) removeId = source.id;
            }
            if(source.type == SourceLfo) drawLfoPreview(source, cardWidth);
            else if(source.type == SourceRamp) drawRampPreview(source, cardWidth);
            else drawBars(source.value, source.type == SourceExternal ? -1.0f : 0.0f, 1.0f, cardWidth, 40.0f);
            if(source.type != SourceExternal){
                row("Voices");
                ImGui::DragInt("##voices", &source.voices, 0.1f, 1, MaxVoices);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("How many values this source produces.\nA parameter can take a different number: its column in Routing.");
                source.voices = std::min(std::max(source.voices, 1), int(MaxVoices));
            }
            if(source.type == SourceLfo){
                drawLfoControls(source, cardWidth);
            }else if(source.type == SourceRamp){
                drawRampControls(source, cardWidth);
            }else if(source.type == SourceEnvelope){
                const char* unit = source.envelopeBeats ? "%.3f beats" : "%.3f s";
                row("Attack");
                ImGui::DragFloat("##attack", &source.attack, 0.005f, 0.0f, 60.0f, unit);
                row("Decay");
                ImGui::DragFloat("##decay", &source.decay, 0.005f, 0.0f, 60.0f, unit);
                row("Sustain");
                ImGui::SliderFloat("##sustain", &source.sustain, 0.0f, 1.0f);
                row("Release");
                ImGui::DragFloat("##release", &source.release, 0.005f, 0.0f, 60.0f, unit);
                row("Curve");
                ImGui::SliderFloat("##envelopeCurve", &source.envelopeCurve, -1.0f, 1.0f);
                row("Vel tracking");
                ImGui::SliderFloat("##velocity", &source.velocityTracking, 0.0f, 1.0f);
                ImGui::Checkbox("Times in beats", &source.envelopeBeats);
            }else if(source.type == SourceExternal){
                row("Input");
                ImGui::Combo("##input", &source.input, "Ext 1\0Ext 2\0Ext 3\0Ext 4\0");
            }else if(source.type == SourceRandom){
                row("Seed");
                ImGui::DragInt("##seed", &source.seed, 0.2f, 0, 99999);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("A new value per note. 0: different each run.");
                source.seed = std::max(0, source.seed);
            }else if(source.type == SourceVelocity){
                ImGui::TextDisabled("The Gate level of each note");
            }else{
                ImGui::TextDisabled("Spreads its voices around the value");
            }
            bool output = bool(source.pin);
            if(ImGui::Checkbox("Output pin", &output)){
                // A pin with cables stays: disconnect them first.
                if(output || !source.pin->hasOutConnections()) setOutput(source, output);
            }
            // Keeps every card its full width, whatever it holds.
            ImGui::Dummy(ImVec2(cardWidth, 0.0f));
            ImGui::EndGroup();
            ImGui::PopID();
            const ImVec2 cardMin = ImGui::GetItemRectMin(), cardMax = ImGui::GetItemRectMax();
            if(index % columns){   // a line between this card and the one before it
                const float x = cardMin.x - gap * 0.5f;
                ImGui::GetWindowDrawList()->AddLine(ImVec2(x, cardMin.y), ImVec2(x, std::max(cardMax.y, previousBottom)),
                                                    ImGui::GetColorU32(ImGuiCol_Separator));
            }
            previousBottom = cardMax.y;
        }
        ImGui::EndChild();
        if(removeId != 0) removeSource(removeId);
    }

    void drawRouting(){
        if(sources.empty() || destinations.empty()){
            ImGui::TextDisabled("Right-click a parameter in the patch and choose Modulate with to add it here.");
            return;
        }
        ImGui::TextDisabled("Drag a cell: amount (Shift: fine). Double-click: zero. Right-click: options.");
        int removeColumn = -1;
        const int columns = 1 + int(destinations.size());
        const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                      ImGuiTableFlags_SizingFixedFit;
        if(ImGui::BeginTable("##modulationRouting", columns, flags)){
            ImGui::TableSetupScrollFreeze(1, 1);
            ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            for(const auto& destination : destinations)
                ImGui::TableSetupColumn(destination.name.c_str(), ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
            ImGui::TableSetColumnIndex(0);
            ImGui::TableHeader("Source");
            for(int c = 0; c < int(destinations.size()); ++c){
                Destination& destination = destinations[c];
                ImGui::TableSetColumnIndex(c + 1);
                ImGui::PushID(c);
                ImGui::TableHeader(destination.name.c_str());
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s%s", destination.path.c_str(), destination.target ? "" : "\n(not found in the patch)");
                if(ImGui::BeginPopupContextItem("##modulationColumn")){
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragFloat("Range", &destination.range, 0.01f, 0.0f, 1000000.0f, "%.4f");
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("What amount 1 moves the parameter by.\n0: its whole range.");
                    destination.range = std::max(0.0f, destination.range);
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("Voices", &destination.voices, 0.1f, 0, MaxVoices);
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("How many values the parameter receives.\n0: as many as its widest source.\nA source with fewer voices repeats.");
                    destination.voices = std::min(std::max(destination.voices, 0), int(MaxVoices));
                    if(ImGui::MenuItem("Clear column")){
                        for(auto& route : destination.routes) route.amount = 0.0f;
                        destination.labelDirty = true;
                    }
                    if(ImGui::MenuItem("Remove column")) removeColumn = c;
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            for(auto& shared : sources){
                Source& source = *shared;
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(source.name.c_str());
                for(int c = 0; c < int(destinations.size()); ++c){
                    ImGui::TableSetColumnIndex(c + 1);
                    ImGui::PushID(source.id);
                    ImGui::PushID(c);
                    drawCell(source, destinations[c]);
                    ImGui::PopID();
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        if(removeColumn >= 0) removeDestination(removeColumn);
    }

    void drawCell(const Source& source, Destination& destination){
        const ImVec2 size(88.0f, ImGui::GetFrameHeight());
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##modulationCell", size);
        float amount = amountOf(destination, source.id);
        if(ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 0.0f)){
            const float delta = ImGui::GetIO().MouseDelta.x * (ImGui::GetIO().KeyShift ? 0.0005f : 0.005f);
            if(delta != 0.0f){
                amount = std::min(std::max(amount + delta, -1.0f), 1.0f);
                setAmount(destination, source.id, amount);
            }
        }
        if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)){
            amount = 0.0f;
            setAmount(destination, source.id, 0.0f);
        }
        if(ImGui::BeginPopupContextItem("##modulationCellMenu")){
            const bool polar = source.type != SourceExternal && source.type != SourceVoice;
            Route* route = findRoute(destination, source.id);
            const bool bipolar = route != nullptr && route->bipolar;
            if(ImGui::MenuItem("Bipolar (swings around the value)", nullptr, bipolar, polar)){
                if(route == nullptr){ setAmount(destination, source.id, amount); route = findRoute(destination, source.id); }
                route->bipolar = !bipolar;
                destination.labelDirty = true;
            }
            if(ImGui::MenuItem("Invert")){ amount = -amount; setAmount(destination, source.id, amount); }
            if(ImGui::MenuItem("Clear")){ amount = 0.0f; setAmount(destination, source.id, 0.0f); }
            ImGui::EndPopup();
        }
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 end(origin.x + size.x, origin.y + size.y);
        drawList->AddRectFilled(origin, end, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg));
        const float centre = origin.x + size.x * 0.5f;
        if(std::abs(amount) > 1e-4f){
            const float edge = centre + amount * size.x * 0.5f;
            drawList->AddRectFilled(ImVec2(std::min(centre, edge), origin.y + 2.0f), ImVec2(std::max(centre, edge), end.y - 2.0f),
                                    ImGui::GetColorU32(ImGuiCol_PlotHistogram));
            char text[16];
            std::snprintf(text, sizeof(text), "%+.2f", amount);
            const ImVec2 textSize = ImGui::CalcTextSize(text);
            drawList->AddText(ImVec2(centre - textSize.x * 0.5f, origin.y + (size.y - textSize.y) * 0.5f),
                              ImGui::GetColorU32(ImGuiCol_Text), text);
        }
        drawList->AddLine(ImVec2(centre, origin.y), ImVec2(centre, end.y), ImGui::GetColorU32(ImGuiCol_Text, 0.25f));
    }
};

#endif /* modulationMatrix_h */
