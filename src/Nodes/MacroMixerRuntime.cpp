#include "MacroMixerRuntime.h"
#include "MacroMixerProfile.h"
#include <filesystem>
#include <cmath>
#include <limits>
#include <set>
#include <algorithm>

namespace {
// The editor's name without a canvas prefix ("AnalogBox 1").
std::string windowName(ofxOceanodeNodeModel& model) {
    const auto title=model.getWindowTitle(); const auto slash=title.rfind('/');
    return slash==std::string::npos ? title : title.substr(slash+1);
}
// A source that could not be prepared ahead on the running graph, or switched
// to in place: it is built when its clip starts, as it always was. Nothing
// else shows it (no transition's Details are open for it), so the console
// says why, once for each time the scene names it.
void logAheadRefused(const std::string& name,const std::string& reason) {
    ofLogNotice("MacroMixer") << "Not prepared ahead in place, " << name << ": "
        << (reason.empty() ? "incompatible structure or configuration" : reason);
}
}

// Every window of a graph container, nested Macros included: the windows its
// nodes draw themselves, its Custom GUI panels and its timelines. A panel or
// timeline window's state is read when collected; windows are collected anew
// for every pass.
void MacroMixerRuntime::collectWindows(ofxOceanodeContainer& container,const std::string& prefix,std::vector<LiveWindow>& out,int depth) {
    for(auto* node:container.getAllModules()) {
        auto& model=node->getNodeModel();
        const auto key=prefix+model.nodeName()+" "+ofToString(model.getNumIdentifier());
        if(auto* toggle=model.getWindowToggle()) if(!model.getWindowTitle().empty()) {
            auto* named=&model;
            out.push_back({key,prefix+windowName(model),prefix,
                [toggle] { return toggle->get(); },
                [toggle](bool open) { *toggle=open; },
                [named](const std::string& host) { named->setWindowHostLabel(windowName(*named)+" ("+host+")"); },{}});
        }
        if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model)) if(auto child=macro->getContainer())
            if(depth<64) collectWindows(*child,key+" / ",out,depth+1);
    }
    // Panels by name: the name is what the list shows, and what a source
    // keeps while it is not playing. Two panels with one name open together.
    if(auto* gui=container.getCustomGuiExtension()) for(const auto& panel:gui->panelWindows()) {
        const auto id=panel.id; const bool open=panel.open;
        out.push_back({prefix+"Custom GUI "+panel.name,prefix+"Custom GUI: "+panel.name,prefix,
            [open] { return open; },
            [gui,id](bool show) { gui->setPanelOpen(id,show); },
            [gui](const std::string& host) { gui->setWindowHostLabel(host); },{}});
    }
    if(auto* automation=container.getAutomationExtension()) for(const auto& timeline:automation->canvasTimelines(container)) {
        const auto host=std::make_shared<std::string>();
        const auto canvas=timeline.canvas,id=timeline.timeline; const bool open=timeline.open;
        out.push_back({prefix+"Timeline "+(id.empty() ? std::string("main") : id),prefix+"Timeline: "+timeline.name,prefix,
            [open] { return open; },
            [automation,canvas,id,host](bool show) { automation->setTimelineWindowOpen(canvas,id,show,*host); },
            [host](const std::string& label) { *host=label; },{canvas,id}});
    }
}

namespace {
std::string sourceKey(const std::string& folder) {
    if(folder.empty()) return folder;
    return std::filesystem::weakly_canonical(std::filesystem::absolute(folder)).string();
}
// Folders inside the data root are saved relative to it, so presets survive a
// moved data folder. Sources are canonical, so the canonical root is tried too.
std::string savedFolder(const std::string& folder) {
    namespace fs = std::filesystem;
    auto root = fs::path(ofToDataPath("", true)).lexically_normal();
    if(!root.has_filename()) root = root.parent_path();
    if(!root.is_absolute()) return folder;
    for(const auto& base : {root, fs::weakly_canonical(root)}) {
        const auto relative = fs::path(folder).lexically_normal().lexically_relative(base);
        if(!relative.empty() && relative != "." && *relative.begin() != "..") return relative.generic_string();
    }
    return folder;
}
std::string loadedFolder(const std::string& saved) {
    if(saved.empty() || std::filesystem::path(saved).is_absolute()) return saved;
    return sourceKey(ofToDataPath(saved, true));
}
MacroMixerMixing::Value inputFromJson(const std::string& type,const ofJson& json) {
    return std::visit([&](const auto& zero)->MacroMixerMixing::Value {
        using T=std::decay_t<decltype(zero)>;
        if constexpr(std::is_same_v<T,ofTexture*> || std::is_same_v<T,MacroMixerMixing::Object>) {
            if(!json.is_null()) throw std::runtime_error("Saved resource/shape inputs must be null");
            return MacroMixerMixing::neutral(type);
        } else {
            auto numeric=[](const ofJson& item,bool integer) {
                if(!item.is_number() || (integer && !item.is_number_integer())) throw std::runtime_error("Invalid saved input number");
                const auto v=item.get<double>();
                const auto low=integer ? double(std::numeric_limits<int>::lowest()) : -double(std::numeric_limits<float>::max());
                const auto high=integer ? double(std::numeric_limits<int>::max()) : double(std::numeric_limits<float>::max());
                if(!std::isfinite(v) || v<low || v>high) throw std::runtime_error("Saved input number is out of range");
            };
            if constexpr(std::is_same_v<T,bool>) {
                if(!json.is_boolean()) throw std::runtime_error("Invalid saved Boolean input");
            } else if constexpr(std::is_arithmetic_v<T>) numeric(json,std::is_same_v<T,int>);
            else {
                if(!json.is_array() || json.size()>MacroMixerMixing::maxVectorSize) throw std::runtime_error("Invalid saved input vector");
                for(const auto& item:json) numeric(item,std::is_same_v<typename T::value_type,int>);
            }
            return json.get<T>();
        }
    },MacroMixerMixing::neutral(type));
}
}

MacroMixerRuntime::Revision MacroMixerRuntime::importedMacro(const std::string& folder) const {
    const auto found = imports.find(sourceKey(folder));
    return found == imports.end() ? nullptr : found->second;
}
MacroMixerRuntime::Revision MacroMixerRuntime::macro(const std::string& id) const {
    for(const auto& entry : imports) if(entry.second->id() == id) return entry.second;
    return nullptr;
}
std::vector<MacroMixerRuntime::Revision> MacroMixerRuntime::macros() const {
    std::vector<Revision> result;
    for(const auto& id : order) if(auto revision = macro(id)) result.push_back(revision);
    return result;
}
bool MacroMixerRuntime::removeMacro(const std::string& id) {
    for(auto it = imports.begin(); it != imports.end(); ++it) if(it->second->id() == id) {
        const auto removedID = it->second->id();
        if(removedID == currentID() || removedID == destinationID() || removedID == queuedID()) clear();
        order.erase(std::remove(order.begin(), order.end(), removedID), order.end());
        sourcePolicies.erase(removedID); problems.erase(removedID); windows.erase(removedID); sceneFailed.erase(removedID);
        const auto removed = it->second;
        imports.erase(it);
        // Kept-out choices leave with their source, so adding it again analyses
        // it afresh and asks again. Ones another source still uses (a shared
        // global Macro) stay.
        const auto uses = [](const MacroMixerRevision& source, const std::pair<std::string, std::string>& node) {
            const auto relative = std::filesystem::path(node.first).lexically_relative(source.source());
            return source.keptOut().count(node) || (!relative.empty() && *relative.begin() != "..");
        };
        for(auto node = keptOut->begin(); node != keptOut->end();) {
            if(uses(*removed, *node) && std::none_of(imports.begin(), imports.end(), [&](const auto& e) { return uses(*e.second, *node); }))
                node = keptOut->erase(node);
            else ++node;
        }
        sourceDetailCache.clear(); invalidateChecks(removedID,true);
        errors.clear(); return true;
    }
    errors = {{"macro", "Unknown Macro ID"}}; return false;
}
size_t MacroMixerRuntime::checkSources() {
    size_t passed = 0;
    const auto saved = errors;
    for(const auto& id : order) {
        auto entry = std::find_if(imports.begin(), imports.end(), [&](const auto& e) { return e.second->id() == id; });
        if(entry == imports.end()) continue;
        auto revision = MacroMixerSource::importFolder(parent, entry->second->source(), interface, errors, id, keptOut.get());
        if(revision) { entry->second = revision; ++passed; }
        noteProblem(id);
    }
    errors = saved; sourceDetailCache.clear(); invalidateChecks("",true); // As after a preset load.
    return passed;
}
void MacroMixerRuntime::noteProblem(const std::string& id) {
    // Records the diagnostics of the import just made for this source.
    if(errors.empty()) { problems.erase(id); return; }
    const auto blockedCount = std::count_if(errors.begin(), errors.end(), [](const auto& e) { return !e.node.empty(); });
    problems[id] = blockedCount ? std::to_string(blockedCount) + " blocked node(s); Transition asks whether to keep them out"
        : errors.front().message;
}
std::string MacroMixerRuntime::sourceProblem(const std::string& id) const {
    const auto found = problems.find(id);
    return found == problems.end() ? "" : found->second;
}
bool MacroMixerRuntime::moveMacro(const std::string& id, size_t index) {
    auto found = std::find(order.begin(), order.end(), id);
    if(found == order.end() || index >= order.size()) return false;
    order.erase(found); order.insert(order.begin() + index, id);
    return true;
}
bool MacroMixerRuntime::setContract(const MacroMixerContract& contract) {
    if(next) { errors = {{"routers", "Finish the transition before editing routers"}}; return false; }
    auto resolved=contract;
    try {
        for(auto& r:resolved.routers) {
            if(r.direction!="Input" && r.direction!="Output") throw std::runtime_error("Direction must be Input or Output");
            MacroMixerMixing::routerModel(r.type);
            if(r.direction=="Input") { r.policy.clear(); r.options=ofJson::object(); continue; }
            const auto& policy=MacroMixerMixing::registry().policy(r.type,r.policy);
            r.policy=policy.id; r.options=policy.options(r.options);
        }
    } catch(const std::exception& e) { errors={{"routers",e.what()}}; return false; }
    std::set<std::string> ids, names;
    if(contract.routers.size() > 64) {
        errors = {{"routers", "Declare at most 64 routers"}}; return false;
    }
    for(const auto& r : contract.routers) {
        ofParameter<float> probe; probe.setName(r.name);
        if(r.id.empty() || !ids.insert(r.id).second || ofTrim(r.name).empty()
           || !names.insert(probe.getEscapedName()).second) {
            errors = {{"routers", "Names and IDs must be nonempty and unique"}}; return false;
        }
    }
    // Removing selected routers only narrows the interface; the source graphs
    // retain their ordinary internal routers and cables. Any other change (a
    // router added, renamed, retyped or turned around) is checked against each
    // source's files, as a preset load does: it stands when every source still
    // has the routers, and is refused with the source's own reason otherwise.
    for(const auto& entry : imports) {
        const auto& old = entry.second->contract().routers;
        bool matches = true;
        for(const auto& r : contract.routers) matches = matches && std::any_of(old.begin(), old.end(),
            [&](const auto& candidate) { return r.id == candidate.id && r.name == candidate.name && r.type == candidate.type && r.direction==candidate.direction; });
        if(matches) continue;
        std::vector<MacroMixerDiagnostic> found;
        if(MacroMixerSource::importFolder(parent, entry.second->source(), resolved, found, entry.second->id(), keptOut.get())) continue;
        // Blocked nodes are reported once the routers have passed: they are
        // the source's own pending question, not this edit's.
        if(!found.empty() && std::all_of(found.begin(), found.end(), [](const auto& e) { return !e.node.empty(); })) continue;
        errors = {{entry.second->name(), "Router edit does not fit this imported Macro: "
            + (found.empty() ? std::string("its folder could not be read") : found.front().message)}};
        return false;
    }
    Inputs inputs;
    for(const auto& r:resolved.routers) if(r.direction=="Input") {
        const auto found=inputValues.find(r.id);
        inputs[r.id]=found!=inputValues.end() && r.type==MacroMixerMixing::valueType(found->second)
            ? found->second : MacroMixerMixing::neutral(r.type);
    }
    if(resolved.routers.empty()) clear();
    const auto rebind = [&](Revision revision) -> Revision {
        auto updated = std::make_shared<MacroMixerRevision>(*revision);
        updated->interface = resolved;
        return updated;
    };
    for(auto& entry : imports) entry.second = rebind(entry.second);
    if(current) current->revision = rebind(current->revision);
    if(pending && pending->revision) pending->revision = rebind(pending->revision);
    for(auto it=processors.begin();it!=processors.end();) {
        const auto old=std::find_if(interface.routers.begin(),interface.routers.end(),[&](const auto& r){return r.id==it->first;});
        const auto retained=std::find_if(resolved.routers.begin(),resolved.routers.end(),[&](const auto& r){return r.id==it->first && old!=interface.routers.end() && r.type==old->type && r.policy==old->policy && r.direction=="Output";});
        if(retained!=resolved.routers.end()) { ++it; continue; }
        if(old!=interface.routers.end()) try { auto empty=MacroMixerMixing::neutral(old->type); it->second.function(empty,empty,1,MacroMixerMixing::registry().policy(old->type,old->policy).options(old->options)); } catch(...) {}
        it=processors.erase(it);
    }
    for(auto it=renderers.begin();it!=renderers.end();)
        if(!ids.count(it->first)) it=renderers.erase(it); else ++it;
    sourceDetailCache.clear(); transitionDetails.clear(); invalidateChecks();
    mixOverrides.clear(); sceneFailed.clear(); // The next scene reads them against the new routers.
    inputValues=std::move(inputs); interface = resolved;
    for(auto it = mixedValues.begin(); it != mixedValues.end();)
        if(!ids.count(it->first)) it = mixedValues.erase(it); else ++it;
    const auto first=std::find_if(interface.routers.begin(),interface.routers.end(),[](const auto& r){return r.direction=="Output";});
    lastValue=first==interface.routers.end() ? 0.f : value(first->id);
    errors.clear(); return true;
}
bool MacroMixerRuntime::setMorphPolicy(const std::string& type,const std::string& id,const ofJson& options) {
    if(next) { errors={{"Morph connections","Finish the transition before editing connection policies"}}; return false; }
    try {
        const auto& policy=MacroMixerMixing::registry().policy(type,id);
        connectionPolicies[type]={policy.id,policy.options(options)};
        sourceDetailCache.clear(); invalidateChecks(); errors.clear(); return true;
    } catch(const std::exception& e) { errors={{"Morph connections",e.what()}}; return false; }
}
bool MacroMixerRuntime::setSourceMorphPolicy(const std::string& id,const std::string& type,const std::string& policyID,const ofJson& options) {
    if(next) { errors={{"Morph connections","Finish the transition before editing connection policies"}}; return false; }
    if(!macro(id)) { errors={{"Morph connections","Unknown Macro ID"}}; return false; }
    try {
        const auto& policy=MacroMixerMixing::registry().policy(type,policyID);
        sourcePolicies[id][type]={policy.id,policy.options(options)};
        sourceDetailCache.clear(); invalidateChecks(id); errors.clear(); return true;
    } catch(const std::exception& e) { errors={{"Morph connections",e.what()}}; return false; }
}
bool MacroMixerRuntime::clearSourceMorphPolicy(const std::string& id,const std::string& type) {
    if(next) { errors={{"Morph connections","Finish the transition before editing connection policies"}}; return false; }
    const auto found=sourcePolicies.find(id);
    if(found!=sourcePolicies.end() && found->second.erase(type) && found->second.empty()) sourcePolicies.erase(found);
    sourceDetailCache.clear(); invalidateChecks(id); errors.clear(); return true;
}
const MacroMixerMorphPolicies& MacroMixerRuntime::sourceMorphPolicies(const std::string& id) const {
    static const MacroMixerMorphPolicies none;
    const auto found=sourcePolicies.find(id);
    return found==sourcePolicies.end() ? none : found->second;
}
MacroMixerMorphPolicies MacroMixerRuntime::morphPoliciesInto(const std::string& id) const {
    auto result=connectionPolicies;
    for(const auto& item:sourceMorphPolicies(id)) result[item.first]=item.second;
    return result;
}
const std::vector<MacroMixerMorphDetail>& MacroMixerRuntime::sourceDetails(const std::string& id) const {
    const auto recorded=transitionDetails.find(id);
    if(recorded!=transitionDetails.end()) return recorded->second;
    const auto found=sourceDetailCache.find(id);
    if(found!=sourceDetailCache.end()) return found->second;
    std::vector<MacroMixerMorphDetail> result;
    if(!current) result.push_back({"live","Graph","Start a source to inspect its morph into this source"});
    else if(inPlaceTarget || next) result.push_back({"live","Graph","Preview is available after the current transition"});
    // (The graph holds the nodes of the morph prepared ahead: not its source's alone.)
    else if(aheadTarget) result.push_back({"live","Graph","Preview is available after the transition being prepared"});
    else {
        auto target=macro(id); std::vector<Diagnostic> diagnostics;
        if(target) target=MacroMixerSource::importFolder(parent,target->source(),interface,diagnostics,id,keptOut.get());
        if(target) {
            result=current->inspectMorph(target,morphPoliciesInto(id),wouldSwapShared(current->revision,target));
            result.insert(result.begin(),{"context",target->name(),"From "+current->revision->name()+" to "+target->name()});
        }
        else for(const auto& error:diagnostics) result.push_back({"fallback",error.node.empty() ? error.file : error.file+" / "+error.node,
            error.node.empty() ? error.message : error.message+" Transition asks whether to keep it out of the graph."});
    }
    return sourceDetailCache.emplace(id,std::move(result)).first->second;
}
void MacroMixerRuntime::invalidateChecks(const std::string& id, bool request) {
    if(id.empty()) { checks.clear(); checkTargets.clear(); }
    else {
        checks.erase(id); checkTargets.erase(id);
        for(auto& into:checks) into.second.erase(id);
    }
    // Only a preset load, an added or removed source and Check Status ask for
    // a check; a request with nothing missing ends at once.
    if(request) { checkRequested=true; checkRequested=originsToCheck()>0; }
}
void MacroMixerRuntime::requestChecks() { invalidateChecks("",true); }
size_t MacroMixerRuntime::originsToCheck() const {
    if(!checkRequested) return 0;
    size_t count=0;
    for(const auto& origin:order) for(const auto& target:order) {
        const auto into=checks.find(target);
        if(target!=origin && (into==checks.end() || !into->second.count(origin))) { ++count; break; }
    }
    return count;
}
bool MacroMixerRuntime::checkNextOrigin() {
    // Loading an origin graph stalls a frame: never while any source plays.
    if(!checkRequested || current || next || pending || preparing || !blocked.empty()) return false;
    for(const auto& originID:order) {
        std::vector<std::string> targets;
        for(const auto& id:order) if(id!=originID && !checks[id].count(originID)) targets.push_back(id);
        if(targets.empty()) continue;
        const auto unchecked=[&](const std::string& location,const std::string& message) {
            for(const auto& id:targets) checks[id][originID]={Compatibility::Unchecked,{{"unchecked",location,message}}};
            return true;
        };
        const auto source=macro(originID);
        std::vector<Diagnostic> diagnostics;
        auto revision=MacroMixerSource::importFolder(parent,source->source(),interface,diagnostics,originID,keptOut.get());
        if(!revision) return unchecked(source->name(),diagnostics.empty() ? "Source could not be read" : diagnostics.front().message);
        checkTargets[originID]=revision;
        // A Global Portal would publish its saved value to the running patch.
        const auto global=MacroMixerSource::globalPortal(revision->sourceDefinition());
        if(!global.empty()) return unchecked(source->name()+" / "+global,"Not checked from here: loading its Global Portal would change the running patch");
        preparing=true;
        std::unique_ptr<Graph> graph=MacroMixerSource::instantiate(parent,revision,diagnostics,inputValues,keptOut,true); // Read just above.
        preparing=false;
        if(!graph) return unchecked(source->name(),diagnostics.empty() ? "Source could not be loaded" : diagnostics.front().message);
        for(const auto& id:targets) {
            auto& target=checkTargets[id];
            if(!target) if(const auto saved=macro(id)) target=MacroMixerSource::importFolder(parent,saved->source(),interface,diagnostics,id,keptOut.get());
            if(!target) { checks[id][originID]={Compatibility::Unchecked,{{"unchecked",macro(id) ? macro(id)->name() : id,"Source could not be read"}}}; continue; }
            Check result{Compatibility::Ok,{}};
            for(auto& detail:graph->inspectMorph(target,morphPoliciesInto(id),wouldSwapShared(graph->revision,target))) {
                const bool whole=detail.kind=="fallback" || detail.kind=="skipped";
                if(!whole && detail.kind!="replaced") continue;
                if(whole) result.level=Compatibility::GraphFallback;
                else if(result.level==Compatibility::Ok) result.level=Compatibility::NodeFallback;
                result.problems.push_back(std::move(detail));
            }
            checks[id][originID]=std::move(result);
        }
        return true;
    }
    checkRequested=false; // Every pair is checked.
    return false;
}
const std::map<std::string,MacroMixerRuntime::Check>& MacroMixerRuntime::checksInto(const std::string& id) const {
    static const std::map<std::string,Check> none;
    const auto found=checks.find(id);
    return found==checks.end() ? none : found->second;
}
MacroMixerRuntime::Compatibility MacroMixerRuntime::worstInto(const std::string& id) const {
    auto worst=Compatibility::Unchecked;
    for(const auto& check:checksInto(id)) worst=std::max(worst,check.second.level);
    return worst;
}
bool MacroMixerRuntime::setInputs(const Inputs& values) {
    try {
        if(values.size()!=inputValues.size()) throw std::runtime_error("Input values do not match the router contract");
        for(const auto& value:values) {
            const auto r=std::find_if(interface.routers.begin(),interface.routers.end(),[&](const auto& r){return r.id==value.first && r.direction=="Input";});
            if(r==interface.routers.end()) throw std::runtime_error("Unknown input router: "+value.first);
            MacroMixerMixing::Registry::validate(r->type,value.second);
        }
        inputValues=values; return true;
    } catch(const std::exception& e) { errors={{"inputs",e.what()}}; return false; }
}
float MacroMixerRuntime::value(const std::string& routerID) const {
    const auto found = mixedValues.find(routerID);
    return found == mixedValues.end() || !std::holds_alternative<float>(found->second) ? 0.f : std::get<float>(found->second);
}
const std::vector<float>& MacroMixerRuntime::vectorValue(const std::string& routerID) const {
    static const std::vector<float> empty{0.f};
    const auto found=mixedValues.find(routerID);
    return found==mixedValues.end() || !std::holds_alternative<std::vector<float>>(found->second)
        ? empty : std::get<std::vector<float>>(found->second);
}
MacroMixerMixing::Value MacroMixerRuntime::outputValue(const std::string& routerID) const {
    const auto router=std::find_if(interface.routers.begin(),interface.routers.end(),[&](const auto& r){return r.id==routerID;});
    if(router==interface.routers.end()) throw std::runtime_error("Unknown router ID: "+routerID);
    const auto found=mixedValues.find(routerID);
    if(found!=mixedValues.end()) {
        // An interface edit can change the type of an inactive retained value.
        if(router->type==MacroMixerMixing::valueType(found->second)) return found->second;
    }
    return MacroMixerMixing::neutral(router->type);
}
MacroMixerMixing::Value MacroMixerRuntime::takeOutput(const std::string& routerID) {
    auto value=outputValue(routerID);
    const auto found=mixedValues.find(routerID);
    if(found!=mixedValues.end() && MacroMixerMixing::valueType(found->second)==std::string(MacroMixerMixing::triggerType))
        found->second=MacroMixerMixing::triggers(0);
    return value;
}
void MacroMixerRuntime::triggerInput(const std::string& routerID) {
    const auto r=std::find_if(interface.routers.begin(),interface.routers.end(),[&](const auto& r) {
        return r.id==routerID && r.direction=="Input" && r.type==MacroMixerMixing::triggerType;
    });
    if(r==interface.routers.end()) return;
    // Like a native Macro pin: every live graph receives the event as it happens.
    // A graph morphing in place is both origin and destination; trigger it once.
    if(current) current->trigger(routerID);
    if(next && next!=current) next->trigger(routerID);
}
bool MacroMixerRuntime::importMacro(const std::string& folder, bool refresh, bool activation) {
    if(next) {
        errors = {{folder,"Import/Refresh is unavailable during a transition; finish it first"}};
        return false;
    }
    if(refresh) { sourceDetailCache.clear(); transitionDetails.clear(); }
    auto previous = importedMacro(folder);
    if(previous && !refresh) { errors.clear(); return true; }
    if(!previous && order.size() >= 128) { errors = {{folder,"Maximum 128 imported macros"}}; return false; }
    preparing = true;
    MacroMixerSource::Revision revision;
    if(activation && previous && MacroMixerSource::stillCurrent(previous,interface,keptOut.get())) {
        // Its files are as they were read: the same revision, nothing read.
        errors.clear(); revision = previous;
    } else {
        MacroMixerProfile::Scope profile("source: import (read and analyse the folder)");
        revision = MacroMixerSource::importFolder(parent,folder,interface,errors,previous ? previous->id() : "",keptOut.get());
    }
    preparing = false;
    if(previous) noteProblem(previous->id());
    if(!revision) { noteBlocked(folder,refresh); return false; }
    sourceDetailCache.clear(); transitionDetails.clear();
    sceneFailed.erase(revision->id()); // Read again: a scene may try it again.
    imports[sourceKey(folder)] = revision;
    if(!previous) order.push_back(revision->id());
    // A new source is checked (once it is in the order, so its pairs count); a
    // read that changed what the check saw (every activation reads its source
    // again) only drops the stale results.
    if(!previous) invalidateChecks(revision->id(),true);
    else if(const auto read=checkTargets.find(revision->id());read!=checkTargets.end() && read->second!=revision && read->second->sourceDefinition()!=revision->sourceDefinition())
        invalidateChecks(revision->id());
    return true;
}

void MacroMixerRuntime::noteBlocked(const std::string& folder, bool refresh) {
    std::vector<Diagnostic> nodes;
    for(const auto& error:errors) if(!error.node.empty()) nodes.push_back(error);
    if(nodes.empty()) return;
    blocked=std::move(nodes); blockedRequest.reset();
    blockedImport=folder; blockedRefresh=refresh;
}
bool MacroMixerRuntime::keepOutOfGraph(const std::string& folder, const std::string& node) {
    if(folder.empty() || node.empty()) return false;
    keptOut->insert({folder,node});
    blocked.erase(std::remove_if(blocked.begin(),blocked.end(),[&](const auto& b) { return b.file==folder && b.node==node; }),blocked.end());
    sourceDetailCache.clear(); invalidateChecks(); sceneFailed.clear();
    if(!blocked.empty()) return true;
    errors.clear();
    if(blockedRequest) {
        // Keep a newer request; otherwise retry the blocked activation on update.
        if(!pending) pending=std::move(blockedRequest);
        blockedRequest.reset(); blockedImport.clear();
        return true;
    }
    if(blockedImport.empty()) return true;
    const auto folderToImport=std::move(blockedImport); blockedImport.clear();
    return importMacro(folderToImport,blockedRefresh);
}
void MacroMixerRuntime::cancelBlocked() {
    blocked.clear(); blockedRequest.reset(); blockedImport.clear();
}
bool MacroMixerRuntime::restoreKeptOutNode(const std::string& folder, const std::string& node) {
    if(!keptOut->erase({folder,node})) return false;
    sourceDetailCache.clear(); invalidateChecks(); sceneFailed.clear(); return true;
}

ofJson MacroMixerRuntime::saveState() const {
    const auto policiesJson=[](const MacroMixerMorphPolicies& items) {
        auto result=ofJson::object();
        for(const auto& item:items) result[item.first]={{"policy",item.second.policy},{"options",item.second.options}};
        return result;
    };
    ofJson routers = ofJson::array(), entries = ofJson::array(), inputs=ofJson::object(), policies=policiesJson(connectionPolicies);
    for(const auto& r : interface.routers)
        routers.push_back({{"id", r.id}, {"name", r.name}, {"type", r.type}, {"policy",r.policy}, {"options",r.options}, {"direction",r.direction}});
    for(const auto& item:inputValues) inputs[item.first]=MacroMixerMixing::toJson(item.second);
    for(const auto& revision : macros()) {
        ofJson entry{{"id", revision->id()}, {"name", revision->name()}, {"source", savedFolder(revision->source())}};
        const auto& own=sourceMorphPolicies(revision->id());
        if(!own.empty()) entry["morphPolicies"]=policiesJson(own);
        const auto& open=openWindows(revision->id());
        if(!open.empty()) entry["windows"]=ofJson(std::vector<std::string>(open.begin(),open.end()));
        entries.push_back(std::move(entry));
    }
    auto keptOutNodes=ofJson::array();
    for(const auto& node:*keptOut) keptOutNodes.push_back({{"folder",savedFolder(node.first)},{"node",node.second}});
    // A scene's playback is its caller's playhead, not saved state.
    const auto playback = sceneMode ? nullptr : inPlaceTarget ? inPlaceTarget : next ? next->revision : current ? current->revision
        : pending ? pending->revision : nullptr;
    return {{"version", 1}, {"routers", routers}, {"macros", entries}, {"inputs",inputs}, {"morphPolicies",policies},
        {"playback", playback ? ofJson(playback->id()) : ofJson(nullptr)},
        {"morph", sceneMode ? false : next ? nextMorph : current ? currentMorph : pending ? pending->morph : false},
        {"keptOutNodes", keptOutNodes}};
}

bool MacroMixerRuntime::restoreState(const ofJson& saved) {
    if(next) {
        errors = {{"MacroMixer", "Clear playback before restoring during a fade"}};
        return false;
    }
    // Restore the reference list even when folders are unavailable, so users
    // can inspect/recover it. The requested playback is loaded on update and may
    // fail independently when the Macro source is unavailable.
    try {
        auto require = [](bool valid, const std::string& message) {
            if(!valid) throw std::runtime_error(message);
        };
        require(saved.is_object(), "Invalid MacroMixer state");
        const auto version = saved.at("version");
        require(version == 1, "Unsupported MacroMixer state version");
        const auto& routers = saved.at("routers");
        require(routers.is_array() && routers.size() <= 64, "Invalid saved router list");
        MacroMixerContract contract; contract.routers.clear();
        for(const auto& r : routers) {
            MacroMixerContract::Router item{r.at("id").get<std::string>(),r.at("name").get<std::string>(),r.at("type").get<std::string>()};
            item.direction=r.at("direction").get<std::string>();
            require(item.direction=="Input" || item.direction=="Output","Invalid saved router direction");
            item.policy=r.at("policy").get<std::string>(); item.options=r.at("options");
            if(item.direction=="Output") require(!item.policy.empty(),"Missing saved mixing policy");
            else require(item.policy.empty() && item.options.is_object() && item.options.empty(),"Input routers do not have mixing policies");
            contract.routers.push_back(std::move(item));
        }
        MacroMixerRuntime staged(parent);
        const bool savedMorph = saved.value("morph",false);
        if(saved.contains("morphPolicies")) {
            const auto& policies=saved.at("morphPolicies");
            require(policies.is_object() && policies.size()<=128,"Invalid saved morph connection policies");
            for(auto item=policies.begin();item!=policies.end();++item) {
                if(!staged.setMorphPolicy(item.key(),item.value().at("policy").get<std::string>(),item.value().at("options"))) {
                    errors=staged.diagnostics(); return false;
                }
            }
        }
        if(!staged.setContract(contract)) { errors = staged.diagnostics(); return false; }
        {
            const auto& inputs=saved.at("inputs");
            require(inputs.is_object() && inputs.size()==staged.inputValues.size(),"Invalid saved inputs");
            for(const auto& router:staged.interface.routers) if(router.direction=="Input")
                staged.inputValues[router.id]=inputFromJson(router.type,inputs.at(router.id));
        }
        const auto& entries = saved.at("macros");
        require(entries.is_array() && entries.size() <= 128, "Invalid saved Macro list");
        for(const auto& entry : entries) {
            auto reference = std::shared_ptr<MacroMixerRevision>(new MacroMixerRevision);
            reference->macroID = entry.at("id").get<std::string>();
            reference->displayName = entry.at("name").get<std::string>();
            const auto path = loadedFolder(entry.at("source").get<std::string>());
            require(!reference->macroID.empty() && !reference->displayName.empty(), "Missing Macro ID or name");
            require(!path.empty(), "Missing source folder");
            reference->sourcePath = sourceKey(path);
            reference->interface = contract;
            require(!staged.macro(reference->id()) && !staged.imports.count(reference->source()), "Duplicate saved Macro ID or source");
            staged.imports.emplace(reference->source(), reference);
            staged.order.push_back(reference->id());
            if(entry.contains("morphPolicies")) { // Older states have none.
                const auto& policies=entry.at("morphPolicies");
                require(policies.is_object() && policies.size()<=128,"Invalid saved source morph policies");
                for(auto item=policies.begin();item!=policies.end();++item)
                    if(!staged.setSourceMorphPolicy(reference->id(),item.key(),item.value().at("policy").get<std::string>(),item.value().at("options"))) {
                        errors=staged.diagnostics(); return false;
                    }
            }
            if(entry.contains("windows")) { // Older states have none.
                const auto& open=entry.at("windows");
                require(open.is_array() && open.size()<=4096,"Invalid saved source windows");
                for(const auto& key:open) {
                    require(key.is_string() && !key.get<std::string>().empty(),"Invalid saved source window");
                    staged.windows[reference->id()].insert(key.get<std::string>());
                }
            }
        }
        MacroMixerExclusions keptOutNodes; // Older states have none.
        if(saved.contains("keptOutNodes")) {
            const auto& nodes=saved.at("keptOutNodes");
            require(nodes.is_array() && nodes.size()<=4096,"Invalid saved kept-out nodes");
            for(const auto& node:nodes) {
                const auto folder=loadedFolder(node.at("folder").get<std::string>()), key=node.at("node").get<std::string>();
                require(!folder.empty() && !key.empty(),"Invalid saved kept-out node");
                keptOutNodes.insert({folder,key});
            }
        }
        // (Absent as null: a host that drops null values from what it stores loses the key.)
        const ofJson playback = saved.contains("playback") ? saved["playback"] : ofJson(nullptr);
        if(!playback.is_null()) {
            const auto id = playback.get<std::string>();
            auto reference = staged.macro(id);
            require(bool(reference), "Playback target does not belong to a saved Macro");
            staged.pending = std::make_unique<Request>(Request{reference->source(), reference, 0, 0, savedMorph});
        }
        clear();
        interface = std::move(staged.interface);
        inputValues=std::move(staged.inputValues);
        connectionPolicies=std::move(staged.connectionPolicies);
        sourcePolicies=std::move(staged.sourcePolicies); problems.clear();
        windows=std::move(staged.windows);
        imports = std::move(staged.imports); order = std::move(staged.order);
        pending = std::move(staged.pending);
        *keptOut = std::move(keptOutNodes);
        invalidateChecks("",true);
        return true;
    } catch(const std::exception& e) {
        errors = {{"MacroMixer", e.what()}}; return false;
    }
}

float MacroMixerRuntime::shape(float t, float power) {
    t = std::max(0.f, std::min(1.f, t));
    if(t == 0 || t == 1 || power == 0) return t;
    // Same bi-pow mapping as MacroMorphEngine::customPow.
    float v = t * 2.f - 1.f;
    const float k1 = 2.f * power * 0.99999f;
    const float k2 = k1 / ((-power * 0.999999f) + 1.f);
    return (v * (k2 + 1.f) / (k2 * std::abs(v) + 1.f) + 1.f) * 0.5f;
}

void MacroMixerRuntime::request(const std::string& folder, float ms, float power, bool morph) {
    // A scene decides what plays (present) until clear().
    if(sceneMode) { errors = {{"macro", "Requests are unavailable while a timeline drives this mixer"}}; return; }
    pending = std::make_unique<Request>(Request{folder, importedMacro(folder),
        std::isfinite(ms) ? std::max(0.f, ms) : 0.f,
        std::isfinite(power) ? std::max(-1.f, std::min(1.f, power)) : 0.f, morph});
}
void MacroMixerRuntime::requestMacro(const std::string& id, float ms, float power, bool morph) {
    auto revision = macro(id);
    if(!revision) { errors = {{"macro", "Choose an imported Macro"}}; return; }
    request(revision->source(), ms, power, morph);
}

static bool sameMorphPolicies(const MacroMixerMorphPolicies& a, const MacroMixerMorphPolicies& b) {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](const auto& x,const auto& y) {
        return x.first==y.first && x.second.policy==y.second.policy && x.second.options==y.second.options;
    });
}
std::string MacroMixerRuntime::sceneStatus() const {
    if(!sceneMode) return "";
    if(!sceneNote.empty()) return sceneNote;
    if(next && !sceneFlowing) return "Waiting for the audio backend";
    if(!current) return "Empty";
    return next ? current->revision->name()+" -> "+next->revision->name() : current->revision->name();
}
void MacroMixerRuntime::noteSceneFailure() {
    // A scene would load a failed destination again every frame: remember it.
    if(sceneMode && next && !errors.empty()) sceneFailed[next->revision->id()]=errors.front().message;
}
std::shared_ptr<MacroMixerRuntime::Graph> MacroMixerRuntime::buildSceneGraph(const std::string& id) {
    // Called with no destination set, as an import requires.
    std::shared_ptr<Graph> graph;
    try {
        const auto known=macro(id);
        if(!known) { errors={{"scene","Unknown source: "+id}}; sceneFailed[id]="Unknown source"; return nullptr; }
        const auto folder=known->source();
        // Every activation reads its source again when its files changed, as a request does.
        if(!importMacro(folder,true,true)) {
            sceneFailed[id]=errors.empty() ? std::string("Source could not be read") : errors.front().message; return nullptr;
        }
        preparing=true;
        {
            MacroMixerProfile::Scope profile("graph: instantiate");
            graph=MacroMixerSource::instantiate(parent,importedMacro(folder),errors,inputValues,keptOut,true); // Read just above.
        }
        preparing=false;
        if(!graph) sceneFailed[id]=errors.empty() ? std::string("Source could not be loaded") : errors.front().message;
    } catch(const std::exception& e) {
        preparing=false; graph.reset(); errors={{"scene",e.what()}}; sceneFailed[id]=e.what();
    }
    return graph;
}
void MacroMixerRuntime::prepareSceneMorph(const MacroMixerSource::MorphSnapshot& start, const MacroMixerMorphPolicies& policies, float logBlend) {
    MacroMixerProfile::Scope profile("two graphs: prepare the control morph");
    const auto id=next->revision->id();
    try {
        next->prepareMorph(start,current.get(),policies,logBlend);
        sceneMorphPolicies=policies; sceneLogBlend=logBlend;
        std::vector<MacroMixerMorphDetail> details;
        details.push_back({"context",next->revision->name(),"From "+current->revision->name()+" to "+next->revision->name()});
        details.push_back({"live","Graph","The destination's controls morph on a second graph while the router outputs crossfade"});
        transitionDetails[id]=std::move(details); audioDetailsID=id;
    } catch(const std::exception& e) {
        errors={{"morph",e.what()}}; sceneFailed[id]=e.what();
        next->cancelMorph(); next.reset();
    }
}
void MacroMixerRuntime::present(const MacroMixerScene& scene) {
    // Logs where the time went when this call took 5 ms or more (a source
    // read, a graph built, a morph prepared), then the update and the draw
    // that follow it. See MacroMixerProfile.h.
    MacroMixerProfile::Session timing("present",[&] {
        const auto name=[&](const std::string& id) { const auto source=macro(id); return source ? source->name() : id; };
        if(scene.origin.empty()) return std::string("(nothing)");
        if(scene.target.empty() || scene.target==scene.origin)
            return name(scene.origin)+(scene.upcoming.empty() || scene.upcoming==scene.origin ? "" : ", preparing "+name(scene.upcoming)+" ahead");
        const std::string how=!scene.morph ? "Mix" : scene.inPlace ? "Morph, in place asked" : "Morph";
        return name(scene.origin)+" -> "+name(scene.target)+" ("+how+")";
    });
    timing.followUp();
    // The scene takes over from requests: a queued one is dropped. A morph in
    // place (a request's, or the scene's own) goes on only while the scene
    // still names its two sources; it ends below otherwise.
    pending.reset(); blockedRequest.reset(); finishRequested=false;
    sceneMode=true; sceneNote.clear(); sceneSettled=true;
    currentMorph=false; // Mix policies shape a scene's outputs throughout.
    const std::string origin=scene.origin;
    // A source overlapping itself is a continuation, not a transition.
    const std::string target=origin.empty() || scene.target==origin ? std::string() : scene.target;
    // The origin alone, with a Morph in place coming up: prepared ahead.
    const std::string upcoming=origin.empty() || !target.empty() || scene.upcoming==origin ? std::string() : scene.upcoming;
    sceneProgress=std::isfinite(scene.progress) ? std::max(0.f,std::min(1.f,scene.progress)) : 0.f;
    for(auto it=sceneFailed.begin();it!=sceneFailed.end();) {
        if(it->first!=origin && it->first!=target) it=sceneFailed.erase(it); else ++it;
    }
    const auto unready=[&](const std::string& note) { if(sceneNote.empty()) sceneNote=note; sceneSettled=false; };
    const auto failure=[&](const std::string& id) {
        const auto source=macro(id);
        unready((source ? source->name() : id)+": "+sceneFailed[id]);
    };
    try {
        std::map<std::string,MacroMixerMorphPolicy> overrides;
        for(const auto& r:interface.routers) {
            const auto found=scene.routerOverrides.find(r.id);
            if(found==scene.routerOverrides.end() || r.direction!="Output" || found->second.policy.empty()) continue;
            try {
                const auto& policy=MacroMixerMixing::registry().policy(r.type,found->second.policy);
                overrides[r.id]={policy.id,policy.options(found->second.options)};
            } catch(const std::exception& e) { errors={{"routers",r.name+": "+e.what()}}; } // The contract's policy mixes it.
        }
        mixOverrides=std::move(overrides);
        if(origin.empty()) { if(current || next) releasePlayback(); return; }
        const bool morph=scene.morph && !target.empty();
        MacroMixerMorphPolicies policies; float logBlend=1;
        if(morph || !upcoming.empty()) {
            policies=morphPoliciesInto(morph ? target : upcoming);
            for(const auto& item:scene.morphPolicies) {
                try {
                    const auto& policy=MacroMixerMixing::registry().policy(item.first,item.second.policy);
                    policies[item.first]={policy.id,policy.options(item.second.options)};
                } catch(const std::exception& e) { errors={{"Morph connections",e.what()}}; }
            }
            logBlend=std::isfinite(scene.logBlend) ? std::max(0.f,std::min(1.f,scene.logBlend)) : 1.f;
        }
        // What was prepared ahead stays only for the scene it was meant for:
        // the same origin alone with the same morph coming up, that morph
        // beginning, or the scene moving on to its source with no overlap
        // (switched in place below). Anything else rolls it back, before
        // any graph changes.
        if(aheadRefused!=upcoming) aheadRefused.clear();
        if(aheadTarget) {
            // (Its source read again since, or removed, is another source.)
            const bool held=current && !next && current->morphAheadState()!=Graph::MorphAhead::None
                && macro(aheadTarget->id())==aheadTarget;
            const bool meant=held && (origin==aheadTarget->id()
                || (currentID()==origin && logBlend==aheadLogBlend && sameMorphPolicies(policies,aheadPolicies)
                    && (upcoming==aheadTarget->id() || (morph && scene.inPlace && target==aheadTarget->id()))));
            if(!meant) dropAhead();
        }
        // A morph in place ends on its destination (commit) or back on its origin (cancel).
        const auto endInPlace=[&](bool commit) {
            MacroMixerProfile::Scope profile(commit ? "in place: commit" : "in place: cancel");
            if(commit) {
                {
                    MacroMixerProfile::Scope part("commit: controls on the destination's values");
                    next->setMorphProgress(1);
                }
                next->commitMorph();
                MacroMixerProfile::Scope part("commit: the graph takes the destination's source");
                current->adopt(inPlaceTarget);
            } else next->cancelMorph();
            next.reset(); inPlaceTarget.reset(); nextMorph=false;
            sourceDetailCache.clear(); sceneOutputsReady=false;
        };
        // The scene moved on to the source prepared ahead, with no overlap (a
        // hard switch between two clips, a loop's wrap, a seek past the
        // overlap): the running graph becomes that source instead of a new
        // graph being built. Its kept nodes run on (a new graph's would start
        // afresh). The morph starts in this call and stands at its end at
        // once: the update that follows puts every control on the
        // destination's value, with no glide and no timeline blend, and the
        // next call, the scene still on this source, commits it as it does a
        // morph whose overlap ended. Two frames share the work.
        if(aheadTarget && origin==aheadTarget->id()) {
            auto revision=std::move(aheadTarget); aheadTarget.reset();
            std::vector<MacroMixerMorphDetail> details;
            bool started=false;
            preparing=true;
            {
                MacroMixerProfile::Scope profile("in place: switch to the source prepared ahead");
                started=current->continueMorphAhead(std::numeric_limits<double>::infinity())==Graph::MorphAhead::Staged
                    && current->startMorphAhead(&details,true);
                if(!started) {
                    logAheadRefused(revision->name(),current->morphFallbackReason);
                    current->dropMorphAhead();
                }
            }
            preparing=false;
            if(started) {
                const bool bridged=std::any_of(interface.routers.begin(),interface.routers.end(),[&](const auto& r) {
                    return r.direction=="Output" && bool(MacroMixerMixing::registry().policy(r.type,mixPolicy(r)).createProcessor);
                });
                next=current; inPlaceTarget=revision; nextMorph=true;
                nextMorphReady=next->morphConnectionsReady(); fadeRunning=false;
                // At its end already, whatever the scene's progress says (it
                // names no target) and whether or not a backend is ready.
                durationMs=0; biPow=0; sceneProgress=1; heldProgress=1; mixedProgress=1;
                sceneFlowing=!bridged;
                sceneMorphPolicies=aheadPolicies; sceneLogBlend=aheadLogBlend;
                audioMove.clear(); audioNoted=false;
                details.insert(details.begin(),{"context",revision->name(),"From "+current->revision->name()+" to "+revision->name()});
                details.push_back({"live","Graph","The origin's graph became the destination at once, in place (a hard switch)"});
                transitionDetails[revision->id()]=std::move(details); audioDetailsID=revision->id();
                inPlaceNote.clear();
                return;
            }
            // (Refused: the source is built below, as it always was.)
        }
        if(inPlaceTarget) {
            // The same two sources, still to morph in place with the same
            // settings: only the progress moves (either way).
            if(currentID()==origin && inPlaceTarget->id()==target && morph && scene.inPlace
               && logBlend==sceneLogBlend && sameMorphPolicies(policies,sceneMorphPolicies)) return;
            // The scene moved on to the destination: it stays, on this graph.
            // Anything else (back to the origin, other sources, Mix, other
            // settings) puts the origin back first.
            endInPlace(origin==inPlaceTarget->id());
        }
        if(current && currentID()==origin && (next ? next->revision->id() : std::string())==target) {
            // The same graphs. Mix/Morph or the morph's policies edited inside
            // the overlap: the destination's controls go back to their own
            // values and the morph is prepared again.
            if(next && (nextMorph!=morph || (morph && (logBlend!=sceneLogBlend || !sameMorphPolicies(policies,sceneMorphPolicies))))) {
                if(nextMorph) { next->setMorphProgress(1); next->commitMorph(); }
                nextMorph=morph;
                if(morph) { prepareSceneMorph(current->captureMorphValues(),policies,logBlend); if(!next) failure(target); }
            }
            if(!next || !nextMorph || !scene.inPlace) inPlaceNote.clear();
            // The origin alone: the next steps of the morph coming up.
            if(!next && !upcoming.empty()) prepareAhead(upcoming,policies,logBlend);
            return;
        }
        inPlaceNote.clear();
        const bool hadGraphs=current || next;
        auto a=std::move(current), b=std::move(next);
        const bool hadNext=bool(b), bMorphing=b && nextMorph;
        std::shared_ptr<Graph> first, second; bool firstWasNext=false, secondWasNext=false;
        if(a && a->revision->id()==origin) first=std::move(a);
        else if(b && b->revision->id()==origin) { first=std::move(b); firstWasNext=true; }
        if(!target.empty()) {
            if(a && a->revision->id()==target) second=std::move(a);
            else if(b && b->revision->id()==target) { second=std::move(b); secondWasNext=true; }
        }
        // Cancel: a destination the scene left behind goes, with its morph.
        if(b && bMorphing) b->cancelMorph();
        {
            MacroMixerProfile::Scope profile("release the graphs the scene left");
            b.reset(); a.reset();
        }
        nextMorph=false;
        // Commit: the destination is now the origin, on its own values.
        if(first && firstWasNext && bMorphing) { first->setMorphProgress(1); first->commitMorph(); }
        // A destination kept for another origin starts again from its own values.
        if(second && secondWasNext && bMorphing) { second->setMorphProgress(1); second->commitMorph(); }
        const bool originChanged=!first || firstWasNext;
        if(!first && !sceneFailed.count(origin)) first=buildSceneGraph(origin);
        if(!first) { // Nothing plays without its origin.
            second.reset();
            if(hadGraphs) releasePlayback();
            failure(origin); return;
        }
        current=std::move(first);
        if(originChanged || hadNext) { sceneOutputsReady=false; sourceDetailCache.clear(); }
        if(target.empty()) return;
        const bool bridged=std::any_of(interface.routers.begin(),interface.routers.end(),[&](const auto& r) {
            return r.direction=="Output" && bool(MacroMixerMixing::registry().policy(r.type,mixPolicy(r)).createProcessor);
        });
        bool built=false, inPlaceRefused=false; MacroMixerSource::MorphSnapshot start;
        if(!second) {
            if(sceneFailed.count(target)) failure(target);
            // As a request waits: the origin plays alone, backends ready, before a destination loads.
            else if(bridged && !sceneOutputsReady) unready("Waiting for the audio backend");
            else {
                // A morph asked to run in place: on the origin's graph when
                // the two sources allow it, as a request's does.
                if(morph && scene.inPlace) {
                    Revision revision;
                    std::vector<MacroMixerMorphDetail> details;
                    bool reuse=false;
                    if(aheadTarget) {
                        // Prepared ahead for this very morph (see above):
                        // what is left of it is made now, then it starts.
                        revision=std::move(aheadTarget); aheadTarget.reset();
                        preparing=true;
                        {
                            MacroMixerProfile::Scope profile("in place: start the morph prepared ahead");
                            reuse=current->continueMorphAhead(std::numeric_limits<double>::infinity())==Graph::MorphAhead::Staged
                                && current->startMorphAhead(&details);
                            if(!reuse) current->dropMorphAhead();
                        }
                        preparing=false;
                    } else {
                        const auto known=macro(target);
                        if(known && importMacro(known->source(),true,true)) revision=importedMacro(known->source());
                        if(revision) {
                            preparing=true;
                            {
                                MacroMixerProfile::Scope profile("in place: placement");
                                preparePlacement(*current->placement,current->revision,revision,true);
                            }
                            {
                                MacroMixerProfile::Scope profile("in place: prepare the morph");
                                reuse=current->prepareMorphInPlace(revision,policies,&details,logBlend);
                            }
                            preparing=false;
                        }
                    }
                    if(revision) {
                        if(reuse) {
                            next=current; inPlaceTarget=revision; nextMorph=true;
                            nextMorphReady=next->morphConnectionsReady(); fadeRunning=false;
                            durationMs=0; biPow=0; heldProgress=0; mixedProgress=0;
                            sceneFlowing=!bridged;
                            sceneMorphPolicies=policies; sceneLogBlend=logBlend;
                            audioMove.clear(); audioNoted=false;
                            details.insert(details.begin(),{"context",revision->name(),"From "+current->revision->name()+" to "+revision->name()});
                            details.push_back({"live","Graph","The origin's graph morphs in place into the destination"});
                            transitionDetails[revision->id()]=std::move(details); audioDetailsID=revision->id();
                            return;
                        }
                        inPlaceNote=current->morphFallbackReason.empty() ? std::string("incompatible structure or configuration")
                                                                         : current->morphFallbackReason;
                    } else inPlaceNote="the destination could not be read";
                    inPlaceRefused=true;
                }
                if(morph) start=current->captureMorphValues();
                second=buildSceneGraph(target); built=true;
                if(!second) failure(target);
            }
        } else {
            if(morph) start=current->captureMorphValues();
            // (Asked in place, but the destination is live already: the
            // overlap was entered from it.)
            if(morph && scene.inPlace) inPlaceNote="the destination was already playing";
        }
        if(!second) return;
        next=std::move(second); nextMorph=morph; nextMorphReady=true; fadeRunning=false;
        durationMs=0; biPow=0; heldProgress=0; mixedProgress=0;
        sceneFlowing=!bridged; // A backend acknowledges the pair before any progress applies.
        audioMove.clear(); audioNoted=false; audioDetailsID.clear();
        if(built) preparePlacement(*next->placement,current->revision,next->revision,false);
        if(morph) { prepareSceneMorph(start,policies,logBlend); if(!next) failure(target); }
        // Asked in place and refused by the sources: a graph fallback, in this transition's Details.
        if(next && morph && inPlaceRefused) transitionDetails[target].push_back({"fallback","Graph","Not in place: "+inPlaceNote});
    } catch(const std::exception& e) {
        preparing=false; errors={{"scene",e.what()}};
        dropAhead();
        // (A morph in place that failed half way: the graph is let go below or by the next scene.)
        if(inPlaceTarget) { try { next->cancelMorph(); } catch(...) {} next.reset(); inPlaceTarget.reset(); nextMorph=false; }
        if(!origin.empty()) sceneFailed[origin]=e.what();
        if(!target.empty()) sceneFailed[target]=e.what();
        if(!current && !next) releasePlayback();
        unready(e.what());
    }
}

void MacroMixerRuntime::dropAhead() {
    if(!aheadTarget) return;
    MacroMixerProfile::Scope profile("ahead: roll back what was prepared");
    aheadTarget.reset();
    try { if(current) current->dropMorphAhead(); } catch(...) {}
}
void MacroMixerRuntime::prepareAhead(const std::string& id,const MacroMixerMorphPolicies& policies,float logBlend) {
    // What a frame may spend on it. One step that takes longer still runs
    // whole (aligning a large graph); the node steps stop between two nodes.
    static const double budgetMs=4.0;
    if(!current || next || aheadRefused==id) return;
    try {
        if(!aheadTarget) {
            if(sceneFailed.count(id)) return;
            // As a destination waits: the origin plays alone, backends ready, first.
            const bool bridged=std::any_of(interface.routers.begin(),interface.routers.end(),[&](const auto& r) {
                return r.direction=="Output" && bool(MacroMixerMixing::registry().policy(r.type,mixPolicy(r)).createProcessor);
            });
            if(bridged && !sceneOutputsReady) return;
            // Unchanged files: the revision it has, with nothing else touched
            // (a read clears the Details of the transition still shown).
            const auto known=macro(id);
            Revision revision;
            if(known && MacroMixerSource::stillCurrent(known,interface,keptOut.get())) revision=known;
            else if(known && importMacro(known->source(),true,true)) revision=importedMacro(known->source());
            if(!revision) { aheadRefused=id; logAheadRefused(known ? known->name() : id,"the source could not be read"); return; }
            {
                MacroMixerProfile::Scope profile("in place: placement");
                preparePlacement(*current->placement,current->revision,revision,true);
            }
            current->beginMorphAhead(revision,policies,true,logBlend);
            aheadTarget=revision; aheadPolicies=policies; aheadLogBlend=logBlend;
        }
        MacroMixerProfile::Scope profile("ahead: prepare the next morph in place");
        if(current->continueMorphAhead(budgetMs)==Graph::MorphAhead::Failed) {
            // Its overlap tries again, and falls back as it always did.
            logAheadRefused(aheadTarget->name(),current->morphFallbackReason);
            aheadRefused=id; aheadTarget.reset(); current->dropMorphAhead();
        }
    } catch(const std::exception& e) {
        const auto known=macro(id);
        logAheadRefused(known ? known->name() : id,e.what());
        errors={{"scene",e.what()}}; aheadRefused=id; dropAhead();
    }
}

void MacroMixerRuntime::update() {
    MacroMixerProfile::Session profile("first update after it",nullptr,0.0,MacroMixerProfile::takeFollowUpdate());
    updateWithClock([] { return double(ofGetElapsedTimeMillis()); });
    enforceWindows();
}
void MacroMixerRuntime::update(double nowMs) {
    MacroMixerProfile::Session profile("first update after it",nullptr,0.0,MacroMixerProfile::takeFollowUpdate());
    updateWithClock([nowMs] { return nowMs; });
    enforceWindows();
}

bool MacroMixerRuntime::showsWindows(const std::string& id) const {
    return !id.empty() && (id==currentID() || (next && id==destinationID()));
}
const std::set<std::string>& MacroMixerRuntime::openWindows(const std::string& id) const {
    static const std::set<std::string> none;
    const auto found=windows.find(id); return found==windows.end() ? none : found->second;
}
bool MacroMixerRuntime::setSourceWindow(const std::string& id, const std::string& key, bool open) {
    if(!macro(id) || key.empty()) { errors={{"macro","Unknown Macro ID or window"}}; return false; }
    if(open) windows[id].insert(key);
    else if(auto found=windows.find(id); found!=windows.end()) { found->second.erase(key); if(found->second.empty()) windows.erase(found); }
    return true;
}
std::vector<MacroMixerRuntime::SourceWindow> MacroMixerRuntime::sourceWindows(const std::string& id) const {
    std::vector<SourceWindow> result;
    if(!showsWindows(id)) return result;
    const auto& graph=next && id==destinationID() ? next : current; // In place, the same graph.
    const auto& open=openWindows(id);
    std::vector<LiveWindow> live; collectWindows(*graph->container,"",live);
    for(const auto& window:live) result.push_back({window.key,window.title,open.count(window.key)!=0});
    return result;
}
void MacroMixerRuntime::forEachSourceWindow(const SourceWindowVisitor& visit) const {
    // In place, one graph plays both sources until completion: a window
    // belongs to the destination unless only the origin opened it, so the
    // windows that stay keep their name when the origin's close.
    const bool inPlace=next && next==current;
    for(const auto* graph:{current.get(),next==current ? nullptr : next.get()}) {
        if(!graph) continue;
        const auto own=!inPlace && graph==next.get() ? destinationID() : currentID();
        const auto later=inPlace ? destinationID() : own;
        const auto& mine=openWindows(own); const auto& kept=openWindows(later);
        std::vector<LiveWindow> live; collectWindows(*graph->container,"",live);
        for(auto& window:live) {
            const bool toLater=inPlace && (kept.count(window.key) || !mine.count(window.key));
            visit(window,mine.count(window.key) || kept.count(window.key),toLater ? later : own,toLater ? inPlaceTarget : graph->revision);
        }
    }
}
void MacroMixerRuntime::enforceWindows() {
    // Closes apply after the visit: an emptied source's set is erased while it reads them.
    std::vector<std::pair<std::string,std::string>> closed; // (source, key)
    std::set<std::pair<std::string,std::string>> live; // Timelines of the playing graphs.
    const bool inPlace=next && next==current;
    const auto from=currentID(),to=inPlace ? destinationID() : "";
    forEachSourceWindow([&](LiveWindow& window,bool want,const std::string& owner,const Revision& revision) {
        const auto nested=window.prefix.empty() ? "" : " / "+window.prefix.substr(0,window.prefix.size()-3);
        window.setHost((revision ? revision->name() : "MacroMixer")+nested);
        if(!window.timeline.first.empty()) {
            live.insert(window.timeline);
            // Closed with its own button, in the Timeline window (drawn outside
            // the mixer's draw): one this mixer opened that is gone unticks.
            if(want && !window.isOpen() && hostedTimelines.count(window.timeline)) {
                hostedTimelines.erase(window.timeline);
                for(const auto& id:inPlace ? std::vector<std::string>{from,to} : std::vector<std::string>{owner})
                    if(openWindows(id).count(window.key)) closed.emplace_back(id,window.key);
                return;
            }
            if(want) hostedTimelines.insert(window.timeline); else hostedTimelines.erase(window.timeline);
        }
        if(window.isOpen()!=want) window.setOpen(want);
    });
    for(const auto& entry:closed) setSourceWindow(entry.first,entry.second,false);
    // A graph released, or a timeline gone from a graph (a morph in place into
    // a source without it): its window goes too.
    auto* automation=parent.getAutomationExtension();
    for(auto it=hostedTimelines.begin();it!=hostedTimelines.end();) {
        if(live.count(*it)) { ++it; continue; }
        if(automation) automation->setTimelineWindowOpen(it->first,it->second,false,"");
        it=hostedTimelines.erase(it);
    }
}
void MacroMixerRuntime::closeHostedTimelines() {
    auto* automation=parent.getAutomationExtension();
    if(automation) for(const auto& timeline:hostedTimelines) automation->setTimelineWindowOpen(timeline.first,timeline.second,false,"");
    hostedTimelines.clear();
}
void MacroMixerRuntime::adoptWindows() {
    // Only a node's own window or a panel changes during a draw (its close
    // button): recalls, morphs and loads write it in update, which enforce
    // undoes. Timeline windows close outside this draw: enforce adopts those.
    // Closes apply after the visit: an emptied source's set is erased while it reads them.
    std::vector<std::pair<std::string,std::string>> closed; // (source, key)
    const bool inPlace=next && next==current;
    const auto from=currentID(),to=inPlace ? destinationID() : "";
    forEachSourceWindow([&](LiveWindow& window,bool want,const std::string& owner,const Revision&) {
        if(!window.timeline.first.empty() || window.isOpen()==want || owner.empty()) return;
        if(window.isOpen()) { setSourceWindow(owner,window.key,true); return; }
        // Closed: in place, neither source keeps it open; two graphs share no window.
        for(const auto& id:inPlace ? std::vector<std::string>{from,to} : std::vector<std::string>{owner})
            if(openWindows(id).count(window.key)) closed.emplace_back(id,window.key);
    });
    for(const auto& entry:closed) setSourceWindow(entry.first,entry.second,false);
}
void MacroMixerRuntime::updateWithClock(const std::function<double()>& clock) {
    bool canPrepare=true;
    if(!next && current && pending) for(const auto& r:interface.routers) {
        auto processor=processors.find(r.id);
        if(processor==processors.end()) continue;
        const auto& policy=MacroMixerMixing::registry().policy(r.type,r.policy);
        auto value=current->read(r.id);
        if(auto* object=std::get_if<MacroMixerMixing::Object>(&value)) { object->owner=current; if(placing()) object->placement=current->placement; }
        try {
            auto result=processor->second.function(value,value,1,policy.options(r.options));
            if(policy.ready && !policy.ready(result)) canPrepare=false;
        } catch(const std::exception& e) { errors={{"audio preparation",e.what()}}; canPrepare=false; }
    }
    if(!next && pending && canPrepare) {
        auto request = std::move(pending);
        // A queued request pins the entry identity, not its old file bytes.
        // Read the current source when preparation actually begins. A missing
        // or invalid folder fails this request and leaves the origin running.
        Revision revision;
        if(importMacro(request->folder, true, true)) revision = importedMacro(request->folder);
        else if(!blocked.empty() && blockedImport==request->folder) {
            // Retried once every blocked node has been kept out of the graph.
            blockedRequest=std::move(request); blockedImport.clear();
        }
        if(revision) {
            preparing = true;
            const double preparationStart = clock(); // Reported in the transition's Details.
            const auto morphStart = request->morph && current ? current->captureMorphValues() : MacroMixerSource::MorphSnapshot{};
            sourceDetailCache.clear();
            // The preparation reports the transition's Details from the one
            // alignment it makes; a second full pass only ran on this frame.
            std::vector<MacroMixerMorphDetail> details;
            audioMove.clear(); audioNoted=false; audioDetailsID.clear();
            // A morph in place may start its new audio island on another server.
            if(request->morph && current) preparePlacement(*current->placement,current->revision,revision,true);
            const bool reuse=request->morph && current && current->prepareMorphInPlace(revision,morphPoliciesInto(revision->id()),&details,morphLogBlend);
            if(request->morph && current) {
                if(details.empty()) details=current->inspectMorph(revision,morphPoliciesInto(revision->id()),current->placement->swap); // Failed before any edit was read.
                if(!reuse) {
                    if(std::none_of(details.begin(),details.end(),[](const auto& d) {return d.kind=="fallback";}))
                        details.push_back({"fallback","Graph",current->morphFallbackReason});
                    for(auto& detail:details) if(detail.kind=="mix") { detail.kind="skipped"; detail.message="Connection mix skipped: the router outputs crossfade instead. "+detail.message; }
                }
            }
            // (Read when this preparation began, above: not read again.)
            std::shared_ptr<Graph> candidate = reuse ? current : MacroMixerSource::instantiate(parent, revision, errors, inputValues, keptOut, true);
            preparing = false;
            // A second graph may start on another server (the router bridge chooses it).
            if(candidate && current && !reuse) preparePlacement(*candidate->placement,current->revision,revision,false);
            if(request->morph && current) {
                const int preparedMs = int(clock()-preparationStart+.5);
                details.insert(details.begin(),{"context",revision->name(),"From "+current->revision->name()+" to "+revision->name()
                    +", prepared in "+std::to_string(preparedMs)+" ms"});
                transitionDetails[revision->id()]=std::move(details);
                audioDetailsID=revision->id();
            }
            if(candidate) {
                if(!current) {
                    current = std::move(candidate);
                    currentMorph = request->morph;
                    mixedProgress = 1;
                } else {
                    if(request->morph && !reuse) candidate->prepareMorph(morphStart,current.get(),morphPoliciesInto(revision->id()),morphLogBlend);
                    next = std::move(candidate);
                    inPlaceTarget=reuse ? revision : nullptr;
                    nextMorph = request->morph;
                    nextMorphReady = (reuse ? next->morphConnectionsReady() : !nextMorph || std::none_of(interface.routers.begin(),interface.routers.end(),[](const auto& r) {
                        return r.direction=="Output" && bool(MacroMixerMixing::registry().policy(r.type,r.policy).createProcessor);
                    }));
                    durationMs = request->durationMs;
                    biPow = request->biPow;
                    startMs = clock(); // Loading time is outside the fade.
                    mixedProgress = 0; fadeRunning = false;
                }
            }
        }
    }
    if(!sceneMode && morphing() && nextMorphReady && !fadeRunning) for(const auto& r:interface.routers) {
        const auto processor=processors.find(r.id);
        if(processor==processors.end()) continue;
        const auto& policy=MacroMixerMixing::registry().policy(r.type,r.policy);
        if(policy.ready && !policy.ready(outputValue(r.id))) nextMorphReady=false;
    }
    // A scene has no clock: its progress is given, and held where it last
    // applied while a backend is not ready.
    const float t=sceneMode ? 0.f : (finishRequested || durationMs<=0) ? 1.f : float(std::max(0.0,clock()-startMs)/durationMs);
    const float progress=sceneMode ? (next ? (sceneFlowing ? sceneProgress : heldProgress) : 1.f)
        : morphing() && !nextMorphReady ? 0.f : next ? shape(t,biPow) : 1.f;
    if(morphing()) {
        // The clock commits a morph when its fade arrives; a scene's commits
        // only when the scene moves on to the destination (present).
        try {
            MacroMixerProfile::Scope profile("morph: controls at the progress");
            next->setMorphProgress(progress); if(!sceneMode && progress>=1) next->commitMorph();
        }
        catch(const std::exception& e) {
            errors={{"morph",e.what()}}; noteSceneFailure(); next->cancelMorph(); next.reset(); inPlaceTarget.reset(); finishRequested=false; return;
        }
    }
    const bool originValid = !current || morphingInPlace() || (current->setInputs(inputValues,false) && current->update());
    const bool destinationValid = !next || (next->setInputs(inputValues,false) && next->update());
    if(!originValid || !destinationValid) {
        errors = {{"runtime", !originValid ? current->failure : next->failure}};
        noteSceneFailure();
        if(next) next->cancelMorph();
        next.reset(); inPlaceTarget.reset(); finishRequested = false;
        return; // Hold every last finite outer output on an invalid internal graph.
    }
    if(current) {
        try {
            // Validate every result before publishing any router or promoting B.
            std::map<std::string,MacroMixerMixing::Value> staged;
            bool resourcesReady=!morphing() || next->morphConnectionsReady();
            for(const auto& router:interface.routers) {
                if(router.direction=="Input") continue;
                if(router.type=="Texture") {
                    staged[router.id]=outputValue(router.id); // Owned previous frame, never a graph pointer.
                    continue;
                }
                const auto& policy=MacroMixerMixing::registry().policy(router.type,mixPolicy(router));
                const auto& options=mixOptions(router);
                const auto graph=current;
                if(outputsBypassed() && !policy.createProcessor) {
                    auto value = graph->read(router.id);
                    MacroMixerMixing::Registry::validate(router.type,value);
                    if(auto* object=std::get_if<MacroMixerMixing::Object>(&value)) object->owner=graph;
                    staged[router.id]=std::move(value);
                    continue;
                }
                auto a=graph->read(router.id);
                auto b=next ? next->read(router.id) : a;
                if(policy.createProcessor) {
                    MacroMixerMixing::Registry::validate(router.type,a); MacroMixerMixing::Registry::validate(router.type,b);
                    const auto& bGraph=next ? next : current;
                    if(auto* object=std::get_if<MacroMixerMixing::Object>(&a)) { object->owner=graph; if(placing()) object->placement=graph->placement; }
                    if(auto* object=std::get_if<MacroMixerMixing::Object>(&b)) { object->owner=bGraph; if(placing()) object->placement=bGraph->placement; }
                    auto& processor=processors[router.id];
                    if(processor.policy!=policy.id || !processor.function) {
                        // Only a scene's override changes a live router's policy: the old bridge lets go first.
                        if(processor.function) try {
                            auto empty=MacroMixerMixing::neutral(router.type);
                            processor.function(empty,empty,1.f,MacroMixerMixing::registry().policy(router.type,processor.policy).options(ofJson::object()));
                        } catch(...) {}
                        processor={policy.id,policy.createProcessor()};
                    }
                    // Resource bridges retain graph leases and backend readiness.
                    // A graph morph feeds only the destination at the identity
                    // endpoint; no router-output interpolation takes place.
                    auto result=processor.function(a,b,outputsBypassed() ? 1.f : progress,policy.options(options));
                    MacroMixerMixing::Registry::validate(router.type,result);
                    if(policy.ready) resourcesReady=policy.ready(result) && resourcesReady;
                    staged[router.id]=std::move(result);
                } else staged[router.id]=MacroMixerMixing::registry().mix(router.type,policy.id,a,b,progress,options);
            }
            mixedValues=std::move(staged); mixedProgress=progress;
            notePlacement(); // The processors placed the incoming side by now.
            // Each latched event is mixed once; a held frame keeps them for the next.
            current->clearTriggers(); if(next) next->clearTriggers();
            const auto first=std::find_if(interface.routers.begin(),interface.routers.end(),[](const auto& r){return r.direction=="Output";});
            lastValue=first==interface.routers.end() ? 0.f : value(first->id);
            // Backend readiness fences the fade. Until it has started, loading
            // and acknowledgements stay outside the timed interpolation: the
            // clock restarts once everything is ready. Once it runs, a rebuild
            // (the destination cables restored at completion, any unrelated
            // server change) holds the fade where it is: the clock pauses, the
            // controls keep their values and promotion waits. Restarting here
            // ran a second, empty pass of the whole duration after every morph
            // that rewired a resource cable.
            if(sceneMode) {
                // No clock to hold: the next frame applies the scene's progress
                // or, not ready, the last one that was.
                if(next) { sceneFlowing=resourcesReady; if(resourcesReady) heldProgress=progress; }
                else sceneOutputsReady=resourcesReady;
            }
            else if(next && !resourcesReady && !fadeRunning) { startMs=clock(); mixedProgress=0; if(morphing()) nextMorphReady=false; }
            else if(next && !resourcesReady) { // Completed fades hold at 1 and only wait.
                const double now=clock(); if(t<1) startMs+=now-stallMs; stallMs=now; mixedProgress=t<1 ? heldProgress : progress;
            }
            else if(morphing() && !nextMorphReady) { nextMorphReady=true; startMs=clock(); mixedProgress=0; }
            else if(next && t>=1) {
                sourceDetailCache.clear(); fadeRunning=false;
                current=std::move(next); currentMorph=nextMorph;
                if(inPlaceTarget) current->adopt(std::move(inPlaceTarget));
            }
            else if(next) { fadeRunning=true; stallMs=clock(); heldProgress=progress; }
        } catch(const std::exception& e) {
            errors={{"runtime",std::string("Mix failed; holding all last finite router values: ")+e.what()}};
            noteSceneFailure();
            if(next) next->cancelMorph();
            next.reset(); inPlaceTarget.reset();
        }
    }
    // A requested finish survives a resource preparation fence until the
    // destination can actually receive its final controls and be promoted.
    finishRequested = finishRequested && morphing();
}

void MacroMixerRuntime::draw() {
    if(!current) return;
    MacroMixerProfile::Session profile("first draw after it",nullptr,0.0,MacroMixerProfile::takeFollowDraw());
    enforceWindows();
    const bool textures=current->usesTextures || (next && next->usesTextures);
    try {
        const auto drawFrame=[&] {
            if(!morphingInPlace() && (!current->setInputs(inputValues) || !current->draw())) throw std::runtime_error(current->failure);
            if(next && (!next->setInputs(inputValues) || !next->draw())) throw std::runtime_error(next->failure);
            for(const auto& r:interface.routers) if(r.direction=="Output" && r.type!=MacroMixerMixing::triggerType) {
                const auto a=current->read(r.id), b=next ? next->read(r.id) : a;
                if(r.type!="Texture") {
                    if(MacroMixerMixing::registry().policy(r.type,mixPolicy(r)).createProcessor) continue;
                    if(outputsBypassed()) {
                        auto value=b;
                        MacroMixerMixing::Registry::validate(r.type,value);
                        if(auto* object=std::get_if<MacroMixerMixing::Object>(&value)) object->owner=next ? next : current;
                        mixedValues[r.id]=std::move(value);
                        continue;
                    }
                    mixedValues[r.id]=MacroMixerMixing::registry().mix(r.type,mixPolicy(r),a,b,next?mixedProgress:1.f,mixOptions(r));
                    continue;
                }
                // A private identity copy keeps texture outputs alive between
                // update/draw and bypasses all saved blend/strength options.
                const auto& policy=MacroMixerMixing::registry().policy(r.type,outputsBypassed() ? "crossfade" : mixPolicy(r));
                const auto rendererID=outputsBypassed() ? "morph-copy" : policy.id;
                auto& renderer=renderers[r.id];
                const auto evaluate=[&](const MacroMixerMixing::Policy::Function& function) {
                    auto result=function(a,b,outputsBypassed() ? 1.f : next?mixedProgress:1.f,policy.options(outputsBypassed() ? ofJson::object() : mixOptions(r)));
                    MacroMixerMixing::Registry::validate(r.type,result);
                    return result;
                };
                if(renderer.policy!=rendererID || !renderer.function) {
                    if(!policy.createRenderer) throw std::runtime_error("Texture policy has no renderer");
                    Renderer candidate{rendererID,policy.createRenderer()};
                    const auto result=evaluate(candidate.function);
                    // Keep the previous renderer/output alive if the new policy fails.
                    renderer=std::move(candidate); mixedValues[r.id]=result;
                } else {
                    mixedValues[r.id]=evaluate(renderer.function);
                }
            }
            const auto first=std::find_if(interface.routers.begin(),interface.routers.end(),[](const auto& r){return r.direction=="Output";});
            lastValue=first==interface.routers.end() ? 0.f : value(first->id);
        };
        if(textures) MacroMixerMixing::drawIsolated(drawFrame); else drawFrame();
    } catch(const std::exception& e) { errors={{"graph draw",e.what()}}; }
    adoptWindows();
}

void MacroMixerRuntime::releasePlayback() {
    // Restore temporary native routing while the graph owners still exist.
    // Backend retirement leases then outlive both the transition and playback.
    MacroMixerProfile::Scope profile("release playback");
    dropAhead();
    if(next) next->cancelMorph();
    if(current && current!=next) current->cancelMorph();
    for(auto& processor:processors) {
        const auto r=std::find_if(interface.routers.begin(),interface.routers.end(),[&](const auto& r){return r.id==processor.first;});
        if(r==interface.routers.end()) continue;
        try { auto empty=MacroMixerMixing::neutral(r->type); processor.second.function(empty,empty,1.f,MacroMixerMixing::registry().policy(r->type,mixPolicy(*r)).options(mixOptions(*r))); }
        catch(...) {} // Destruction must still release the owned containers.
    }
    processors.clear();
    closeHostedTimelines(); // Before their canvases go.
    next.reset(); current.reset(); inPlaceTarget.reset();
    sourceDetailCache.clear(); transitionDetails.clear();
    lastValue = 0; mixedProgress = 0;
    currentMorph = false; nextMorph = false;
    nextMorphReady = true; fadeRunning = false;
    mixedValues.clear();
    renderers.clear();
}
void MacroMixerRuntime::clear() {
    releasePlayback();
    pending.reset(); errors.clear();
    cancelBlocked();
    finishRequested = false;
    // Back to requests until the next present().
    sceneMode = false; sceneSettled = false; sceneFlowing = true; sceneOutputsReady = true;
    sceneProgress = 0; sceneNote.clear(); mixOverrides.clear(); sceneFailed.clear();
}
std::string MacroMixerRuntime::status() const {
    std::string label;
    switch(state()) {
        case State::Empty: label = "Empty"; break;
        case State::Preparing: label = "Preparing"; break;
        case State::Running: label = "Running"; break;
        case State::Transitioning: label = "Transitioning"; break;
    }
    if(morphingInPlace()) label = "Morphing live graph";
    else if(morphing() && sceneMode) label = "Morphing on a second graph; router outputs crossfade";
    else if(morphing()) label = "Crossfading router outputs; graph morph fell back: " + (current && !current->morphFallbackReason.empty()
        ? current->morphFallbackReason : "incompatible structure or configuration");
    if(next && !audioMove.empty()) label += " (" + audioMove + ")";
    if(sceneMode && !sceneNote.empty()) label += " (" + sceneNote + ")";
    if(pending) label += " (request queued)";
    if(!blocked.empty()) label += " (" + std::to_string(blocked.size()) + " blocked node(s) await a decision)";
    if(!errors.empty()) label += ": " + errors.front().file + ": " + errors.front().message;
    return label;
}
bool MacroMixerRuntime::placing() const {
    return alternateServers || (current && current->placement->instance);
}
MacroMixerMixing::PlacementPin MacroMixerRuntime::placementPin(const Revision& revision) const {
    MacroMixerMixing::PlacementPin result;
    for(const auto& r:interface.routers) {
        const auto* hooks=MacroMixerMixing::registry().placement(r.type);
        if(!hooks) continue;
        // An outer input reaches both graphs: its source would run on both servers.
        if(r.direction=="Input") { result={-1,true,"the "+r.name+" Input router feeds both graphs"}; return result; }
        if(!revision) continue;
        auto pin=hooks->pin(revision->sourceDefinition());
        if(pin.single) return pin;
        if(pin.index>=0 && result.index<0) result=pin;
    }
    return result;
}
void MacroMixerRuntime::preparePlacement(MacroMixerMixing::Placement& placement,const Revision& origin,const Revision& target,bool inPlace) const {
    placement.spread=false; placement.swap=false; placement.pin=-1; placement.pinInstance=nullptr; placement.reason.clear(); placement.note.clear(); placement.incoming=nullptr;
    const auto to=placementPin(target);
    if(to.index>=0) for(const auto& r:interface.routers)
        if(const auto* hooks=MacroMixerMixing::registry().placement(r.type)) if(hooks->instance) { placement.pinInstance=hooks->instance(to.index); break; }
    // A pin is where the target's nodes can play at all, so it is honoured
    // with Audio Servers on Single too: the running graph may sit on another
    // server after an earlier Alternate transition.
    if(!alternateServers && to.index<0) { placement.reason="Audio Servers is Single"; return; }
    if(to.single) { placement.reason=to.reason; return; }
    // In place, the origin's shared resources run on through the morph.
    if(inPlace) { const auto from=placementPin(origin); if(from.single) { placement.reason=from.reason; return; } }
    placement.spread=true; placement.pin=to.index; placement.reason=to.reason;
    placement.swap=alternateServers && swapSharedAudio;
}
void MacroMixerRuntime::notePlacement() {
    if(!next || audioNoted || !placing()) return;
    const MacroMixerMixing::PlacementHooks* hooks=nullptr;
    for(const auto& r:interface.routers)
        if(r.direction=="Output" && MacroMixerMixing::registry().placement(r.type)) { hooks=MacroMixerMixing::registry().placement(r.type); break; }
    if(!hooks) { audioNoted=true; return; }
    // In place the one graph carries both sides; a second graph has its own.
    const auto& from=*current->placement;
    const auto& to=morphingInPlace() ? from : *next->placement;
    const void* origin=from.instance;
    const void* destination=morphingInPlace() ? (from.incoming ? from.incoming : from.instance) : to.instance;
    if(!origin || !destination) return; // Not on a server yet: its first walk places it.
    audioNoted=true;
    audioMove="audio: server "+hooks->name(origin);
    if(destination!=origin) audioMove+=" -> "+hooks->name(destination);
    if(!to.reason.empty()) audioMove+=destination==origin && !to.spread ? ", stays: "+to.reason : ", "+to.reason;
    else if(destination==origin) audioMove+=", stays: no other server has an SC Output playing the mixer";
    if(!to.note.empty()) audioMove+=" ("+to.note+")";
    // This morph's Details (Mix mode keeps it in Status only; an older
    // transition's Details into the same source are not this one's).
    const auto found=audioDetailsID.empty() ? transitionDetails.end() : transitionDetails.find(audioDetailsID);
    if(found!=transitionDetails.end()) found->second.push_back({"audio","Audio servers",audioMove});
}
