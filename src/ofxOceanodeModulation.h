//
//  ofxOceanodeModulation.h
//  ofxOceanode
//
//  Additive modulation of numeric parameters (docs/modulation-matrix.md).
//
//  A modulated parameter keeps a base value, the one the user, a cable, a
//  preset, MIDI/OSC or the timeline set, and holds base + the sum of what its
//  modulators contribute. Presets, snapshots, undo and the clipboard save the
//  base (ofxOceanodeNode::saveParameterToJson asks serializeBase).
//
//  Header-only and free of ImGui and container types: ofxOceanodeNode.cpp and
//  the node GUI include it, the modulationMatrix node is its client.
//

#ifndef ofxOceanodeModulation_h
#define ofxOceanodeModulation_h

#include "ofxOceanodeParameter.h"
#include "ofJson.h"
#include "ofEvent.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// A modulator's side of the parameter right-click menu. The modulationMatrix
// node registers one per instance; with none registered the menu has no
// modulation entries.
class ofxOceanodeModulationHost {
public:
    virtual ~ofxOceanodeModulationHost() = default;
    // ImGui items inside the parameter's popup; nothing when it cannot take it.
    virtual void drawModulationMenu(ofxOceanodeAbstractParameter& parameter) = 0;
};

class ofxOceanodeModulationTarget {
public:
    enum class Kind { Float, Int, FloatVector, IntVector };

    struct Contribution {
        const void* owner = nullptr;
        std::string label;              // "ModulationMatrix 1: LFO 1 +0.50"
        std::vector<float> offset;      // native units, one per voice
        float reachLow = 0.0f;          // how far below / above the base it can go
        float reachHigh = 0.0f;
    };

    // ---- queries (GUI) ----
    Kind getKind() const { return kind; }
    bool alive() const { return !aliveToken.expired(); }
    // Something moves the parameter now: bold label, overlay, base while edited.
    bool isActive() const {
        for(const auto& c : contributions) if(c.reachLow != 0.0f || c.reachHigh != 0.0f) return true;
        return false;
    }
    const std::vector<float>& getBase() const { return base; }
    const std::vector<Contribution>& getContributions() const { return contributions; }
    float getReachLow() const { float r = 0.0f; for(const auto& c : contributions) r += c.reachLow; return r; }
    float getReachHigh() const { float r = 0.0f; for(const auto& c : contributions) r += c.reachHigh; return r; }
    // The parameter's range; false when it has none (no clamp, no overlay position).
    bool getBounds(float& low, float& high) const {
        switch(kind){
            case Kind::Float: low = pf->getMin(); high = pf->getMax(); break;
            case Kind::Int: {
                if(pi->getMin() == std::numeric_limits<int>::lowest() || pi->getMax() == std::numeric_limits<int>::max()) return false;
                low = float(pi->getMin()); high = float(pi->getMax()); break;
            }
            case Kind::FloatVector: {
                const auto mn = pvf->getMin(); const auto mx = pvf->getMax();
                if(mn.empty() || mx.empty()) return false;
                low = mn[0]; high = mx[0]; break;
            }
            case Kind::IntVector: {
                const auto mn = pvi->getMin(); const auto mx = pvi->getMax();
                if(mn.empty() || mx.empty()) return false;
                if(mn[0] == std::numeric_limits<int>::lowest() || mx[0] == std::numeric_limits<int>::max()) return false;
                low = float(mn[0]); high = float(mx[0]); break;
            }
        }
        if(!(std::abs(low) < 1e30f) || !(std::abs(high) < 1e30f)) return false;
        return high > low;
    }
    // base + modulation now, as floats. While a row edits the base, the
    // parameter holds the base and this still answers the modulated value.
    std::vector<float> getValue() const { return showingBase && !base.empty() ? compose() : read(); }

    // ---- modulators ----
    // offset: what this owner adds, in the parameter's units, one per voice (a
    // scalar parameter takes the first). reach: the lowest / highest offset the
    // routes can produce, for the overlay. Call apply() afterwards.
    void setContribution(const void* owner, const std::string& label, const std::vector<float>& offset,
                         float reachLow, float reachHigh){
        Contribution* c = nullptr;
        for(auto& existing : contributions) if(existing.owner == owner){ c = &existing; break; }
        if(c == nullptr){ contributions.emplace_back(); c = &contributions.back(); c->owner = owner; }
        if(c->label != label) c->label = label;
        c->offset = offset;
        c->reachLow = reachLow;
        c->reachHigh = reachHigh;
    }
    bool hasContribution(const void* owner) const {
        for(const auto& c : contributions) if(c.owner == owner) return true;
        return false;
    }
    // Writes base + modulation when it differs from what the parameter holds.
    void apply(){
        if(base.empty() || showingBase) return;
        const std::vector<float> out = compose();
        if(out == read()) return;
        applying = true;
        write(out, true);
        applying = false;
    }
    // notify false: the value goes back to its base without running listeners,
    // for teardown (a node being destroyed must not call into a graph that is
    // being dismantled).
    void removeContribution(const void* owner, bool notify){
        const auto before = contributions.size();
        contributions.erase(std::remove_if(contributions.begin(), contributions.end(),
            [owner](const Contribution& c){ return c.owner == owner; }), contributions.end());
        if(contributions.size() == before || base.empty()) return;
        const std::vector<float> out = compose();
        // Removed from the row's own menu: the row holds the base silently, so
        // the equality below would skip the write its listeners still need.
        const bool editing = showingBase;
        showingBase = false;
        if(!editing && out == read()) return;
        applying = true;
        write(out, notify);
        applying = false;
    }

    // ---- editing (node GUI) ----
    // While a row draws, its widgets read and write the base, so a drag starts
    // from the user's value and not from wherever the modulation is.
    void beginEdit(){
        if(showingBase || base.empty()) return;
        showingBase = true;
        writesAtEditStart = externalWrites;
        applying = true;
        write(base, false);
        applying = false;
    }
    void endEdit(){
        if(!showingBase) return;
        showingBase = false;
        // A write inside the row already moved the base and composed the value.
        if(externalWrites != writesAtEditStart || base.empty()) return;
        applying = true;
        write(compose(), false);
        applying = false;
    }

private:
    friend class ofxOceanodeModulation;

    Kind kind = Kind::Float;
    std::weak_ptr<void> aliveToken;
    std::shared_ptr<ofParameter<float>> pf;
    std::shared_ptr<ofParameter<int>> pi;
    std::shared_ptr<ofParameter<std::vector<float>>> pvf;
    std::shared_ptr<ofParameter<std::vector<int>>> pvi;
    ofEventListener listener;
    std::vector<float> base;
    std::vector<Contribution> contributions;
    bool applying = false;
    bool showingBase = false;
    std::uint64_t externalWrites = 0;
    std::uint64_t writesAtEditStart = 0;

    std::vector<float> read() const {
        switch(kind){
            case Kind::Float: return {pf->get()};
            case Kind::Int: return {float(pi->get())};
            case Kind::FloatVector: return pvf->get();
            case Kind::IntVector: {
                const auto& v = pvi->get();
                return std::vector<float>(v.begin(), v.end());
            }
        }
        return {};
    }

    static std::vector<int> rounded(const std::vector<float>& v){
        std::vector<int> out(v.size());
        for(size_t i = 0; i < v.size(); ++i) out[i] = int(std::lround(v[i]));
        return out;
    }

    void write(const std::vector<float>& v, bool notify){
        if(v.empty()) return;
        switch(kind){
            case Kind::Float:
                if(notify) pf->set(v[0]); else pf->setWithoutEventNotifications(v[0]);
                break;
            case Kind::Int:
                if(notify) pi->set(int(std::lround(v[0]))); else pi->setWithoutEventNotifications(int(std::lround(v[0])));
                break;
            case Kind::FloatVector:
                if(notify) pvf->set(v); else pvf->setWithoutEventNotifications(v);
                break;
            case Kind::IntVector:
                if(notify) pvi->set(rounded(v)); else pvi->setWithoutEventNotifications(rounded(v));
                break;
        }
    }

    // base + every contribution, clamped to the parameter's range.
    std::vector<float> compose() const {
        const bool vector = kind == Kind::FloatVector || kind == Kind::IntVector;
        size_t size = 1;
        if(vector){
            size = base.size();
            if(size <= 1) for(const auto& c : contributions) size = std::max(size, c.offset.size());
            size = std::max<size_t>(size, 1);
        }
        float low = 0.0f, high = 0.0f;
        const bool bounded = getBounds(low, high);
        const bool integer = kind == Kind::Int || kind == Kind::IntVector;
        std::vector<float> out(size);
        for(size_t i = 0; i < size; ++i){
            float v = base[std::min(i, base.size() - 1)];
            for(const auto& c : contributions) if(!c.offset.empty()) v += c.offset[i % c.offset.size()];
            if(bounded) v = std::min(std::max(v, low), high);
            out[i] = integer ? std::round(v) : v;
        }
        return out;
    }

    // Runs before the node's own listeners: the value just written is the new
    // base, and they receive base + modulation in its place.
    template<typename T>
    void intercept(T& value){
        if(applying) return;
        ++externalWrites;
        store(value);
        if(contributions.empty() || base.empty()) return;
        load(value, compose());
    }
    void store(const float& v){ base.assign(1, v); }
    void store(const int& v){ base.assign(1, float(v)); }
    void store(const std::vector<float>& v){ base = v; }
    void store(const std::vector<int>& v){ base.assign(v.begin(), v.end()); }
    static void load(float& value, const std::vector<float>& v){ value = v[0]; }
    static void load(int& value, const std::vector<float>& v){ value = int(std::lround(v[0])); }
    static void load(std::vector<float>& value, const std::vector<float>& v){ value = v; }
    static void load(std::vector<int>& value, const std::vector<float>& v){ value = rounded(v); }
};

class ofxOceanodeModulation {
public:
    using Target = ofxOceanodeModulationTarget;

    // Float, int and their vectors; not dropdowns, read-only pins or pins the
    // node writes itself.
    static bool supports(ofxOceanodeAbstractParameter& p){
        if(p.getFlags() & ofxOceanodeParameterFlags_ReadOnly) return false;
        if(p.isNodeOutput()) return false;
        if(!p.getDropdownOptions().empty()) return false;
        const std::string type = p.valueType();
        return type == typeid(float).name() || type == typeid(int).name() ||
               type == typeid(std::vector<float>).name() || type == typeid(std::vector<int>).name();
    }

    // The parameter's target, created on first use. alive: the entry of its
    // node's parameter group (ofxOceanodeContainer::findTimelineParameter
    // gives it), so a target of a deleted parameter is recognised.
    static std::shared_ptr<Target> acquire(ofxOceanodeAbstractParameter& p, const std::weak_ptr<void>& alive){
        if(auto existing = find(&p)) return existing;
        if(!supports(p) || alive.expired()) return nullptr;
        auto target = std::make_shared<Target>();
        Target* raw = target.get();
        target->aliveToken = alive;
        const std::string type = p.valueType();
        if(type == typeid(float).name()){
            target->kind = Target::Kind::Float;
            target->pf = std::make_shared<ofParameter<float>>(p.cast<float>().getParameter());
            target->listener = target->pf->newListener([raw](float& v){ raw->intercept(v); }, OF_EVENT_ORDER_BEFORE_APP);
        }else if(type == typeid(int).name()){
            target->kind = Target::Kind::Int;
            target->pi = std::make_shared<ofParameter<int>>(p.cast<int>().getParameter());
            target->listener = target->pi->newListener([raw](int& v){ raw->intercept(v); }, OF_EVENT_ORDER_BEFORE_APP);
        }else if(type == typeid(std::vector<float>).name()){
            target->kind = Target::Kind::FloatVector;
            target->pvf = std::make_shared<ofParameter<std::vector<float>>>(p.cast<std::vector<float>>().getParameter());
            target->listener = target->pvf->newListener([raw](std::vector<float>& v){ raw->intercept(v); }, OF_EVENT_ORDER_BEFORE_APP);
        }else{
            target->kind = Target::Kind::IntVector;
            target->pvi = std::make_shared<ofParameter<std::vector<int>>>(p.cast<std::vector<int>>().getParameter());
            target->listener = target->pvi->newListener([raw](std::vector<int>& v){ raw->intercept(v); }, OF_EVENT_ORDER_BEFORE_APP);
        }
        target->base = target->read();
        targets()[&p] = target;
        return target;
    }

    // Null when the parameter has no modulator. Cheap while nothing is
    // modulated: the node GUI asks for every row it draws.
    static std::shared_ptr<Target> find(const ofxOceanodeAbstractParameter* p){
        auto& all = targets();
        if(all.empty()) return nullptr;
        const auto it = all.find(p);
        if(it == all.end()) return nullptr;
        // The parameter is gone and its address may be reused. Its modulators
        // notice through alive() and let go of the target.
        if(!it->second->alive()){
            it->second->listener.unsubscribe();
            all.erase(it);
            return nullptr;
        }
        return it->second;
    }

    // Removes an owner's contribution and forgets the target once unused.
    static void release(const std::shared_ptr<Target>& target, const void* owner, bool notify){
        if(!target) return;
        target->removeContribution(owner, notify);
        if(!target->contributions.empty()) return;
        target->listener.unsubscribe();
        auto& all = targets();
        for(auto it = all.begin(); it != all.end(); ++it){
            if(it->second == target){ all.erase(it); break; }
        }
    }

    // Saves the base in place of base + modulation, in the format
    // ofxOceanodeNode::saveParameterToJson writes. False: not modulated.
    static bool serializeBase(ofJson& json, ofxOceanodeAbstractParameter& p){
        const auto target = find(&p);
        if(!target || target->base.empty()) return false;
        const auto& base = target->base;
        switch(target->kind){
            case Target::Kind::Float: {
                ofParameter<float> stored;
                stored.set(p.getName(), base[0]);
                ofSerialize(json, stored);
                break;
            }
            case Target::Kind::Int: {
                ofParameter<int> stored;
                stored.set(p.getName(), int(std::lround(base[0])));
                ofSerialize(json, stored);
                break;
            }
            case Target::Kind::FloatVector:
                if(base.size() == 1) json[p.getEscapedName()] = base[0];
                else json[p.getEscapedName()] = base;
                break;
            case Target::Kind::IntVector: {
                const std::vector<int> values = Target::rounded(base);
                if(values.size() == 1) json[p.getEscapedName()] = values[0];
                else json[p.getEscapedName()] = values;
                break;
            }
        }
        return true;
    }

    // ---- hosts (the parameter right-click menu) ----
    static void addHost(ofxOceanodeModulationHost* host){ hosts().push_back(host); }
    static void removeHost(ofxOceanodeModulationHost* host){
        auto& all = hosts();
        all.erase(std::remove(all.begin(), all.end(), host), all.end());
    }
    static bool hasHosts(){ return !hosts().empty(); }
    static void drawParameterMenu(ofxOceanodeAbstractParameter& p){
        if(hosts().empty() || !supports(p)) return;
        // By value: an item may create or delete a modulator.
        const std::vector<ofxOceanodeModulationHost*> all = hosts();
        for(auto* host : all) host->drawModulationMenu(p);
    }

    // Keeps a row's widgets on the base value while they draw.
    struct EditScope {
        explicit EditScope(ofxOceanodeAbstractParameter& p){
            target = find(&p);
            if(target && target->isActive()) target->beginEdit(); else target.reset();
        }
        ~EditScope(){ if(target) target->endEdit(); }
        EditScope(const EditScope&) = delete;
        EditScope& operator=(const EditScope&) = delete;
        std::shared_ptr<Target> target;   // null: not modulated now
    };

private:
    // Plain statics: the graph runs on the OF update/draw thread only.
    static std::unordered_map<const ofxOceanodeAbstractParameter*, std::shared_ptr<Target>>& targets(){
        static std::unordered_map<const ofxOceanodeAbstractParameter*, std::shared_ptr<Target>> all;
        return all;
    }
    static std::vector<ofxOceanodeModulationHost*>& hosts(){
        static std::vector<ofxOceanodeModulationHost*> all;
        return all;
    }
};

#endif /* ofxOceanodeModulation_h */
