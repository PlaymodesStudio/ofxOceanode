#include "MacroMixerSource.h"
#include "ofxOceanodeMorph.h"
#include "ofxOceanodeAutomationExtension.h"
#include "ofxOceanodeTimelineAliases.h"
#include "ofxOceanodeNodeRegistry.h"
#include "ofxOceanodeNodeGui.h"
#include "ofxOceanodeShared.h"
#include "router.h"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <set>
#include <cmath>
#include <optional>

namespace {
namespace fs = std::filesystem;
struct Failure : std::runtime_error {
    std::string file;
    Failure(const std::string& file, const std::string& message) : std::runtime_error(message), file(file) {}
};
void require(bool valid, const std::string& file, const std::string& message) {
    if(!valid) throw Failure(file, message);
}
ofJson read(const fs::path& file) {
    std::ifstream stream(file);
    require(bool(stream), file.string(), "Missing or unreadable Macro file");
    try { ofJson value; stream >> value; return value; }
    catch(const std::exception& e) { throw Failure(file.string(), e.what()); }
}
std::string escaped(std::string name) { ofStringReplace(name, " ", "_"); return name; }
fs::path globalMacro(const ofJson& json, const fs::path& file) {
    auto category = ofxOceanodeShared::getMacroDirectoryStructure();
    for(const auto& name : json.at("CategoryStruct")) {
        require(bool(category), file.string(), "Global Macro library is unavailable");
        auto found = std::find_if(category->categories.begin(), category->categories.end(),
            [&](const auto& c) { return c->name == name.get<std::string>(); });
        require(found != category->categories.end(), file.string(), "Global Macro category is unavailable");
        category = *found;
    }
    require(bool(category), file.string(), "Global Macro library is unavailable");
    const auto name = json.at("Macro").get<std::string>();
    const auto found = std::find_if(category->macros.begin(), category->macros.end(),
        [&](const auto& entry) { return entry.first == name; });
    require(found != category->macros.end(), file.string(), "Global Macro is unavailable: " + name);
    return found->second;
}
struct Analysis {
    const MacroMixerExclusions* excluded = nullptr;
    // All blocked nodes are collected, so each can be kept out before retrying.
    std::vector<MacroMixerDiagnostic> blocked;
    MacroMixerExclusions keptOut;
    bool skips(const fs::path& folder, const std::string& key) const {
        return excluded && excluded->count({folder.string(),key});
    }
    void throwBlocked() const {
        if(!blocked.empty()) throw Failure(blocked.front().file + "/modules.json", blocked.front().message);
    }
};
void analyse(ofxOceanodeNodeRegistry& registry, const fs::path& path,
             const MacroMixerContract* contract, std::set<fs::path>& ancestors, Analysis& analysis,
             ofJson* definition = nullptr) {
    const auto folder = fs::canonical(path);
    require(ancestors.size() < 64 && ancestors.insert(folder).second, folder.string(),
        "Recursive Macro file dependency (feedback cables inside a Macro are supported)");
    struct Leave { std::set<fs::path>& paths; fs::path path; ~Leave() { paths.erase(path); } } leave{ancestors,folder};
    auto modules = read(folder / "modules.json");
    if(modules.is_null()) modules=ofJson::object(); // Native saver uses null for an empty graph.
    if(definition) *definition = {{"folder",folder.string()},{"nodes",ofJson::object()}};
    require(modules.is_object(), folder.string(), "Expected a Macro modules object");
    struct Router { std::string key, model; };
    std::map<std::string, std::vector<Router>> routers;
    std::set<std::string> keys, skipped;
    for(auto model = modules.begin(); model != modules.end(); ++model) {
        const auto reason = MacroMixerSource::resourceBlocker(registry, model.key());
        if(reason.empty()) registry.checkCanCreate(model.key());
        require(registry.getRegisteredModels().count(model.key()), folder.string(), "Unregistered node: " + model.key());
        require(model.value().is_object(), folder.string(), "Expected Macro node identifiers");
        for(auto node = model.value().begin(); node != model.value().end(); ++node) {
            require(!node.key().empty() && node.key().find_first_not_of("0123456789") == std::string::npos,
                folder.string(), "Invalid node identifier");
            const int id = std::stoi(node.key());
            require(id > 0 && node.value().is_array() && node.value().size() == 2,
                folder.string(), "Macro must contain saved local nodes, with positions");
            const auto key = escaped(model.key()) + "_" + std::to_string(id);
            require(keys.insert(key).second, folder.string(), "Duplicate node identifier");
            if(analysis.skips(folder,key)) {
                skipped.insert(key);
                analysis.keptOut.insert({folder.string(),key});
                continue;
            }
            if(!reason.empty()) {
                // A global Macro used twice reaches the same saved node twice.
                if(std::none_of(analysis.blocked.begin(),analysis.blocked.end(),[&](const auto& b) { return b.file == folder.string() && b.node == key; }))
                    analysis.blocked.push_back({folder.string(), reason, key, model.key()});
                continue;
            }
            const auto file = folder / (key + ".json");
            const auto data = read(file);
            require(data.is_object(), file.string(), "Expected node settings object");
            ofJson* entry = definition ? &(*definition)["nodes"][key] : nullptr;
            // (position: where the node is saved, for applyMorphLayout only.)
            if(entry) *entry = {{"model",model.key()},{"id",id},{"settings",data},{"position",node.value()}};
            if(model.key().rfind("Router ", 0) == 0 && contract) {
                const auto name = data.at("Name").get<std::string>();
                routers[name].push_back({key,model.key()});
            }
            if(model.key() == "Macro") {
                const auto nested = data.value("LocalPreset", true) ? folder / key : globalMacro(data,file);
                analyse(registry, nested, nullptr, ancestors, analysis, entry ? &(*entry)["graph"] : nullptr);
            }
        }
    }
    // Validate references, never sort or rewrite cables. The native loader owns
    // parameter types, dynamic ports, event propagation and feedback behavior.
    auto cables = read(folder / "connections.json");
    if(cables.is_null()) cables=ofJson::object();
    require(cables.is_object(), folder.string(), "Expected Macro connections object");
    std::set<std::pair<std::string,std::string>> driven;
    auto kept = ofJson::object(); // Native loading leaves kept-out nodes' cables out too.
    for(auto from = cables.begin(); from != cables.end(); ++from) {
        require(keys.count(from.key()) && from.value().is_object(), folder.string(), "Unknown cable source: " + from.key());
        for(auto out = from.value().begin(); out != from.value().end(); ++out) {
            require(out.value().is_object(), folder.string(), "Invalid cable outputs");
            for(auto to = out.value().begin(); to != out.value().end(); ++to) {
                require(keys.count(to.key()) && to.value().is_object(), folder.string(), "Unknown cable destination: " + to.key());
                if(skipped.count(from.key()) || skipped.count(to.key())) continue;
                kept[from.key()][out.key()][to.key()] = to.value();
                for(auto in = to.value().begin(); in != to.value().end(); ++in)
                    require(driven.insert({to.key(),in.key()}).second, folder.string(), "Multiple sources for one input");
            }
        }
    }
    if(definition) (*definition)["connections"] = skipped.empty() ? cables : kept;
    if(contract) for(const auto& selected : contract->routers) {
        auto found = routers.find(selected.name);
        require(found != routers.end() && found->second.size() == 1, folder.string(),
            "Selected router must exist exactly once: " + selected.name);
        const auto& router = found->second.front();
        require(router.model == MacroMixerMixing::routerModel(selected.type), folder.string(),
            "Selected router has the wrong type: " + selected.name);
        if(selected.direction == "Input") require(!driven.count({router.key,MacroMixerMixing::routerPort(selected.type)}), folder.string(),
            "Selected Input router is driven inside the Macro: " + selected.name);
    }
}
void report(std::vector<MacroMixerDiagnostic>& errors, const std::exception& e, const std::string& fallback) {
    auto* failure = dynamic_cast<const Failure*>(&e);
    errors.push_back({failure ? failure->file : fallback, e.what()});
}
}

std::string MacroMixerSource::resourceBlocker(ofxOceanodeNodeRegistry& registry, const std::string& model) {
    const auto declared = registry.macroMixerBlocker(model);
    if(!declared.empty()) return declared;
    // Legacy physical/network outputs lack capability declarations. No category
    // bans: receivers, computation, portals, nested Macros and feedback are native.
    static const std::set<std::string> externalOutputs{
        "ILDA Projector", "ILDA Shape", "Polylines OSC Sender", "Laser Simulator",
        "SC Output", "SC NRT Recorder", "SC MultiTrack Rec",
        "Texture Sender", "Display Output", "Texture Recorder", "Texture Recorder FFmpeg",
        "Note Out", "Control Out", "Control Change", "Program Change", "Note Gate", "MIDI Clock Out",
        "Artnet Sender", "Artnode Sender", "E131 Sender", "NDI Sender"
    };
    if(externalOutputs.count(model) || model.rfind("OSC Sender ",0) == 0)
        return "Keep external outputs outside MacroMixer: " + model;
    return {};
}
std::string MacroMixerSource::displayPath(const std::string& path) {
    const auto full = fs::path(path).lexically_normal();
    if(!full.is_absolute()) return path;
    auto root = fs::path(ofToDataPath("", true)).lexically_normal();
    if(!root.has_filename()) root = root.parent_path();
    const auto relative = full.lexically_relative(root);
    if(!relative.empty() && *relative.begin() != "..") return (root.filename() / relative).lexically_normal().generic_string();
    // Canonical sources may resolve links the data root does not; fall back to
    // the last "data" component.
    fs::path shown;
    for(const auto& part : full) shown = part == "data" ? fs::path(part) : shown.empty() ? shown : shown / part;
    return shown.empty() ? path : shown.generic_string();
}
MacroMixerSource::Revision MacroMixerSource::importFolder(ofxOceanodeContainer& parent,
    const std::string& folder, const MacroMixerContract& contract,
    std::vector<MacroMixerDiagnostic>& errors, const std::string& existingID, const MacroMixerExclusions* excluded) {
    errors.clear();
    try {
        require(!folder.empty(), folder, "Choose a Macro folder");
        require(!contract.routers.empty(), folder, "Select at least one router");
        std::set<std::string> ids,names;
        for(const auto& r : contract.routers) {
            require(!r.id.empty() && ids.insert(r.id).second && !r.name.empty() && names.insert(r.name).second,
                folder,"Selected router names and IDs must be nonempty and unique");
            require(r.direction == "Input" || r.direction == "Output", folder,"Invalid router direction");
            MacroMixerMixing::routerModel(r.type);
            if(r.direction == "Output") MacroMixerMixing::registry().policy(r.type,r.policy).options(r.options);
        }
        const auto source = fs::canonical(folder);
        std::set<fs::path> ancestors;
        ofJson definition;
        Analysis analysis{excluded};
        analyse(*parent.getRegistry(), source, &contract, ancestors, analysis, &definition);
        if(!analysis.blocked.empty()) { errors = analysis.blocked; return nullptr; }
        // A server that is not playing may never have loaded what this source
        // needs: backends with several instances prepare all of them now, so
        // a transition onto a free server does not wait for its SynthDefs.
        std::set<std::string> preloaded;
        for(const auto& r : contract.routers)
            if(const auto* hooks = MacroMixerMixing::registry().placement(r.type))
                if(hooks->preload && preloaded.insert(r.type).second) hooks->preload(definition);
        static std::atomic<uint64_t> sequence{0};
        auto revision = std::make_shared<MacroMixerRevision>();
        revision->macroID = existingID.empty() ? "macro-" + std::to_string(ofGetSystemTimeMicros()) + "-" + std::to_string(++sequence) : existingID;
        revision->displayName = source.filename().string(); revision->sourcePath = source.string();
        revision->interface = contract;
        revision->definition = std::move(definition);
        revision->keptOutNodes = std::move(analysis.keptOut);
        revision->wasAnalysed = true;
        return revision;
    } catch(const std::exception& e) { report(errors,e,folder); return nullptr; }
}

std::unique_ptr<MacroMixerSource::Graph> MacroMixerSource::instantiate(ofxOceanodeContainer& parent,
    Revision revision, std::vector<MacroMixerDiagnostic>& errors, const Inputs& inputs,
    std::shared_ptr<const MacroMixerExclusions> excluded) {
    errors.clear();
    try {
        require(bool(revision),"Macro","No Macro selected");
        // Recheck current files and registrations before native loading.
        revision = importFolder(parent,revision->source(),revision->contract(),errors,revision->id(),excluded.get());
        if(!revision) return nullptr;
        auto graph = std::make_unique<Graph>(); graph->revision = revision; graph->source = revision->source();
        auto upstream = parent.getRegistry();
        auto registry = std::make_shared<ofxOceanodeNodeRegistry>(*upstream);
        registry->setCreationGuard([upstream](const std::string& model) {
            upstream->checkCanCreate(model);
            const auto reason = MacroMixerSource::resourceBlocker(*upstream,model);
            if(!reason.empty()) throw std::runtime_error(reason);
        });
        registry->setFolderLoadGuard([upstream,excluded](const std::string& folder) {
            upstream->checkFolderLoad(folder);
            std::set<fs::path> ancestors;
            Analysis analysis{excluded.get()};
            analyse(*upstream,folder,nullptr,ancestors,analysis);
            analysis.throwBlocked();
        });
        if(excluded) registry->setNodeLoadFilter([excluded](const std::string& folder, const std::string& node) {
            std::error_code error;
            const auto path = fs::canonical(folder,error);
            return excluded->count({error ? folder : path.string(),node}) != 0;
        });
        graph->host = std::make_shared<ofxOceanodeContainer>(registry,parent.getTypesRegistry(),parent.getRootTransport());
        static std::atomic<uint64_t> hosts{0};
        // Nested under the mixer's canvas, so the timeline reaches the graph's
        // nodes by path ("Macro 2 / MacroMixer/7 / Macro 1 / node / param").
        const auto parentCanvas = parent.getCanvasID();
        const bool parentIsRoot = parentCanvas.empty() || parentCanvas == "Canvas" || parentCanvas == "0";
        graph->host->setCanvasID((parentIsRoot ? std::string() : parentCanvas + " / ") + "MacroMixer/" + std::to_string(++hosts));
        graph->host->setTimelineHost(&parent);
        // The source's timelines (its own and its nested Macros') load and play
        // through the mixer's timeline, as a Macro's do: the timeline walks
        // into the graph as a guest of the mixer's canvas.
        parent.addTimelineGuest(graph->host);
        auto& node = graph->host->createNode(std::make_unique<ofxOceanodeNodeMacro>(),1);
        graph->macro = static_cast<ofxOceanodeNodeMacro*>(&node.getNodeModel());
        require(graph->macro->loadMacroSource(revision->source()),revision->source(),"Native Macro load failed");
        graph->container = graph->macro->getContainer();
        for(const auto& router : revision->contract().routers) graph->usesTextures |= router.type == "Texture";
        require(graph->setInputs(inputs),graph->source,graph->failure);
        graph->validateOutputs();
        return graph;
    } catch(const std::exception& e) { report(errors,e,"Macro activation"); return nullptr; }
}

ofxOceanodeAbstractParameter& MacroMixerSource::Graph::parameter(const std::string& id) const {
    const auto& routers = revision->contract().routers;
    const auto selected = std::find_if(routers.begin(),routers.end(),[&](const auto& r) { return r.id == id; });
    require(selected != routers.end(),source,"Unknown selected router: " + id);
    auto& cached = resolvedRouters[id];
    ofxOceanodeAbstractParameter* result = nullptr;
    if(cached.parameter && cached.nodesRevision == container->getNodesRevision() &&
       cached.router->getNameParam().get() == selected->name) {
        result = cached.parameter;
    } else {
        abstractRouter* found = nullptr;
        for(auto* node : container->getAllModules()) {
            auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel());
            if(!router || router->getNameParam().get() != selected->name) continue;
            require(!result && router->nodeName() == MacroMixerMixing::routerModel(selected->type), source,
                "Selected router changed name/type or became ambiguous: " + selected->name);
            found = router;
            result = dynamic_cast<ofxOceanodeAbstractParameter*>(&router->getParameterGroup().get(MacroMixerMixing::routerPort(selected->type)));
        }
        cached = {container->getNodesRevision(), found, result};
    }
    require(result != nullptr,source,"Selected router is unavailable: " + selected->name);
    if(selected->direction == "Input") require(!result->hasInConnection(),source,"Input router is driven inside the Macro: " + selected->name);
    return *result;
}
MacroMixerMixing::Value MacroMixerSource::Graph::read(const std::string& id) const {
    auto& p = parameter(id);
    const auto& routers = revision->contract().routers;
    const auto selected = std::find_if(routers.begin(),routers.end(),[&](const auto& r) { return r.id == id; });
    if(selected->type == MacroMixerMixing::triggerType) {
        // A replaced router node is watched again from its first event.
        auto& port = p.cast<void>().getParameter();
        auto& latch = triggerLatches[id];
        if(!latch || !latch->port.isReferenceTo(port)) {
            latch = std::make_shared<TriggerLatch>(); latch->port = port;
            latch->listener = latch->port.newListener([counter = latch.get()] {
                counter->count = std::min(counter->count + 1, MacroMixerMixing::maxTriggers);
            });
        }
        return MacroMixerMixing::triggers(latch->count);
    }
    return std::visit([&](const auto& zero)->MacroMixerMixing::Value {
        using T = std::decay_t<decltype(zero)>;
        if constexpr(std::is_same_v<T,MacroMixerMixing::Object>) return MacroMixerMixing::registry().adapter(selected->type).read(p);
        else return p.cast<T>().getParameter().get();
    },MacroMixerMixing::neutral(selected->type));
}
void MacroMixerSource::Graph::clearTriggers() {
    for(auto& latch : triggerLatches) latch.second->count = 0;
}
void MacroMixerSource::Graph::trigger(const std::string& id) {
    if(!failure.empty()) return;
    try { parameter(id).cast<void>().getParameter().trigger(); }
    catch(const std::exception& e) { failure = e.what(); }
}
bool MacroMixerSource::Graph::setInputs(const Inputs& inputs, bool publishTextures) {
    if(!failure.empty()) return false;
    try {
        for(const auto& router : revision->contract().routers) if(router.direction == "Input") {
            auto value = inputs.find(router.id); if(value == inputs.end()) continue;
            MacroMixerMixing::Registry::validate(router.type,value->second);
            auto& p = parameter(router.id);
            std::visit([&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr(std::is_same_v<T,MacroMixerMixing::Object>) MacroMixerMixing::registry().adapter(router.type).write(p,value->second);
                else if constexpr(std::is_same_v<T,ofTexture*>) { if(publishTextures) p.cast<T>().getParameter() = v; }
                else if(p.cast<T>().getParameter().get() != v) p.cast<T>().getParameter() = v;
            },value->second);
        }
    } catch(const std::exception& e) { failure = e.what(); }
    return failure.empty();
}
void MacroMixerSource::Graph::validateOutputs() const {
    for(const auto& router : revision->contract().routers)
        MacroMixerMixing::Registry::validate(router.type,read(router.id));
}
bool MacroMixerSource::Graph::update() {
    if(!failure.empty()) return false;
    try { ofEventArgs args; macro->update(args); validateOutputs(); }
    catch(const std::exception& e) { failure = e.what(); }
    return failure.empty();
}
bool MacroMixerSource::Graph::draw() {
    if(!failure.empty()) return false;
    try { ofEventArgs args; macro->draw(args); drawMorphConnections(); validateOutputs(); }
    catch(const std::exception& e) { failure = e.what(); }
    return failure.empty();
}


namespace {
using MorphValue = MacroMixerSource::MorphValue;
using MorphPath = MacroMixerSource::MorphPath;

bool morphEditable(ofxOceanodeNodeModel& model, ofxOceanodeAbstractParameter& p,
                   ofxOceanodeNodeMacro& owner, const MacroMixerSource::Graph& graph, bool root) {
    if(!ofxOceanodeMorph::isControl(model,p,&owner)) return false;
    // A source's own Input routers carry the mixer's inputs.
    if(root) if(auto* router = dynamic_cast<abstractRouter*>(&model)) {
        const auto& name = router->getNameParam().get();
        for(const auto& r : graph.revision->contract().routers)
            if(r.direction == "Input" && r.name == name) return false;
    }
    return true;
}

template<typename T> bool finiteMorph(const T& value) {
    if constexpr(std::is_same_v<T,float>) return std::isfinite(value);
    else if constexpr(std::is_same_v<T,std::vector<float>>) {
        return std::all_of(value.begin(),value.end(),[](float v) { return std::isfinite(v); });
    } else if constexpr(std::is_same_v<T,ofFloatColor>) {
        return std::isfinite(value.r) && std::isfinite(value.g) && std::isfinite(value.b) && std::isfinite(value.a);
    } else return true;
}

template<typename T> bool captureMorph(ofxOceanodeAbstractParameter& p, std::optional<MorphValue>& result) {
    if(p.valueType() != typeid(T).name()) return false;
    const auto& value = p.cast<T>().getParameter().get();
    if(finiteMorph(value)) {
        bool discrete = std::is_same_v<T,bool> || std::is_same_v<T,std::string>;
        if constexpr(std::is_arithmetic_v<T> || std::is_same_v<T,std::vector<int>> || std::is_same_v<T,std::vector<float>>)
            discrete = discrete || !p.cast<T>().getDropdownOptions().empty();
        result = MorphValue{value,discrete};
    }
    return true;
}
std::optional<MorphValue> captureMorph(ofxOceanodeAbstractParameter& p) {
    std::optional<MorphValue> result;
    (captureMorph<float>(p,result) || captureMorph<int>(p,result) || captureMorph<bool>(p,result) ||
     captureMorph<std::string>(p,result) || captureMorph<std::vector<float>>(p,result) ||
     captureMorph<std::vector<int>>(p,result) || captureMorph<ofColor>(p,result) || captureMorph<ofFloatColor>(p,result));
    return result;
}

// Inspector settings are plain OF parameters saved beside the node's ports.
// Their morph paths mark the name, so they never resolve to a port.
const std::string inspectorMorphMark = "\x1f" "inspector:";
std::string inspectorMorphName(const std::string& name) { return inspectorMorphMark + name; }
bool isInspectorMorphName(const std::string& name) { return name.rfind(inspectorMorphMark,0) == 0; }

template<typename T> bool captureInspectorMorph(const ofAbstractParameter& p, std::optional<MorphValue>& result) {
    if(p.valueType() != typeid(T).name()) return false;
    const auto& value = p.cast<T>().get();
    if(finiteMorph(value)) result = MorphValue{value,false};
    return true;
}
// The setting's value when it morphs, with inspectorMorphHint deciding how;
// nothing when it stays configuration (Structural, or a type that cannot
// blend) or is left alone (Skip). Routers, Portals and Macros keep their
// inspectors as interface and lifecycle configuration.
std::optional<MorphValue> inspectorMorphValue(ofxOceanodeNodeModel& model, const ofAbstractParameter& p) {
    if(!p.isSerializable() || p.isReadOnly()) return std::nullopt;
    if(dynamic_cast<abstractRouter*>(&model) || dynamic_cast<ofxOceanodeNodeMacro*>(&model)
       || model.nodeName().rfind("Portal ",0) == 0) return std::nullopt;
    if(auto* toggle = model.getWindowToggle()) if(toggle->getName() == p.getName()) return std::nullopt;
    const auto keys = model.morphKeys(); const auto name = p.getEscapedName();
    for(const auto* list : {&keys.blended,&keys.ignored})
        if(std::find(list->begin(),list->end(),name) != list->end()) return std::nullopt;
    const auto hint = model.inspectorMorphHint(p);
    if(hint == ofxOceanodeNodeModel::MorphHint::Skip || hint == ofxOceanodeNodeModel::MorphHint::Structural) return std::nullopt;
    std::optional<MorphValue> result;
    (captureInspectorMorph<float>(p,result) || captureInspectorMorph<int>(p,result) || captureInspectorMorph<bool>(p,result) ||
     captureInspectorMorph<std::string>(p,result) || captureInspectorMorph<std::vector<float>>(p,result) ||
     captureInspectorMorph<std::vector<int>>(p,result) || captureInspectorMorph<ofColor>(p,result) ||
     captureInspectorMorph<ofFloatColor>(p,result));
    if(result) {
        result->discrete = hint == ofxOceanodeNodeModel::MorphHint::Switch;
        result->logarithmic = hint == ofxOceanodeNodeModel::MorphHint::Log;
    }
    return result;
}

// The parameters cabled into a Macro's Snapshot pin. A snapshot number is not
// a quantity: gliding it would recall every slot in between, and recalling
// the destination's half way would fight the glide of the controls that
// snapshot sets. Such a control keeps the origin's slot through the morph and
// takes the destination's at completion (MorphValue::late), while the Macro's
// controls glide to the values that slot holds (applyMorphSnapshot).
std::set<ofxOceanodeAbstractParameter*> macroSnapshotDrivers(ofxOceanodeContainer& container) {
    std::set<ofxOceanodeAbstractParameter*> drivers;
    for(const auto& cable : container.getAllConnections()) {
        auto& to = cable->getSinkParameter();
        if(to.getName() == "Snapshot" && dynamic_cast<ofxOceanodeNodeMacro*>(to.getNodeModel()))
            drivers.insert(&cable->getSourceParameter());
    }
    return drivers;
}

void captureMorphContainer(const MacroMixerSource::Graph& graph, ofxOceanodeContainer& container,
                           ofxOceanodeNodeMacro& owner, const MorphPath& prefix,
                           MacroMixerSource::MorphSnapshot& values) {
    if(prefix.size() >= 128) return;
    const auto snapshotDrivers = macroSnapshotDrivers(container);
    for(auto* node : container.getAllModules()) {
        auto& model = node->getNodeModel();
        auto path = prefix;
        path.push_back(model.nodeName()); path.push_back(std::to_string(model.getNumIdentifier()));
        if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model)) {
            if(auto child = macro->getContainer()) captureMorphContainer(graph,*child,*macro,path,values);
            continue; // Macro pins mirror child routers; never morph them twice.
        }
        auto& parameters = model.getParameterGroup();
        for(int i = 0; i < parameters.size(); ++i) {
            auto* p = dynamic_cast<ofxOceanodeAbstractParameter*>(&parameters.get(i));
            if(!p || !morphEditable(model,*p,owner,graph,prefix.empty())) continue;
            if(auto value = captureMorph(*p)) {
                const auto hint = model.morphHint(*p);
                value->discrete |= hint==ofxOceanodeNodeModel::MorphHint::Switch;
                value->logarithmic |= hint==ofxOceanodeNodeModel::MorphHint::Log;
                value->late = snapshotDrivers.count(p) != 0;
                auto key = path; key.push_back(p->getName()); values.emplace(std::move(key),std::move(*value));
            }
        }
        for(auto& inspector : model.getInspectorParameterGroup())
            if(auto value = inspectorMorphValue(model,*inspector)) {
                auto key = path; key.push_back(inspectorMorphName(inspector->getName()));
                values.emplace(std::move(key),std::move(*value));
            }
    }
}

// The node a morph path names, the Macro that owns it, and whether that is
// the source's root graph.
ofxOceanodeNodeModel* findMorphModel(const MacroMixerSource::Graph& graph, const MorphPath& path,
                                     ofxOceanodeNodeMacro*& owner, bool& root) {
    auto* container = graph.container.get();
    owner = graph.macro;
    for(size_t i = 0; i + 2 < path.size(); i += 2) {
        ofxOceanodeNodeModel* model = nullptr;
        const auto& nodes = container->getDynamicNodes();
        const auto type = nodes.find(path[i]);
        if(type != nodes.end()) {
            const auto node = type->second.find(std::stoi(path[i+1]));
            if(node != type->second.end()) model = &node->second->getNodeModel();
        }
        // Ordinary saved Macro nodes use the indexed path above. Preserve
        // native persistent nodes too, if a nested Macro supplies any.
        if(!model) for(auto* node : container->getAllModules()) {
            auto& candidate = node->getNodeModel();
            if(candidate.nodeName() == path[i] && std::to_string(candidate.getNumIdentifier()) == path[i+1]) {
                model = &candidate; break;
            }
        }
        if(!model) return nullptr;
        if(i + 3 == path.size()) { root = i == 0; return model; }
        owner = dynamic_cast<ofxOceanodeNodeMacro*>(model);
        if(!owner || !owner->getContainer()) return nullptr;
        container = owner->getContainer().get();
    }
    return nullptr;
}

ofxOceanodeAbstractParameter* findMorphParameter(const MacroMixerSource::Graph& graph, const MorphPath& path) {
    ofxOceanodeNodeMacro* owner = nullptr; bool root = false;
    auto* model = path.empty() || isInspectorMorphName(path.back()) ? nullptr : findMorphModel(graph,path,owner,root);
    if(!model || !owner) return nullptr;
    auto& group = model->getParameterGroup();
    if(!group.contains(path.back())) return nullptr;
    auto* p = dynamic_cast<ofxOceanodeAbstractParameter*>(&group.get(path.back()));
    return p && morphEditable(*model,*p,*owner,graph,root) ? p : nullptr;
}

// A reference sharing the inspector setting's value: it stays valid even if a
// listener rebuilds the node's inspector during the assignment.
std::shared_ptr<ofAbstractParameter> findMorphInspector(const MacroMixerSource::Graph& graph, const MorphPath& path) {
    if(path.empty() || !isInspectorMorphName(path.back())) return nullptr;
    ofxOceanodeNodeMacro* owner = nullptr; bool root = false;
    auto* model = findMorphModel(graph,path,owner,root);
    if(!model) return nullptr;
    const auto name = path.back().substr(inspectorMorphMark.size());
    auto& group = model->getInspectorParameterGroup();
    if(!group.contains(name)) return nullptr;
    return group.get(name).newReference();
}

template<typename T> T morphNumber(T a, T b, float t) {
    const double value = (1.0-double(t))*double(a) + double(t)*double(b);
    if constexpr(std::is_integral_v<T>) return T(std::clamp(std::round(value),
        double(std::numeric_limits<T>::lowest()),double(std::numeric_limits<T>::max())));
    else return T(value);
}
// A Log hint blends floats and float vectors geometrically: equal ratios per
// step, so compensating controls (a strength rising while a radius shrinks)
// keep their product monotonic instead of peaking half way. Only when every
// endpoint value is positive; otherwise the control glides linearly.
template<typename T> bool morphPositive(const T& value) {
    if constexpr(std::is_same_v<T,float>) return value > 0;
    else if constexpr(std::is_same_v<T,std::vector<float>>) {
        return !value.empty() && std::all_of(value.begin(),value.end(),[](float v) { return v > 0; });
    } else return false;
}
template<typename T> T morphLogDomain(T value, bool forward) {
    if constexpr(std::is_same_v<T,float>) return forward ? std::log(value) : std::exp(value);
    else if constexpr(std::is_same_v<T,std::vector<float>>) {
        for(auto& v : value) v = forward ? std::log(v) : std::exp(v);
        return value;
    } else return value;
}
// Log Blend (the mixer's control) scales a Log hint: 1 is the geometric
// glide, 0 the linear one, between them a mix of the two values.
template<typename T> T morphTowards(const T& linear, const T& geometric, float amount) {
    if constexpr(std::is_same_v<T,float>) return linear + (geometric - linear) * amount;
    else if constexpr(std::is_same_v<T,std::vector<float>>) {
        T value = linear;
        for(size_t i = 0; i < value.size() && i < geometric.size(); ++i) value[i] += (geometric[i] - value[i]) * amount;
        return value;
    } else return linear;
}
template<typename T> T morphValue(const T& a, const T& b, float t, bool discrete, bool logarithmic = false, float logBlend = 1) {
    if(t <= 0) return a;
    if(t >= 1) return b;
    if(discrete) return t < .5f ? a : b;
    if(logarithmic && logBlend > 0 && morphPositive(a) && morphPositive(b)) {
        auto geometric = morphLogDomain(morphValue(morphLogDomain(a,true),morphLogDomain(b,true),t,false,false),false);
        if(logBlend >= 1) return geometric;
        return morphTowards(morphValue(a,b,t,false,false),geometric,logBlend);
    }
    if constexpr(std::is_same_v<T,float> || std::is_same_v<T,int>) return morphNumber(a,b,t);
    else if constexpr(std::is_same_v<T,std::vector<float>> || std::is_same_v<T,std::vector<int>>) {
        if(a.size() != b.size()) return t < .5f ? a : b;
        T value; value.reserve(b.size());
        for(size_t i = 0; i < b.size(); ++i) value.push_back(morphNumber(a[i],b[i],t));
        return value;
    } else if constexpr(std::is_same_v<T,ofColor> || std::is_same_v<T,ofFloatColor>) {
        T value;
        for(size_t i = 0; i < 4; ++i) value[i] = morphNumber(a[i],b[i],t);
        return value;
    } else return t < .5f ? a : b;
}

using MorphEdges = std::set<std::vector<std::string>>;
MorphEdges savedEdges(const ofJson& connections) {
    MorphEdges edges;
    for(auto from=connections.begin(); from!=connections.end(); ++from)
        for(auto out=from.value().begin(); out!=from.value().end(); ++out)
            for(auto to=out.value().begin(); to!=out.value().end(); ++to)
                for(auto in=to.value().begin(); in!=to.value().end(); ++in)
                    edges.insert({from.key(),out.key(),to.key(),in.key()});
    return edges;
}
std::string morphNodeKey(ofxOceanodeNodeModel& model) {
    return escaped(model.nodeName())+"_"+std::to_string(model.getNumIdentifier());
}
MorphEdges liveEdges(ofxOceanodeContainer& container) {
    MorphEdges edges;
    for(const auto& cable : container.getAllConnections()) {
        auto& from=cable->getSourceParameter(); auto& to=cable->getSinkParameter();
        auto* a=from.getNodeModel(); auto* b=to.getNodeModel();
        if(!a || !b) throw std::runtime_error("Live Macro cables changed: a cable has lost one of its nodes");
        // A cable switched off in a canvas that runs was changed since
        // activation. In a deactivated Macro every cable is off: that is the
        // Macro's saved state, not an edit, and no reason to refuse a morph.
        if(!cable->getActive() && container.isActive())
            throw std::runtime_error("Live Macro cables changed: "+morphNodeKey(*a)+" / "+from.getName()+" -> "
                +morphNodeKey(*b)+" / "+to.getName()+" is switched off");
        edges.insert({morphNodeKey(*a),from.getName(),morphNodeKey(*b),to.getName()});
    }
    return edges;
}

MorphValue savedMorphValue(const MorphValue& prototype, const ofJson& json) {
    auto result=prototype;
    std::visit([&](auto& value) {
        using T=std::decay_t<decltype(value)>;
        if constexpr(std::is_same_v<T,std::vector<float>> || std::is_same_v<T,std::vector<int>>) {
            using Number=typename T::value_type;
            auto scalar=[](const ofJson& item)->Number {
                if(item.is_number() || item.is_boolean()) return item.get<Number>();
                if(item.is_string()) return Number(ofToFloat(item.get<std::string>()));
                throw std::runtime_error("Invalid saved morph vector");
            };
            value.clear();
            if(json.is_array()) for(const auto& item:json) value.push_back(scalar(item));
            else value.push_back(scalar(json));
        } else if constexpr(std::is_same_v<T,std::string>) {
            value=json.is_string() ? json.get<std::string>() : json.dump();
        } else {
            // Use an independent native parameter so OF's string/color/Boolean
            // preset encoding is decoded without firing any graph listeners.
            ofParameter<T> decoded; decoded.set("Morph",value);
            if constexpr(std::is_arithmetic_v<T>) {
                if(json.is_number() || json.is_boolean()) decoded=json.get<T>();
                else decoded.fromString(json.get<std::string>());
            } else decoded.fromString(json.is_string() ? json.get<std::string>() : json.dump());
            value=decoded.get();
        }
        if(!finiteMorph(value)) throw std::runtime_error("Non-finite saved morph control");
    },result.value);
    return result;
}

bool morphPortal(const ofJson& entry) { return entry.at("model").get<std::string>().rfind("Portal ",0)==0; }
// A saved Portal's bus: its type (model), Name and scope.
struct PortalBus {
    std::string model,name; bool local;
    bool operator==(const PortalBus& o) const { return model==o.model && name==o.name && local==o.local; }
};
PortalBus portalBus(const ofJson& entry) {
    const auto& settings=entry.at("settings");
    const auto local=settings.value("Local",ofJson(true));
    const auto model=entry.at("model").get<std::string>();
    return {model,settings.contains("Name") && settings.at("Name").is_string() ? settings.at("Name").get<std::string>() : model.substr(7),
            local.is_string() ? local.get<std::string>()!="0" && local.get<std::string>()!="false" : local!=ofJson(false)};
}

// Match instances before comparing settings. Saved IDs are local labels, not
// cross-preset identities. Named interfaces anchor the correspondence and
// port roles propagate it; a saved ID, then a model type unique on both
// sides, pair what is left, each as far as the cables allow.
using MorphMatches = std::map<std::string,std::string>; // target -> running
MorphMatches matchMorphNodes(const ofJson& original, const ofJson& target) {
    const auto& before=original.at("nodes"); const auto& after=target.at("nodes");
    MorphMatches matches; std::set<std::string> used;
    auto match=[&](const std::string& oldKey,const std::string& newKey) {
        const auto& a=before.at(oldKey); const auto& b=after.at(newKey);
        if(used.count(oldKey) || matches.count(newKey) || a.at("model")!=b.at("model")) return false;
        // A Portal is its bus: Portals on different buses are a removal and an
        // addition, never a renamed Portal, whatever their saved IDs or cables.
        if(morphPortal(a) && !(portalBus(a)==portalBus(b))) return false;
        used.insert(oldKey); matches.emplace(newKey,oldKey); return true;
    };
    std::map<std::string,std::vector<std::string>> oldTypes,newTypes,oldNames,newNames;
    auto index=[](const ofJson& nodes, auto& types, auto& names) {
        for(auto it=nodes.begin();it!=nodes.end();++it) {
            const auto model=it.value().at("model").template get<std::string>();
            types[model].push_back(it.key());
            if(model.rfind("Router ",0)==0 || model.rfind("Portal ",0)==0) {
                const auto& settings=it.value().at("settings");
                if(settings.contains("Name")) names[model+"/"+settings.at("Name").dump()+"/"+settings.value("Local",ofJson()).dump()].push_back(it.key());
            }
        }
    };
    index(before,oldTypes,oldNames); index(after,newTypes,newNames);
    for(const auto& entry:newNames) if(entry.second.size()==1 && oldNames[entry.first].size()==1)
        match(oldNames[entry.first].front(),entry.second.front());
    const auto a=savedEdges(original.at("connections")),b=savedEdges(target.at("connections"));
    auto propagate=[&]() {
        bool changed=false;
        // Work from a snapshot: discovering a match can add another anchor.
        const auto anchors=matches;
        for(const auto& anchor:anchors) {
            std::map<std::string,std::vector<std::string>> oldInputs,newInputs;
            for(const auto& e:a) if(e[2]==anchor.second) oldInputs[e[3]]=e;
            for(const auto& e:b) if(e[2]==anchor.first) newInputs[e[3]]=e;
            for(const auto& input:newInputs) {
                const auto old=oldInputs.find(input.first);
                if(old!=oldInputs.end() && old->second[1]==input.second[1])
                    changed=match(old->second[0],input.second[0]) || changed;
            }
            // A fan-out only identifies a counterpart if that port role is
            // unique on both sides. Never choose an arbitrary sibling.
            std::map<std::vector<std::string>,std::set<std::string>> oldOutputs,newOutputs;
            for(const auto& e:a) if(e[0]==anchor.second && !used.count(e[2]))
                oldOutputs[{e[1],before.at(e[2]).at("model").get<std::string>(),e[3]}].insert(e[2]);
            for(const auto& e:b) if(e[0]==anchor.first && !matches.count(e[2]))
                newOutputs[{e[1],after.at(e[2]).at("model").get<std::string>(),e[3]}].insert(e[2]);
            for(const auto& output:newOutputs) {
                const auto old=oldOutputs.find(output.first);
                if(output.second.size()==1 && old!=oldOutputs.end() && old->second.size()==1)
                    changed=match(*old->second.begin(),*output.second.begin()) || changed;
            }
        }
        return changed;
    };
    while(propagate()) {}
    // A saved ID is a tie-break for unanchored parts of the graph, never an
    // identity: a same-ID pair is kept only when its cables agree on at least
    // one neighbour role (a matched node on the same ports on both sides), or
    // when neither node has any cable. A node whose every neighbour differs
    // is an unrelated node reusing the ID (BLOOBS' Ranger_2, a shape driver in
    // one preset and a dead-end modulator in another): it stays a removal and
    // an addition, so its saved ranges never sweep through the new cables. A
    // Portal's bus and a Router's Name are their identity, checked in match().
    auto supported=[&](const std::string& key) {
        const auto model=after.at(key).at("model").get<std::string>();
        if(model.rfind("Router ",0)==0 || model.rfind("Portal ",0)==0) return true;
        std::vector<std::vector<std::string>> oldEdges,newEdges;
        for(const auto& e:a) if(e[0]==key || e[2]==key) oldEdges.push_back(e);
        for(const auto& e:b) if(e[0]==key || e[2]==key) newEdges.push_back(e);
        if(oldEdges.empty() && newEdges.empty()) return true;
        for(const auto& n:newEdges) for(const auto& o:oldEdges) {
            if(n[1]!=o[1] || n[3]!=o[3]) continue;
            const bool input=n[2]==key && o[2]==key, output=n[0]==key && o[0]==key;
            if(!input && !output) continue;
            const auto neighbour=matches.find(input ? n[0] : n[2]);
            if(neighbour!=matches.end() && neighbour->second==(input ? o[0] : o[2])) return true;
        }
        return false;
    };
    // The nodes a node reaches along its cables, one way: its neighbours, and
    // on through those `open` lets through.
    auto reach=[](const auto& edges,const std::string& key,bool upstream,auto&& open) {
        std::set<std::string> seen; std::vector<std::string> todo{key};
        while(!todo.empty()) {
            const auto at=todo.back(); todo.pop_back();
            for(const auto& e:edges) {
                if(e[upstream?2:0]!=at) continue;
                const auto& next=e[upstream?0:2];
                if(next==key || !seen.insert(next).second) continue;
                if(open(next)) todo.push_back(next);
            }
        }
        return seen;
    };
    // The only node of its model type on both sides is one node, whatever its
    // saved ID, unless its cables say it plays another role: both are cabled
    // upstream and downstream and, each way, what one reaches has nothing to
    // do with what the other does. Unmatched nodes are looked through (a node added to or removed
    // from the chain keeps its ends the same node), ports are not compared (a
    // rewired node is still that node), and two unmatched nodes of one model
    // may yet be each other (a part of the graph no interface reaches). So
    // BLOOBS' Ranger_2 is refused here as it is by ID, when it is the only
    // Ranger too, and a lone node between other neighbours is replaced, not
    // swept from one job's settings into the other's cables.
    auto contradicted=[&](const std::string& oldKey,const std::string& newKey) {
        const auto model=after.at(newKey).at("model").get<std::string>();
        if(model.rfind("Router ",0)==0 || model.rfind("Portal ",0)==0) return false;
        for(const bool upstream:{true,false}) {
            const auto olds=reach(a,oldKey,upstream,[&](const std::string& k){return !used.count(k);});
            const auto news=reach(b,newKey,upstream,[&](const std::string& k){return !matches.count(k);});
            // A side with no cable this way says nothing: a sink whose
            // driver was replaced, or a source sent elsewhere, is that node.
            if(olds.empty() || news.empty()) return false;
            for(const auto& n:news) {
                const auto known=matches.find(n);
                if(known!=matches.end()) { if(olds.count(known->second)) return false; continue; }
                const auto& kind=after.at(n).at("model");
                for(const auto& o:olds) if(!used.count(o) && before.at(o).at("model")==kind) return false;
            }
        }
        return true;
    };
    // Port roles above take precedence when an ID was reused for a different
    // role. Each kept pair can anchor further roles, which can support more
    // IDs; unique model types come last, when the IDs have said all they can,
    // so their neighbours are known by then.
    for(bool changed=true;changed;) {
        changed=false;
        for(auto it=after.begin();it!=after.end();++it)
            if(before.contains(it.key()) && !matches.count(it.key()) && !used.count(it.key()) && supported(it.key()))
                changed=match(it.key(),it.key()) || changed;
        if(changed) { while(propagate()) {} continue; }
        for(const auto& entry:newTypes) {
            const auto old=oldTypes.find(entry.first);
            if(entry.second.size()!=1 || old==oldTypes.end() || old->second.size()!=1) continue;
            const auto& oldKey=old->second.front(); const auto& newKey=entry.second.front();
            if(matches.count(newKey) || used.count(oldKey) || contradicted(oldKey,newKey)) continue;
            if(match(oldKey,newKey)) { changed=true; while(propagate()) {} }
        }
    }
    return matches;
}

// A matched node whose saved configuration cannot morph. Only that node is
// replaced: the running instance retires and the saved one is added, so the
// rest of the graph still morphs in place.
struct MorphNodeMismatch : std::runtime_error {
    MorphPath prefix; std::string key, reason;
    MorphNodeMismatch(const std::string& location,const std::string& reason,MorphPath prefix,std::string key)
        : std::runtime_error(location+": "+reason),prefix(std::move(prefix)),key(std::move(key)),reason(reason) {}
};
struct MorphSplit { std::string reason, replacement; };
using MorphSplits = std::map<std::pair<MorphPath,std::string>,MorphSplit>; // (container path, running key)

ofJson alignMorphDefinition(const ofJson& original, const ofJson& target, size_t depth=0,
                            MorphSplits* splits=nullptr, const MorphPath& prefix={}) {
    if(depth>=64) throw std::runtime_error("Macro matching nesting limit");
    auto matches=matchMorphNodes(original,target);
    const auto& before=original.at("nodes"); const auto& after=target.at("nodes");
    // Split nodes keep their role in matching above, so their neighbours still
    // pair up; only the pair itself becomes a removal and an addition.
    std::map<std::string,std::string> replaced; // target key -> running key
    if(splits) for(auto it=matches.begin();it!=matches.end();) {
        if(!splits->count({prefix,it->second})) { ++it; continue; }
        replaced.emplace(it->first,it->second); it=matches.erase(it);
    }
    std::set<std::string> occupied;
    for(auto it=before.begin();it!=before.end();++it) occupied.insert(it.key());
    for(const auto& match:matches) occupied.insert(match.second);
    // Unmatched target nodes are ordinary additions. A matched instance may
    // already occupy their saved ID, so give the addition a free runtime ID.
    for(auto it=after.begin();it!=after.end();++it) if(!matches.count(it.key())) {
        auto key=it.key(); int id=it.value().at("id").get<int>();
        const auto model=it.value().at("model").get<std::string>();
        while(occupied.count(key)) {
            if(id==std::numeric_limits<int>::max()) throw std::runtime_error("No free Macro node ID");
            key=escaped(model)+"_"+std::to_string(++id);
        }
        occupied.insert(key); matches.emplace(it.key(),key);
    }
    for(const auto& node:replaced) splits->at({prefix,node.second}).replacement=matches.at(node.first);
    auto result=target; result["nodes"]=ofJson::object(); result["connections"]=ofJson::object();
    for(auto it=after.begin();it!=after.end();++it) {
        const auto& key=matches.at(it.key()); auto entry=it.value();
        entry["id"]=std::stoi(key.substr(key.rfind('_')+1));
        // What the target's folder calls it, when the running node has another
        // number: its timelines name it so (morphAliases).
        if(key!=it.key()) entry["saved"]=it.key();
        if(before.contains(key) && before.at(key).contains("graph") && entry.contains("graph")) {
            auto path=prefix; path.push_back(before.at(key).at("model").get<std::string>());
            path.push_back(std::to_string(before.at(key).at("id").get<int>()));
            entry["graph"]=alignMorphDefinition(before.at(key).at("graph"),entry.at("graph"),depth+1,splits,path);
        }
        result["nodes"][key]=std::move(entry);
    }
    const auto& cables=target.at("connections");
    for(const auto& edge:savedEdges(cables)) result["connections"][matches.at(edge[0])][edge[1]][matches.at(edge[2])][edge[3]]=
        cables.at(edge[0]).at(edge[1]).at(edge[2]).at(edge[3]);
    return result;
}

void alignMorphValues(const ofJson& original,const ofJson& target,
                      const MacroMixerSource::MorphSnapshot& source, const MorphPath& oldPrefix,
                      const MorphPath& newPrefix,MacroMixerSource::MorphSnapshot& result) {
    if(oldPrefix.size()>=128) return;
    for(const auto& match:matchMorphNodes(original,target)) {
        const auto& a=original.at("nodes").at(match.second); const auto& b=target.at("nodes").at(match.first);
        auto oldPath=oldPrefix,newPath=newPrefix;
        oldPath.push_back(a.at("model").get<std::string>()); oldPath.push_back(std::to_string(a.at("id").get<int>()));
        newPath.push_back(b.at("model").get<std::string>()); newPath.push_back(std::to_string(b.at("id").get<int>()));
        if(a.contains("graph") && b.contains("graph")) {
            alignMorphValues(a.at("graph"),b.at("graph"),source,oldPath,newPath,result); continue;
        }
        for(auto value=source.lower_bound(oldPath);value!=source.end();++value) {
            const auto& path=value->first;
            if(path.size()<oldPath.size() || !std::equal(oldPath.begin(),oldPath.end(),path.begin())) break;
            if(path.size()!=oldPath.size()+1) continue;
            auto key=newPath; key.push_back(path.back()); result.emplace(std::move(key),value->second);
        }
    }
}

std::string morphLocation(const MorphPath& prefix,const std::string& node,const std::string& port="");
struct MorphContainerEdit {
    ofxOceanodeContainer* container;
    ofJson original, target;
    std::vector<std::string> added, removed;
    MorphPath path;
    // Matched nodes that blend their own saved state; changed: it differs
    // between the two saved patches.
    struct NodeMorph { std::string key; bool changed; };
    std::vector<NodeMorph> nodeMorphs;
    // Matched nodes whose published pins differ (morphPins).
    std::vector<std::string> pinMorphs;
    // Added Portals joining a live bus: they load without their saved value
    // and take the bus's, which the bus's own blend or driver then sets.
    std::set<std::string> joining;
};
// A whole nested Macro can be staged through native recall and retired as one
// unit. Edits to existing published interfaces/shared Portal services still need
// their own reconciliation strategy.
bool morphStageable(const ofJson& entry) {
    const auto model=entry.at("model").get<std::string>();
    return model.rfind("Router ",0)!=0 && model.rfind("Portal ",0)!=0;
}
// An unmatched Portal runs until completion or starts with the morph like any
// node. Added to a live bus, loading it would publish its saved value to the
// running patch's matching Portals at once.
bool morphPortalBusFree(ofxOceanodeContainer& container,const PortalBus& bus) {
    for(auto* portal:ofxOceanodeShared::getPortalsNamed(bus.name))
        if(portal->nodeName()==bus.model && portal->isLocal()==bus.local
           && (!bus.local || portal->getParents()==container.getCanvasID())) return false;
    return true;
}
bool morphPortalCabled(const MorphEdges& edges,const std::string& key) {
    return std::any_of(edges.begin(),edges.end(),[&](const auto& e) { return e[2]==key && e[3]=="Value"; });
}
// Why an added Portal on a live bus cannot join it, or empty when it can: with
// no cable of its own it takes the bus's value, which the target sets from
// another, cabled Portal anyway. Otherwise its value is the bus's.
std::string morphPortalJoin(const ofJson& target,const std::string& key) {
    const auto edges=savedEdges(target.at("connections"));
    if(morphPortalCabled(edges,key)) return "Added Portal drives a live Portal bus: "+key;
    const auto bus=portalBus(target.at("nodes").at(key));
    const auto& nodes=target.at("nodes");
    for(auto it=nodes.begin();it!=nodes.end();++it)
        if(it.key()!=key && morphPortal(it.value()) && portalBus(it.value())==bus && morphPortalCabled(edges,it.key())) return {};
    return "Added Portal sets a live Portal bus's value: "+key;
}

// A nested Macro whose Snapshot pin is cabled recalls that slot after its
// saved pins, so the slot's values are where its controls end, not the pins
// read above: the glide would otherwise take every control the running
// snapshot had changed back to the saved pins, over the snapshot the
// destination asks for. The slot is the destination value of what drives the
// pin when that is a control of this morph, and its running value otherwise.
// path names the Macro; its controls are already in values.
void applyMorphSnapshot(ofxOceanodeContainer& container, ofxOceanodeNodeMacro& macro, const MorphPath& prefix,
                        const MorphPath& path, MacroMixerSource::MorphSnapshot& values) {
    std::optional<int> slot;
    for(const auto& cable : container.getAllConnections()) {
        auto& to = cable->getSinkParameter();
        if(to.getName() != "Snapshot" || to.getNodeModel() != &macro) continue;
        auto& from = cable->getSourceParameter();
        if(auto* model = from.getNodeModel()) {
            auto key = prefix;
            key.push_back(model->nodeName()); key.push_back(std::to_string(model->getNumIdentifier())); key.push_back(from.getName());
            const auto found = values.find(key);
            if(found != values.end()) if(const auto* number = std::get_if<int>(&found->second.value)) slot = *number;
        }
        if(!slot && from.valueType() == typeid(int).name()) slot = from.cast<int>().getParameter().get();
        break;
    }
    const auto* snapshot = slot && *slot >= 0 ? macro.routerSnapshot(*slot) : nullptr;
    const auto child = macro.getContainer();
    if(!snapshot || !child) return;
    for(auto* node : child->getAllModules()) {
        auto& model = node->getNodeModel();
        auto* router = dynamic_cast<abstractRouter*>(&model);
        if(!router) continue;
        const auto saved = snapshot->routerValues.find(router->getNameParam().get());
        if(saved == snapshot->routerValues.end() || saved->second.value.is_null()) continue;
        auto key = path;
        key.push_back(model.nodeName()); key.push_back(std::to_string(model.getNumIdentifier())); key.push_back("Value");
        const auto control = values.find(key);
        if(control == values.end()) continue; // Cabled, excluded from snapshots, or not a control.
        // Read as a snapshot recall reads it (MacroRouterValueDispatch::applyValue):
        // whole numbers are stored as floats and rounded. Colours are stored in
        // another shape than a preset's and stay on the saved pin, as does any
        // value the control's type cannot read.
        try {
            auto json = saved->second.value;
            if(std::holds_alternative<ofColor>(control->second.value) || std::holds_alternative<ofFloatColor>(control->second.value)) continue;
            if(std::holds_alternative<int>(control->second.value)) json = int(std::round(json.get<float>()));
            else if(std::holds_alternative<std::vector<int>>(control->second.value)) {
                auto whole = ofJson::array();
                for(float v : json.get<std::vector<float>>()) whole.push_back(int(std::round(v)));
                json = std::move(whole);
            }
            control->second = savedMorphValue(control->second,json);
        } catch(const std::exception&) {}
    }
}

bool readMorphTarget(const MacroMixerSource::Graph& graph, ofxOceanodeContainer& container,
                     ofxOceanodeNodeMacro& owner, const ofJson& original, const ofJson& target,
                     const ofJson* overrides, const MorphPath& prefix,
                     MacroMixerSource::MorphSnapshot& values, std::vector<MorphContainerEdit>& edits) {
    if(prefix.size()>=128 || !original.is_object() || !target.is_object())
        throw std::runtime_error("Invalid or excessively nested Macro definition");
    const auto& before=original.at("nodes"); const auto& after=target.at("nodes");
    const auto nodes=container.getAllModules();
    std::set<std::string> liveNodes; for(auto* node:nodes) liveNodes.insert(morphNodeKey(node->getNodeModel()));
    for(const auto& key:liveNodes) if(!before.contains(key)) throw std::runtime_error(morphLocation(prefix,key)+": live node added since activation");
    for(auto it=before.begin();it!=before.end();++it) if(!liveNodes.count(it.key())) throw std::runtime_error(morphLocation(prefix,it.key())+": live node removed since activation");
    const auto expected=savedEdges(original.at("connections")),actual=liveEdges(container);
    if(expected!=actual) {
        auto all=expected; all.insert(actual.begin(),actual.end());
        for(const auto& edge:all) if(expected.count(edge)!=actual.count(edge))
            throw std::runtime_error(morphLocation(prefix,edge[2],edge[3])+": live cable differs ("+edge[0]+" / "+edge[1]+")");
    }
    MorphContainerEdit edit{&container,original,target,{},{},prefix,{}};
    for(auto it=before.begin();it!=before.end();++it) if(!after.contains(it.key())) {
        if(!morphStageable(it.value()) && !morphPortal(it.value())) throw std::runtime_error("Unmatched interface node removed: "+it.key());
        edit.removed.push_back(it.key());
    }
    for(auto it=after.begin();it!=after.end();++it) if(!before.contains(it.key())) {
        if(morphPortal(it.value())) {
            const auto bus=portalBus(it.value());
            if(!morphPortalBusFree(container,bus)) {
                // A Local bus is blended by its own plan (planPortalBuses).
                if(!bus.local) {
                    const auto reason=morphPortalJoin(target,it.key());
                    if(!reason.empty()) throw std::runtime_error(reason);
                }
                edit.joining.insert(it.key());
            }
        } else if(!morphStageable(it.value())) throw std::runtime_error("Unmatched interface node added: "+it.key());
        edit.added.push_back(it.key());
    }
    edits.push_back(std::move(edit));
    const size_t editIndex=edits.size()-1; // Nested Macros append their own edits.
    const auto snapshotDrivers=macroSnapshotDrivers(container);
    // Nested Macros kept by the morph, once every control here has been read
    // (what drives a Snapshot pin may come after the Macro it drives).
    std::vector<std::pair<ofxOceanodeNodeMacro*,MorphPath>> keptMacros;
    for(auto* node:nodes) {
        auto& model=node->getNodeModel(); const auto key=morphNodeKey(model);
        if(!before.contains(key)) return false;
        if(!after.contains(key)) continue;
        const auto& a=before.at(key); const auto& b=after.at(key);
        if(a.at("model")!=b.at("model") || a.at("id")!=b.at("id")) return false;
        auto oldConfig=a.at("settings"), newConfig=b.at("settings");
        const auto morphKeys=model.morphKeys();
        auto path=prefix; path.push_back(model.nodeName()); path.push_back(std::to_string(model.getNumIdentifier()));
        auto& params=model.getParameterGroup();
        for(int i=0;i<params.size();++i) {
            auto& p=params.get(i);
            // Retain node-owned registered keys for the saved-state comparison
            // below. Otherwise a count-only change disappears from the report.
            if(std::find(morphKeys.blended.begin(),morphKeys.blended.end(),p.getEscapedName())!=morphKeys.blended.end()) continue;
            // Router names and bounds define the Macro's interface. Inspectors
            // and unknown custom-save data also remain compatibility checks.
            if(dynamic_cast<abstractRouter*>(&model) && p.getName()!="Value") continue;
            if(model.nodeName().rfind("Portal ",0)==0 && p.getName()!="Value") continue;
            if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model)) {
                bool mirrored=false;
                if(auto child=macro->getContainer()) for(auto* n:child->getAllModules())
                    if(auto* router=dynamic_cast<abstractRouter*>(&n->getNodeModel())) mirrored|=router->getNameParam().get()==p.getName();
                // Active/Snapshot and other Macro lifecycle controls are not
                // router mirrors and cannot be silently discarded on reuse.
                if(!mirrored) continue;
            } else if(auto* parameter=dynamic_cast<ofxOceanodeAbstractParameter*>(&p)) {
                if(!parameter->hasInConnection() && !(parameter->getFlags()&ofxOceanodeParameterFlags_DisableInConnection)
                   && !captureMorph(*parameter)) continue; // Unsupported control/configuration.
                if(!parameter->hasInConnection() && model.morphHint(*parameter)==ofxOceanodeNodeModel::MorphHint::Structural) continue;
            }
            oldConfig.erase(p.getEscapedName()); newConfig.erase(p.getEscapedName());
        }
        // Ignore stale saved readouts when a node now correctly declares them
        // transient, settings that morph (inspectorMorphValue) and ones the
        // node drives itself (Skip). The rest, Structural ones and types that
        // cannot blend, are configuration and still require native recall.
        for(auto& inspector:model.getInspectorParameterGroup()) {
            const bool transient=!inspector->isSerializable() || inspector->isReadOnly();
            if(!transient && !inspectorMorphValue(model,*inspector)
               && model.inspectorMorphHint(*inspector)!=ofxOceanodeNodeModel::MorphHint::Skip) continue;
            oldConfig.erase(inspector->getEscapedName()); newConfig.erase(inspector->getEscapedName());
        }
        oldConfig.erase("expanded"); newConfig.erase("expanded");
        for(const auto& name:ofxOceanodeNode::nodeSettingsKeys()) { oldConfig.erase(name); newConfig.erase(name); }
        // Saved state the node blends itself, and saved keys without sound.
        for(const auto& name:morphKeys.ignored) { oldConfig.erase(name); newConfig.erase(name); }
        // Pins that follow the saved state compare as sets: a different set is
        // published and removed around the morph (morphPinsBegin/End) instead
        // of replacing the node. Their saved values belong to its own blend.
        const auto pinsA=model.morphPins(a.at("settings")),pinsB=model.morphPins(b.at("settings"));
        for(const auto* pins:{&pinsA,&pinsB}) for(const auto& name:*pins) { oldConfig.erase(name); newConfig.erase(name); }
        const bool pinsChanged=std::set<std::string>(pinsA.begin(),pinsA.end())!=std::set<std::string>(pinsB.begin(),pinsB.end());
        bool blendedChanged=false;
        for(const auto& name:morphKeys.blended) {
            blendedChanged|=oldConfig.value(name,ofJson())!=newConfig.value(name,ofJson());
            oldConfig.erase(name); newConfig.erase(name);
        }
        if(oldConfig!=newConfig) {
            std::set<std::string> fields;
            for(auto it=oldConfig.begin();it!=oldConfig.end();++it) fields.insert(it.key());
            for(auto it=newConfig.begin();it!=newConfig.end();++it) fields.insert(it.key());
            for(const auto& field:fields) if(!oldConfig.contains(field) || !newConfig.contains(field) || oldConfig.at(field)!=newConfig.at(field)) {
                const auto reason="saved configuration differs ("+field+")";
                // Routers and Portals publish interfaces and shared services;
                // they cannot run twice, so the whole graph falls back.
                if(morphStageable(a)) throw MorphNodeMismatch(morphLocation(prefix,key),reason,prefix,key);
                throw std::runtime_error(morphLocation(prefix,key)+": "+reason);
            }
        }
        if(!morphKeys.blended.empty()) {
            std::string reason;
            if(!model.morphCheck(b.at("settings"),reason)) {
                if(morphStageable(a)) throw MorphNodeMismatch(morphLocation(prefix,key),reason,prefix,key);
                throw std::runtime_error(morphLocation(prefix,key)+": "+reason);
            }
            edits[editIndex].nodeMorphs.push_back({key,blendedChanged});
        }
        if(pinsChanged) edits[editIndex].pinMorphs.push_back(key);
        if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model)) {
            if(!a.contains("graph") || !b.contains("graph") || !macro->getContainer()) return false;
            try {
                if(!readMorphTarget(graph,*macro->getContainer(),*macro,a.at("graph"),b.at("graph"),&b.at("settings"),path,values,edits)) return false;
            } catch(const MorphNodeMismatch&) {
                throw; // A node inside is split on its own.
            } catch(const std::runtime_error& e) {
                // The nested graph cannot morph in place (a Router added or
                // removed changes the Macro's pins, say): the whole Macro is
                // replaced, as it is when its saved pins differ, instead of
                // the whole graph falling back. The mixer's own interface
                // (the top level) still falls back.
                throw MorphNodeMismatch(morphLocation(prefix,key),"nested graph cannot morph in place ("+std::string(e.what())+")",prefix,key);
            }
            keptMacros.emplace_back(macro,path);
            continue;
        }
        for(int i=0;i<params.size();++i) {
            auto* p=dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get(i));
            if(!p || !morphEditable(model,*p,owner,graph,prefix.empty())) continue;
            const ofJson* saved=&b.at("settings"); std::string name=p->getEscapedName();
            if(auto* router=dynamic_cast<abstractRouter*>(&model)) {
                const auto pinName=router->getNameParam().get();
                if(overrides && owner.getParameterGroup().contains(pinName)) {
                    const auto& pin=owner.getParameterGroup().get(pinName);
                    if(overrides->contains(pin.getEscapedName())) { saved=overrides; name=pin.getEscapedName(); }
                }
            }
            if(!saved->contains(name) || saved->at(name).is_null()) continue;
            if(auto prototype=captureMorph(*p)) {
                const auto hint=model.morphHint(*p);
                prototype->discrete|=hint==ofxOceanodeNodeModel::MorphHint::Switch;
                prototype->logarithmic|=hint==ofxOceanodeNodeModel::MorphHint::Log;
                prototype->late=snapshotDrivers.count(p)!=0;
                auto control=path; control.push_back(p->getName());
                values.emplace(std::move(control),savedMorphValue(*prototype,saved->at(name)));
            }
        }
        const auto& settings=b.at("settings");
        for(auto& inspector:model.getInspectorParameterGroup()) {
            const auto name=inspector->getEscapedName();
            if(!settings.contains(name) || settings.at(name).is_null()) continue;
            if(auto prototype=inspectorMorphValue(model,*inspector)) {
                auto control=path; control.push_back(inspectorMorphName(inspector->getName()));
                values.emplace(std::move(control),savedMorphValue(*prototype,settings.at(name)));
            }
        }
    }
    for(const auto& kept:keptMacros) applyMorphSnapshot(container,*kept.first,prefix,kept.second,values);
    return true;
}
// A kept node at the top level that shares the audio island between the two
// sides of a changed audio cable, or empty (morphSharedIslandNode below).
std::string morphSharedIslandNode(const std::vector<MorphContainerEdit>& edits,std::string& reason);
// Aligns the target with the running graph and reads its controls. Each node
// whose configuration cannot morph is split off and the reading repeated.
// swapSharedAudio (Audio Servers: Alternate, swap shared): a kept node that
// would keep the audio island on the playing server is split off too, so the
// island is replaced wholesale and the incoming audio can start on a free
// server.
ofJson readSplitMorphTarget(const MacroMixerSource::Graph& graph,const ofJson& original,const ofJson& target,
                            MacroMixerSource::MorphSnapshot& values,std::vector<MorphContainerEdit>& edits,MorphSplits& splits,
                            bool swapSharedAudio=false) {
    for(;;) {
        auto aligned=alignMorphDefinition(original,target,0,&splits);
        values.clear(); edits.clear();
        try {
            if(!readMorphTarget(graph,*graph.container,*graph.macro,original,aligned,nullptr,{},values,edits))
                throw std::runtime_error("Incompatible live graph or saved configuration");
            if(swapSharedAudio) {
                std::string reason;
                const auto key=morphSharedIslandNode(edits,reason);
                if(!key.empty()) throw MorphNodeMismatch(morphLocation({},key),
                    "audio island is shared by both sides ("+reason+") and Audio Servers swaps shared audio, so it is swapped wholesale to start the incoming audio on a free server",{},key);
            }
            return aligned;
        } catch(const MorphNodeMismatch& mismatch) {
            // Each node is split once; a repeat means the split did not apply.
            if(!splits.emplace(std::make_pair(mismatch.prefix,mismatch.key),MorphSplit{mismatch.reason,""}).second) throw;
        }
    }
}
}

namespace {
ofxOceanodeNode* morphNode(ofxOceanodeContainer& container, const std::string& key) {
    for(auto* node:container.getAllModules()) if(morphNodeKey(node->getNodeModel())==key) return node;
    return nullptr;
}
ofxOceanodeAbstractParameter* morphPort(ofxOceanodeContainer& container, const std::string& key, const std::string& name) {
    auto* node=morphNode(container,key);
    if(!node || !node->getParameters().contains(name)) return nullptr;
    return dynamic_cast<ofxOceanodeAbstractParameter*>(&node->getParameters().get(name));
}
ofxOceanodeAbstractConnection* morphCable(ofxOceanodeContainer& container, const std::vector<std::string>& edge) {
    for(const auto& cable:container.getAllConnections()) {
        auto& a=cable->getSourceParameter(); auto& b=cable->getSinkParameter();
        if(a.getNodeModel() && b.getNodeModel() && morphNodeKey(*a.getNodeModel())==edge[0] &&
           a.getName()==edge[1] && morphNodeKey(*b.getNodeModel())==edge[2] && b.getName()==edge[3]) return cable.get();
    }
    return nullptr;
}
void removeMorphCable(ofxOceanodeAbstractConnection* cable) {
    if(cable) { cable->prepareForDestruction(); cable->deleteSelf(); }
}
void removeMorphNode(ofxOceanodeContainer& container, const std::string& key) {
    if(auto* node=morphNode(container,key)) {
        // Native cable destructors normally restore editable values. Structural
        // morph teardown must not write into nodes as they are being retired.
        for(size_t i=0;i<container.getAllConnections().size();) {
            auto* cable=container.getAllConnections()[i].get();
            if(cable->getSourceParameter().getNodeModel()==&node->getNodeModel() ||
               cable->getSinkParameter().getNodeModel()==&node->getNodeModel()) removeMorphCable(cable);
            else ++i;
        }
        node->deleteSelf();
    }
}
void verifyMorphGraph(ofxOceanodeContainer& container,const ofJson& definition,size_t depth=0) {
    if(depth>=64 || container.getAllModules().size()!=definition.at("nodes").size() ||
       liveEdges(container)!=savedEdges(definition.at("connections")))
        throw std::runtime_error("Added Macro graph did not load completely");
    for(auto* node:container.getAllModules()) {
        auto& model=node->getNodeModel(); const auto key=morphNodeKey(model);
        if(!definition.at("nodes").contains(key)) throw std::runtime_error("Added Macro node identities differ");
        if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model)) {
            const auto& entry=definition.at("nodes").at(key);
            if(!entry.contains("graph") || !macro->getContainer()) throw std::runtime_error("Added nested Macro is unavailable");
            verifyMorphGraph(*macro->getContainer(),entry.at("graph"),depth+1);
        }
    }
}
std::string morphLocation(const MorphPath& prefix,const std::string& node,const std::string& port) {
    std::string result;
    for(size_t i=0;i+1<prefix.size();i+=2) result+=prefix[i]+" "+prefix[i+1]+" / ";
    result+=node; if(!port.empty()) result+=" / "+port; return result;
}
MacroMixerMorphPolicy resolveMorphPolicy(const std::string& type,const MacroMixerMorphPolicies& policies,bool discrete=false) {
    const auto found=policies.find(type);
    const auto& policy=MacroMixerMixing::registry().policy(type,found!=policies.end() ? found->second.policy : discrete ? "switch" : type=="Texture" ? "crossfade" : "");
    return {policy.id,policy.options(found==policies.end() ? ofJson::object() : found->second.options)};
}
// A saved vector control blends by its type's Mix/Morph policy (by default
// Resample / changing length), so vectors of different lengths glide too.
template<typename T> T morphControl(const T& a,const T& b,float t,bool discrete,const MacroMixerMorphPolicies& policies,bool logarithmic=false,float logBlend=1) {
    if constexpr(std::is_same_v<T,std::vector<float>> || std::is_same_v<T,std::vector<int>>) {
        if(!discrete && t>0 && t<1) {
            const std::string type=std::is_same_v<T,std::vector<float>> ? "Float Vector" : "Integer Vector";
            // A Log hint runs the policy on logarithms too, so a resampled
            // vector still glides geometrically, scaled by Log Blend.
            const bool log=logarithmic && logBlend>0 && morphPositive(a) && morphPositive(b);
            try {
                const auto policy=resolveMorphPolicy(type,policies);
                auto value=std::get<T>(MacroMixerMixing::registry().mix(type,policy.policy,a,b,t,policy.options));
                if(log) {
                    auto geometric=morphLogDomain(std::get<T>(MacroMixerMixing::registry().mix(type,policy.policy,
                        morphLogDomain(a,true),morphLogDomain(b,true),t,policy.options)),false);
                    value=logBlend>=1 ? std::move(geometric) : morphTowards(value,geometric,logBlend);
                }
                return value;
            } catch(const std::exception&) {} // Beyond the policies' limits: native interpolation.
        }
    }
    return morphValue(a,b,t,discrete,logarithmic,logBlend);
}
struct MorphCablePlan {
    ofxOceanodeAbstractParameter* sink=nullptr;
    std::optional<MorphValue> target,editable;
    std::string type;
    MacroMixerMorphPolicy policy;
};
// savedKey names the target node holding the saved value when it differs from
// the sink's: a Portal bus plan previews against a live Portal of the bus.
MorphCablePlan planMorphCable(ofxOceanodeContainer& c,const ofJson& target,const std::string& key,const std::string& name,
                             const std::vector<std::string>& a,const std::vector<std::string>& b,const MacroMixerMorphPolicies& policies,bool preview=false,
                             const std::string& savedKey={}) {
    MorphCablePlan plan; auto* sink=plan.sink=morphPort(c,key,name);
    if(!sink || sink->isReadOnly() || (sink->getFlags() & (ofxOceanodeParameterFlags_DisableInConnection | ofxOceanodeParameterFlags_ReadOnly)))
        throw std::runtime_error("Changed cable targets a protected/calculated parameter");
    if(auto* model=sink->getNodeModel()) {
        // Local Portal buses are planned whole (planPortalBuses).
        if(model->nodeName().rfind("Portal ",0)==0 && savedKey.empty()) throw std::runtime_error("Changed Portal service wiring");
        if(auto* router=dynamic_cast<abstractRouter*>(model)) if(router->isExcludeFromSnapshot()) throw std::runtime_error("Changed snapshot-excluded router wiring");
    }
    plan.type=MacroMixerMixing::portType(*sink);
    auto prototype=captureMorph(*sink);
    if(!prototype && plan.type.empty()) throw std::runtime_error("Changed cable uses an unsupported control type");
    if(!plan.type.empty()) {
        plan.policy=resolveMorphPolicy(plan.type,policies,prototype && prototype->discrete);
        const auto& policy=MacroMixerMixing::registry().policy(plan.type,plan.policy.policy);
        if(policy.createProcessor && (!policy.ready || !policy.retire))
            throw std::runtime_error("Changed "+plan.type+" connection policy lacks backend readiness/retirement support");
    }
    if(prototype) {
        const auto& settings=target.at("nodes").at(savedKey.empty() ? key : savedKey).at("settings");
        // A pin the target does not publish ends on its control's saved value.
        ofJson savedValue=settings.value(sink->getEscapedName(),ofJson());
        if(savedValue.is_null()) if(auto* model=sink->getNodeModel()) {
            ofJson pinValue;
            if(model->morphPinValue(settings,sink->getEscapedName(),pinValue)) savedValue=pinValue;
        }
        const bool saved=!savedValue.is_null();
        if(!saved && (a.empty() || b.empty())) throw std::runtime_error("Changed cable lacks a fixed endpoint value");
        if((sink->getFlags()&ofxOceanodeParameterFlags_DisableSavePreset) && (a.empty() || b.empty()))
            throw std::runtime_error("Transient input needs live sources at both endpoints");
        plan.target=saved ? savedMorphValue(*prototype,savedValue) : *prototype;
        if(!saved) std::visit([&](auto& value) { using T=std::decay_t<decltype(value)>; value=sink->cast<T>().getDefaultValue(); },plan.target->value);
        plan.editable=*prototype;
        if(!a.empty()) {
            auto* cable=morphCable(c,a); ofJson editable=ofJson::object();
            if(!cable || !cable->serializeBeforeConnectionValue(editable) || !editable.contains(sink->getEscapedName()))
                throw std::runtime_error("Cannot retain origin cable's editable value");
            plan.editable=savedMorphValue(*prototype,editable.at(sink->getEscapedName()));
        }
    } else if(plan.type!="Texture" && plan.type!=MacroMixerMixing::triggerType
              && !MacroMixerMixing::registry().policy(plan.type,plan.policy.policy).createProcessor && (a.empty() || b.empty()))
        throw std::runtime_error("Changed "+plan.type+" connection needs live sources at both endpoints");
    for(const auto& edge:{a,b}) if(!edge.empty()) {
        auto* source=morphPort(c,edge[0],edge[1]);
        if(!source && preview && target.at("nodes").contains(edge[0])) continue;
        if(!source) throw std::runtime_error("Changed cable source is unavailable");
        if(plan.target) {
            const auto value=captureMorph(*source);
            const auto numeric=[](size_t i) { return i==0 || i==1 || i==4 || i==5; };
            if(!value || (value->value.index()!=plan.target->value.index() && !(numeric(value->value.index())&&numeric(plan.target->value.index()))))
                throw std::runtime_error("Changed cable has incompatible signal types");
        } else if(MacroMixerMixing::portType(*source)!=plan.type) throw std::runtime_error("Changed cable has incompatible signal types");
    }
    return plan;
}
// A Local Portal bus the running graph uses and the target changes. One of its
// Portals (carrier) takes the blend like a changed cable into its Value, from
// the origin's driver (or the live bus value) to the target's driver (or its
// saved value); the bus spreads it to every matching Portal.
struct PortalBusPlan {
    std::string name, carrier, live; // live: a running Portal of the bus, for previews
    std::vector<std::string> a,b;    // driver edges; empty: the value itself
    std::string reason;              // why the bus cannot blend
};
struct PortalBusPlans {
    std::vector<PortalBusPlan> buses;
    std::set<std::pair<std::string,std::string>> owned; // Portal Value inputs the plans handle
};
PortalBusPlans planPortalBuses(ofxOceanodeContainer& c,const MorphContainerEdit& edit) {
    struct Bus { std::vector<std::string> before,after; };
    std::map<std::pair<std::string,std::string>,Bus> buses; // (model, Name)
    const auto& before=edit.original.at("nodes"); const auto& after=edit.target.at("nodes");
    for(auto it=before.begin();it!=before.end();++it) if(morphPortal(it.value())) {
        const auto bus=portalBus(it.value());
        if(bus.local) buses[{bus.model,bus.name}].before.push_back(it.key());
    }
    for(auto it=after.begin();it!=after.end();++it) if(morphPortal(it.value())) {
        const auto bus=portalBus(it.value());
        const auto found=buses.find({bus.model,bus.name});
        if(bus.local && found!=buses.end()) found->second.after.push_back(it.key());
    }
    PortalBusPlans result;
    if(buses.empty()) return result;
    // Cables into a Value, by sink node; parsed once per container.
    std::map<std::string,MorphEdges> oldValues,newValues;
    for(const auto& edge:savedEdges(edit.original.at("connections"))) if(edge[3]=="Value") oldValues[edge[2]].insert(edge);
    for(const auto& edge:savedEdges(edit.target.at("connections"))) if(edge[3]=="Value") newValues[edge[2]].insert(edge);
    const auto drivers=[](const std::map<std::string,MorphEdges>& values,const std::vector<std::string>& keys) {
        MorphEdges result;
        for(const auto& key:keys) if(const auto found=values.find(key);found!=values.end()) result.insert(found->second.begin(),found->second.end());
        return result;
    };
    for(const auto& entry:buses) {
        const auto& bus=entry.second; const auto& name=entry.first.second;
        for(const auto& key:bus.before) result.owned.insert({key,"Value"});
        for(const auto& key:bus.after) result.owned.insert({key,"Value"});
        if(bus.after.empty()) continue; // Removed Portals keep the bus until completion.
        const auto a=drivers(oldValues,bus.before),b=drivers(newValues,bus.after);
        if(a==b && !a.empty()) continue; // The same cables drive it.
        PortalBusPlan plan{name};
        if(a.size()>1 || b.size()>1) {
            plan.reason="Portal bus "+name+" changes drivers with several cabled Portals";
            result.buses.push_back(std::move(plan)); continue;
        }
        if(!b.empty()) plan.carrier=(*b.begin())[2];
        else for(const auto& key:bus.after) if(before.contains(key)) { plan.carrier=key; break; }
        if(plan.carrier.empty()) plan.carrier=bus.after.front();
        plan.live=before.contains(plan.carrier) ? plan.carrier : bus.before.front();
        if(!a.empty()) plan.a=*a.begin();
        if(!b.empty()) plan.b=*b.begin();
        if(a.empty() && b.empty()) {
            // A value bus: its Portals set it from their saved value.
            const auto saved=after.at(plan.carrier).at("settings").value("Value",ofJson());
            bool agree=true;
            for(const auto& key:bus.after) agree&=after.at(key).at("settings").value("Value",ofJson())==saved;
            if(!agree) { plan.reason="Portal bus "+name+" has different saved values"; result.buses.push_back(std::move(plan)); continue; }
            auto* port=morphPort(c,plan.live,"Value");
            const auto current=port ? captureMorph(*port) : std::nullopt;
            if(saved.is_null() || !current) continue; // Triggers and resources hold no value.
            try { if(savedMorphValue(*current,saved).value==current->value) continue; }
            catch(const std::exception& e) { plan.reason="Portal bus "+name+": "+e.what(); }
        }
        result.buses.push_back(std::move(plan));
    }
    return result;
}
void writeMorphControl(ofxOceanodeAbstractParameter& p, const MorphValue& control, bool silent) {
    std::visit([&](const auto& value) {
        using T=std::decay_t<decltype(value)>;
        if(p.valueType()!=typeid(T).name()) throw std::runtime_error("Changed morph sink type");
        auto parameter=p.cast<T>().getParameter();
        if(parameter.get()!=value) {
            if(silent) parameter.setWithoutEventNotifications(value);
            else parameter=value;
        }
    },control.value);
}
void detachMorphProxy(ofxOceanodeAbstractParameter& p) {
    if(p.hasInConnection()) p.getInConnection()->prepareForDestruction();
    for(auto* cable:p.getOutConnections()) cable->prepareForDestruction();
    p.removeAllConnections();
}
// Whether a saved node carries a placement type's signals: the model itself
// (an SC node), or a nested Macro holding one.
bool morphCarries(const ofJson& entry,const MacroMixerMixing::PlacementHooks& hooks,int depth=0) {
    if(depth>64 || !entry.is_object() || !entry.contains("model") || !entry.at("model").is_string()) return false;
    if(hooks.carries(entry.at("model").get<std::string>())) return true;
    if(!entry.contains("graph") || !entry.at("graph").is_object() || !entry.at("graph").contains("nodes")) return false;
    const auto& nodes=entry.at("graph").at("nodes");
    for(auto it=nodes.begin();it!=nodes.end();++it) if(morphCarries(it.value(),hooks,depth+1)) return true;
    return false;
}
// Why a changed cable of a placement type (ScBus) cannot start its new side on
// another backend instance, or empty when its island is replaced wholesale:
// the cable feeds a top-level Router with nothing after it, every audio node
// upstream of its new side is added and every one upstream of its old side is
// removed. A node kept on both sides would have to run on both servers at once
// and be built again at completion. Control cables (Rangers, Portals, an
// envelope into a Gate) are followed no further: they never pull audio nodes.
std::string morphIslandReason(const MorphContainerEdit& edit,const std::string& key,const std::vector<std::string>& a,
                              const std::vector<std::string>& b,const MacroMixerMixing::PlacementHooks& hooks,std::string* sharedKey=nullptr) {
    if(!edit.path.empty()) return morphLocation(edit.path,key)+" is inside a nested Macro";
    const auto& sink=edit.target.at("nodes").at(key);
    if(sink.at("model").get<std::string>().rfind("Router ",0)!=0) return key+" plays both sides";
    for(const auto* definition:{&edit.original,&edit.target})
        for(const auto& edge:savedEdges(definition->at("connections"))) if(edge[0]==key) return key+" feeds other nodes";
    const auto side=[&](const std::vector<std::string>& edge,const ofJson& definition,const std::vector<std::string>& moving) -> std::string {
        if(edge.empty()) return {};
        const std::set<std::string> island(moving.begin(),moving.end());
        const auto edges=savedEdges(definition.at("connections"));
        const auto& nodes=definition.at("nodes");
        std::set<std::string> seen; std::vector<std::string> stack{edge[0]};
        while(!stack.empty()) {
            const auto node=stack.back(); stack.pop_back();
            if(!seen.insert(node).second) continue;
            if(!island.count(node)) { if(sharedKey) *sharedKey=node; return node+" is shared by both sides"; }
            for(const auto& e:edges) if(e[2]==node && nodes.contains(e[0]) && morphCarries(nodes.at(e[0]),hooks)) stack.push_back(e[0]);
        }
        return {};
    };
    auto reason=side(a,edit.original,edit.removed);
    if(reason.empty()) reason=side(b,edit.target,edit.added);
    return reason;
}
// The morph's changed cables of a placement type: how many there are and, when
// one cannot move its island to another instance, why (empty: all can).
std::string morphSharedIslandNode(const std::vector<MorphContainerEdit>& edits,std::string& reason) {
    for(const auto& edit:edits) {
        if(!edit.path.empty()) continue;
        std::map<std::pair<std::string,std::string>,std::vector<std::string>> before,after;
        for(const auto& edge:savedEdges(edit.original.at("connections"))) before[{edge[2],edge[3]}]=edge;
        for(const auto& edge:savedEdges(edit.target.at("connections"))) after[{edge[2],edge[3]}]=edge;
        auto inputs=before; for(const auto& item:after) inputs.emplace(item.first,item.second);
        for(const auto& input:inputs) {
            const auto& key=input.first.first;
            const auto a=before.count(input.first)?before.at(input.first):std::vector<std::string>{};
            const auto b=after.count(input.first)?after.at(input.first):std::vector<std::string>{};
            if(a==b || !edit.original.at("nodes").contains(key) || !edit.target.at("nodes").contains(key)) continue;
            auto* sink=morphPort(*edit.container,key,input.first.second);
            if(!sink) continue;
            const auto* hooks=MacroMixerMixing::registry().placement(MacroMixerMixing::portType(*sink));
            if(!hooks) continue;
            std::string shared;
            const auto why=morphIslandReason(edit,key,a,b,*hooks,&shared);
            // Only a node kept on both sides that the morph can replace on its own.
            if(shared.empty() || !edit.original.at("nodes").contains(shared) || !edit.target.at("nodes").contains(shared)
               || !morphStageable(edit.target.at("nodes").at(shared))) continue;
            reason=why; return shared;
        }
    }
    return {};
}
std::string morphIslandsReason(const std::vector<MorphContainerEdit>& edits,size_t& count) {
    count=0; std::string reason;
    for(const auto& edit:edits) {
        std::map<std::pair<std::string,std::string>,std::vector<std::string>> before,after;
        for(const auto& edge:savedEdges(edit.original.at("connections"))) before[{edge[2],edge[3]}]=edge;
        for(const auto& edge:savedEdges(edit.target.at("connections"))) after[{edge[2],edge[3]}]=edge;
        auto inputs=before; for(const auto& item:after) inputs.emplace(item.first,item.second);
        for(const auto& input:inputs) {
            const auto& key=input.first.first;
            const auto a=before.count(input.first)?before.at(input.first):std::vector<std::string>{};
            const auto b=after.count(input.first)?after.at(input.first):std::vector<std::string>{};
            if(a==b || !edit.original.at("nodes").contains(key) || !edit.target.at("nodes").contains(key)) continue;
            auto* sink=morphPort(*edit.container,key,input.first.second);
            if(!sink) continue;
            const auto* hooks=MacroMixerMixing::registry().placement(MacroMixerMixing::portType(*sink));
            if(!hooks) continue;
            ++count;
            if(reason.empty()) reason=morphIslandReason(edit,key,a,b,*hooks);
        }
    }
    return reason;
}
struct MorphSignal {
    virtual ~MorphSignal() = default;
    virtual void progress(float t)=0;
    virtual void draw() {}
    virtual bool ready() const { return true; }
    virtual void retire(const std::shared_ptr<void>&) {}
    virtual void disconnect()=0;
    virtual void constant(bool destination, bool silent=false)=0;
    // The target has no cable into the sink and its timelines drive it: the
    // blend ends on what they write, not on the value saved with the node (a
    // preset saved away from where its timeline starts holds another one, and
    // the sink would step from it onto the timeline at completion). The
    // blend's cable into the sink goes, since a Project Track leaves a cabled
    // input alone; the signal sets the sink itself, and the sink's automation
    // filter hands every timeline value to the blend's destination side.
    // False when this signal cannot (the cable stays, as before).
    virtual bool follow(const std::shared_ptr<MorphSignal>&,ofxOceanodeAbstractParameter&) { return false; }
};
template<typename T> struct TypedMorphSignal : MorphSignal {
    ofParameter<T> a,b,out,sink;
    ofxOceanodeParameter<T> inputA,inputB,output;
    ofEventListeners listeners;
    T saved;
    float t=0;
    bool discrete=false, logarithmic=false, valid=true, publishing=false;
    float logBlend=1;
    TypedMorphSignal(ofxOceanodeAbstractParameter& p, const MorphValue& target)
    :sink(p.cast<T>().getParameter()),saved(std::get<T>(target.value)),discrete(target.discrete),logarithmic(target.logarithmic) {
        a.set("Origin",sink.get()); b.set("Destination",saved); out.set("Blend",sink.get());
        inputA.bindParameter(a); inputB.bindParameter(b); output.bindParameter(out);
        listeners.push(a.newListener([this](T&) { refresh(); }));
        listeners.push(b.newListener([this](T&) { refresh(); }));
    }
    ~TypedMorphSignal() override { disconnect(); }
    void refresh() {
        // Feedback cables can return to this input while it publishes. Native
        // ofParameter suppresses recursive events too; retain the same boundary.
        if(publishing) return;
        const auto value=morphValue(a.get(),b.get(),t,discrete,logarithmic,logBlend);
        valid=finiteMorph(value);
        if(valid && out.get()!=value) {
            publishing=true;
            try { out=value; } catch(...) { publishing=false; throw; }
            publishing=false;
        }
    }
    void progress(float value) override {
        t=value; refresh();
        if(!valid) throw std::runtime_error("Non-finite changed-cable morph signal");
    }
    void disconnect() override {
        listeners.unsubscribeAll();
        detachMorphProxy(output); detachMorphProxy(inputA); detachMorphProxy(inputB);
    }
    void constant(bool destination, bool silent=false) override {
        const auto& value=destination ? saved : a.get();
        if(sink.get()!=value) {
            if(silent) sink.setWithoutEventNotifications(value);
            else sink=value;
        }
    }
};
// A changed cable into a void input. Events pass as they happen, inside the
// graph's own update; the policy decides from this frame's counts per side, so
// a missing side contributes nothing and the policy never invents an event.
struct TriggerMorphSignal : MorphSignal {
    MacroMixerMorphPolicy policy;
    ofParameter<void> a,b,out;
    ofxOceanodeParameter<void> inputA,inputB,output;
    ofEventListeners listeners;
    int firedA=0, firedB=0, passed=0;
    float t=0;
    explicit TriggerMorphSignal(const MacroMixerMorphPolicy& policy):policy(policy) {
        a.set("Origin"); b.set("Destination"); out.set("Blend");
        inputA.bindParameter(a); inputB.bindParameter(b); output.bindParameter(out);
        listeners.push(a.newListener([this] { fire(firedA); }));
        listeners.push(b.newListener([this] { fire(firedB); }));
    }
    ~TriggerMorphSignal() override { disconnect(); }
    void fire(int& side) {
        side=std::min(side+1,MacroMixerMixing::maxTriggers);
        const auto total=MacroMixerMixing::triggerCount(MacroMixerMixing::registry().mix(MacroMixerMixing::triggerType,policy.policy,
            MacroMixerMixing::triggers(firedA),MacroMixerMixing::triggers(firedB),t,policy.options));
        while(passed<total) { ++passed; out.trigger(); }
    }
    // Called once per frame before the graph updates; counts restart with it.
    void progress(float value) override { t=value; firedA=firedB=passed=0; }
    void disconnect() override {
        listeners.unsubscribeAll();
        detachMorphProxy(output); detachMorphProxy(inputA); detachMorphProxy(inputB);
    }
    void constant(bool,bool) override {} // Rewiring never fires the sink.
};
struct PolicyMorphSignal : MorphSignal {
    std::string type; MacroMixerMorphPolicy policy;
    std::shared_ptr<ofxOceanodeAbstractParameter> inputA,inputB,output;
    ofParameterGroup inputs;
    ofEventListener listener;
    MacroMixerMixing::Policy::Function renderer,processor;
    std::function<void(const MacroMixerMixing::Value&,bool)> writeSink;
    MacroMixerMixing::Value saved;
    float t=0; bool publishing=false;
    bool following=false; // follow(): the sink is set here, its destination comes from a timeline.
    std::string failure;
    // The graph's placement when the morph moves its new audio island to
    // another instance: stamped on both sides, so the processor places the
    // origin's side on the graph's instance and the target's on `incoming`.
    std::shared_ptr<MacroMixerMixing::Placement> placement;
    PolicyMorphSignal(ofxOceanodeContainer& container,const std::string& key,const std::string& name,const MorphCablePlan& plan)
    :type(plan.type),policy(plan.policy),saved(MacroMixerMixing::neutral(type)) {
        auto a=MacroMixerMixing::readPort(type,*plan.sink);
        if(plan.target) std::visit([&](const auto& value) {
            using T=std::decay_t<decltype(value)>;
            if constexpr(std::is_constructible_v<MacroMixerMixing::Value,T>) saved=value;
        },plan.target->value);
        inputA=MacroMixerMixing::makePort(type,"Origin",a);
        inputB=MacroMixerMixing::makePort(type,"Destination",saved);
        output=MacroMixerMixing::makePort(type,"Blend",a);
        inputs.add(*inputA); inputs.add(*inputB);
        writeSink=[&container,key,name,type=type](const MacroMixerMixing::Value& value,bool silent) {
            if(auto* p=morphPort(container,key,name)) if(MacroMixerMixing::portType(*p)==type) MacroMixerMixing::writePort(type,*p,value,silent);
        };
        const auto& definition=MacroMixerMixing::registry().policy(type,policy.policy);
        if(definition.createRenderer) renderer=definition.createRenderer();
        if(definition.createProcessor) processor=definition.createProcessor();
        listener=inputs.parameterChangedE().newListener([this](ofAbstractParameter&) { if(!renderer && !processor) refresh(); });
    }
    ~PolicyMorphSignal() override { disconnect(); }
    void refresh() {
        if(publishing) return;
        publishing=true;
        try {
            auto a=MacroMixerMixing::readPort(type,*inputA),b=MacroMixerMixing::readPort(type,*inputB);
            MacroMixerMixing::Registry::validate(type,a); MacroMixerMixing::Registry::validate(type,b);
            if(placement && processor) { MacroMixerMixing::place(a,placement); MacroMixerMixing::place(b,placement); }
            auto result=renderer ? renderer(a,b,t,policy.options) : processor ? processor(a,b,t,policy.options) : MacroMixerMixing::registry().mix(type,policy.policy,a,b,t,policy.options);
            MacroMixerMixing::Registry::validate(type,result);
            MacroMixerMixing::writePort(type,*output,result); failure.clear();
            if(following) writeSink(result,false); // No cable carries it there.
        } catch(const std::exception& e) { failure=e.what(); }
        publishing=false;
    }
    // A timeline's value for the sink: the blend's destination from now on.
    // What the timeline then writes is the blend, which the sink already has.
    template<typename T> T destination(const T& value) {
        if(!following) return value;
        try {
            const MacroMixerMixing::Value next=value;
            MacroMixerMixing::Registry::validate(type,next);
            MacroMixerMixing::writePort(type,*inputB,next);
        } catch(const std::exception&) {} // Not a value of the type: the destination stays.
        refresh();
        const auto blend=MacroMixerMixing::readPort(type,*output);
        return std::holds_alternative<T>(blend) ? std::get<T>(blend) : value;
    }
    template<typename T> void followAs(ofxOceanodeAbstractParameter& sink,const std::weak_ptr<MorphSignal>& self) {
        sink.cast<T>().setAutomationFilter([self](const T& value) {
            const auto held=self.lock();
            return held ? static_cast<PolicyMorphSignal&>(*held).destination(value) : value;
        });
    }
    bool follow(const std::shared_ptr<MorphSignal>& self,ofxOceanodeAbstractParameter& sink) override {
        if(renderer || processor || MacroMixerMixing::portType(sink)!=type) return false;
        const std::weak_ptr<MorphSignal> weak=self;
        if(type=="Float") followAs<float>(sink,weak);
        else if(type=="Float Vector") followAs<std::vector<float>>(sink,weak);
        else if(type=="Integer") followAs<int>(sink,weak);
        else if(type=="Integer Vector") followAs<std::vector<int>>(sink,weak);
        else return false;
        detachMorphProxy(*output); // The sink keeps the value the cable gave it.
        following=true;
        return true;
    }
    void progress(float value) override { t=value; if(!renderer) { refresh(); if(!failure.empty()) throw std::runtime_error(failure); } }
    void draw() override { if(renderer) { MacroMixerMixing::drawIsolated([&] { refresh(); }); if(!failure.empty()) throw std::runtime_error(failure); } }
    bool ready() const override {
        if(!processor) return true;
        const auto value=MacroMixerMixing::readPort(type,*output);
        MacroMixerMixing::Registry::validate(type,value);
        return MacroMixerMixing::registry().policy(type,policy.policy).ready(value);
    }
    void retire(const std::shared_ptr<void>& lease) override {
        if(processor) MacroMixerMixing::registry().policy(type,policy.policy).retire(MacroMixerMixing::readPort(type,*output),lease);
    }
    void disconnect() override {
        listener.unsubscribe();
        detachMorphProxy(*output); detachMorphProxy(*inputA); detachMorphProxy(*inputB);
        ended=following; following=false; // A filter left on the sink passes values through.
    }
    bool ended=false; // It followed a timeline until disconnect(): the destination is the timeline's.
    void constant(bool destination,bool silent=false) override {
        // The new native cable immediately supplies a resource endpoint. Never
        // preserve a borrowed address as its editable disconnect value.
        // A followed timeline's last value is the destination, so the sink
        // does not step back to the saved one before the timeline writes again.
        writeSink(destination ? (ended ? MacroMixerMixing::readPort(type,*inputB) : saved) : MacroMixerMixing::readPort(type,*inputA),silent);
    }
};
}

// Owns temporary control cables outside the saved graph. Native connections
// perform scalar/vector conversions and event propagation into the blend inputs;
// the blend output drives the ordinary sink (including mirrored Macro pins).
// Destruction rolls back topology before Graph destroys its native containers.
struct MacroMixerMorphTopology {
    float logBlend=1; // The mixer's Log Blend for this morph's cable blends.
    // The graph's placement. spread: this morph starts its new audio island
    // on another instance (Audio Servers: Alternate and every changed audio
    // cable swaps an island wholesale, morphIslandsReason).
    std::shared_ptr<MacroMixerMixing::Placement> placement;
    bool spread=false;
    struct Signal {
        ofxOceanodeContainer* container;
        std::vector<std::string> before,after;
        std::shared_ptr<MorphSignal> blend;
        std::optional<MorphValue> originEditable;
        std::string type;
        std::string key,name; // The blended input: its node in `container` and its port.
    };
    std::vector<MorphContainerEdit> edits;
    std::vector<Signal> signals;
    // The inputs a changed cable leaves without one in the target: the blend
    // ends on a value there, which a timeline of the target may drive (see
    // MorphSignal::follow). Portals and Macro pins are not controls.
    std::vector<std::pair<Signal*,ofxOceanodeAbstractParameter*>> valueEnds() {
        std::vector<std::pair<Signal*,ofxOceanodeAbstractParameter*>> result;
        for(auto& signal:signals) {
            if(!signal.after.empty() || signal.name.empty() || !signal.container) continue;
            auto* sink=morphPort(*signal.container,signal.key,signal.name);
            auto* model=sink ? sink->getNodeModel() : nullptr;
            if(!model || model->nodeName().rfind("Portal ",0)==0 || dynamic_cast<ofxOceanodeNodeMacro*>(model)) continue;
            result.emplace_back(&signal,sink);
        }
        return result;
    }
    std::vector<std::pair<ofxOceanodeContainer*,std::string>> created;
    std::vector<std::pair<ofxOceanodeContainer*,std::vector<std::string>>> newCables;
    // Nodes blending their own saved state, once morphBegin accepted.
    std::vector<std::pair<ofxOceanodeContainer*,std::string>> nodeMorphs;
    // Resolved on each use: a listener may rebuild a node's ports meanwhile.
    void endNodeMorphs(bool completed) {
        for(auto it=nodeMorphs.rbegin();it!=nodeMorphs.rend();++it)
            if(auto* node=morphNode(*it->first,it->second)) node->getNodeModel().morphEnd(completed);
        nodeMorphs.clear();
    }
    // Nodes that published their target's pins (morphPinsBegin). Ended last,
    // once the blends no longer feed those pins.
    std::vector<std::pair<ofxOceanodeContainer*,std::string>> pinMorphs;
    void endPinMorphs(bool completed) {
        for(auto it=pinMorphs.rbegin();it!=pinMorphs.rend();++it)
            if(auto* node=morphNode(*it->first,it->second)) node->getNodeModel().morphPinsEnd(completed);
        pinMorphs.clear();
    }
    ofJson targetDefinition;
    std::shared_ptr<ofxOceanodeContainer> hostLease;
    bool complete=false;
    // A container lease alone cannot retain nodes erased from its registry.
    // Keep native node owners as well, including whole departing Macros.
    std::shared_ptr<void> retirementLease() {
        struct Lease {
            std::shared_ptr<ofxOceanodeContainer> host;
            std::vector<std::shared_ptr<ofxOceanodeNode>> nodes;
            std::vector<std::shared_ptr<MorphSignal>> signals;
        };
        auto lease=std::make_shared<Lease>(); lease->host=hostLease;
        for(auto& edit:edits) for(auto& model:edit.container->getDynamicNodes()) for(auto& node:model.second) lease->nodes.push_back(node.second);
        for(auto& signal:signals) lease->signals.push_back(signal.blend);
        return lease;
    }
    ~MacroMixerMorphTopology() { if(!complete) { try { rollback(); } catch(...) {} } }
    void rollback() {
        endNodeMorphs(false);
        auto lease=retirementLease();
        for(auto& signal:signals) signal.blend->disconnect();
        for(auto& cable:newCables) removeMorphCable(morphCable(*cable.first,cable.second));
        for(auto& signal:signals) {
            if(!signal.before.empty()) {
                if(!morphCable(*signal.container,signal.before)) {
                    auto* source=morphPort(*signal.container,signal.before[0],signal.before[1]);
                    auto* sink=morphPort(*signal.container,signal.before[2],signal.before[3]);
                    if(source && sink) {
                        if(signal.originEditable) writeMorphControl(*sink,*signal.originEditable,true);
                        else MacroMixerMixing::writePort(signal.type,*sink,MacroMixerMixing::neutral(signal.type));
                        signal.container->createConnection(*source,*sink);
                    }
                }
            } else signal.blend->constant(false);
        }
        for(auto it=created.rbegin();it!=created.rend();++it) removeMorphNode(*it->first,it->second);
        for(auto& signal:signals) signal.blend->retire(lease);
        endPinMorphs(false);
        if(placement) placement->incoming=nullptr; // The origin stays where it is.
        complete=true;
    }
    bool ready() const { for(auto& signal:signals) if(!signal.blend->ready()) return false; return true; }
    void progress(float t) {
        for(auto& signal:signals) signal.blend->progress(t);
        for(const auto& entry:nodeMorphs)
            if(auto* node=morphNode(*entry.first,entry.second)) node->getNodeModel().morphApply(t,t>=.5f);
    }
    void draw() { for(auto& signal:signals) signal.blend->draw(); }
    void commit() {
        endNodeMorphs(true);
        // The new island stays on its server: the graph moves there before the
        // native cable is restored, so the router bridge re-scopes to it in the
        // same frame and the origin's server never builds the island (graph
        // rebuilds are coalesced to the next update).
        if(placement && placement->incoming) { placement->instance=placement->incoming; placement->incoming=nullptr; }
        auto lease=retirementLease();
        for(auto& signal:signals) signal.blend->disconnect();
        for(auto& signal:signals) {
            signal.blend->constant(true,!signal.after.empty()); // Native cable retains the destination editable value.
            if(!signal.after.empty()) addCable(*signal.container,signal.after);
        }
        for(auto& edit:edits) for(const auto& key:edit.removed) removeMorphNode(*edit.container,key);
        for(auto& signal:signals) signal.blend->retire(lease);
        endPinMorphs(true);
        complete=true;
    }
    void addCable(ofxOceanodeContainer& container, const std::vector<std::string>& edge) {
        auto* from=morphPort(container,edge[0],edge[1]); auto* to=morphPort(container,edge[2],edge[3]);
        if(!from || !to || !container.createConnection(*from,*to)) throw std::runtime_error("Cannot create changed Macro cable");
        newCables.emplace_back(&container,edge);
    }
    void prepare(ofxOceanodeContainer& host,const MacroMixerMorphPolicies& policies) {
        // Added (and replaced) nodes load their saved settings as a preset
        // recall, like a native source load: nodes see isPresetLoading() and
        // skip recall-time side effects, such as a synth's saved Snapshot
        // number recalling that library slot over the saved sound. The scope
        // covers only the node loads; the cables and blends in between are
        // created outside it, so backends (the SC server graph) still react.
        {
            ofxOceanodeShared::ScopedNestedPresetLoad nestedLoad;
            for(auto& edit:edits) {
                auto& c=*edit.container;
                for(const auto& key:edit.added) {
                    const auto& entry=edit.target.at("nodes").at(key);
                    auto* node=c.createNodeFromName(entry.at("model").get<std::string>(),entry.at("id").get<int>());
                    if(!node) throw std::runtime_error("Cannot create added Macro node");
                    created.emplace_back(&c,key);
                    auto json=entry.at("settings"); auto& model=node->getNodeModel();
                    if(edit.joining.count(key)) json.erase("Value"); // Takes the bus's value.
                    node->presetWillBeLoaded(); model.loadBeforeConnections(json);
                    if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model)) {
                        if(!entry.contains("graph")) throw std::runtime_error("Added Macro definition is unavailable");
                        macro->macroLoadFromFolder(json,entry.at("graph").at("folder").get<std::string>());
                        verifyMorphGraph(*macro->getContainer(),entry.at("graph"));
                    } else model.macroLoad(json,edit.target.at("folder").get<std::string>());
                    node->loadParametersFromJson(json); node->loadInspectorParametersFromJson(json);
                    if(edit.joining.count(key)) if(auto* portal=dynamic_cast<abstractPortal*>(&model)) ofxOceanodeShared::requestPortalUpdate(portal);
                }
                if(!edit.added.empty()) c.allNodesCreated.notify(&c);
            }
        }
        // The target's pins exist before its cables into them are planned.
        for(auto& edit:edits) for(const auto& key:edit.pinMorphs) {
            auto* node=morphNode(*edit.container,key);
            if(!node) throw std::runtime_error(morphLocation(edit.path,key)+": node is unavailable");
            pinMorphs.emplace_back(edit.container,key);
            node->getNodeModel().morphPinsBegin(edit.target.at("nodes").at(key).at("settings"));
        }
        // Blends one changed input: a and b are the origin's and target's
        // cables into it (empty: its value), sunk into plan.sink.
        const auto blendInput=[&](ofxOceanodeContainer& c,const std::string& key,const std::string& name,
                                  const std::vector<std::string>& a,const std::vector<std::string>& b,const MorphCablePlan& plan) {
            std::shared_ptr<MorphSignal> blend;
            ofxOceanodeAbstractParameter *inputA=nullptr,*inputB=nullptr,*output=nullptr;
            if(plan.type==MacroMixerMixing::triggerType) {
                auto mixer=std::make_shared<TriggerMorphSignal>(plan.policy);
                inputA=&mixer->inputA; inputB=&mixer->inputB; output=&mixer->output; blend=mixer;
            } else if(!plan.type.empty()) {
                auto mixer=std::make_shared<PolicyMorphSignal>(c,key,name,plan);
                if(spread && MacroMixerMixing::registry().placement(plan.type)) mixer->placement=placement;
                inputA=mixer->inputA.get(); inputB=mixer->inputB.get(); output=mixer->output.get(); blend=mixer;
            } else std::visit([&](const auto& value) {
                using T=std::decay_t<decltype(value)>;
                auto mixer=std::make_shared<TypedMorphSignal<T>>(*plan.sink,*plan.target); mixer->logBlend=logBlend;
                inputA=&mixer->inputA; inputB=&mixer->inputB; output=&mixer->output; blend=mixer;
            },plan.target->value);
            signals.push_back({&c,a,b,blend,plan.editable,plan.type,key,name});
            if(!a.empty() && !host.createConnection(*morphPort(c,a[0],a[1]),*inputA)) throw std::runtime_error("Cannot connect origin morph signal");
            if(!b.empty() && !host.createConnection(*morphPort(c,b[0],b[1]),*inputB)) throw std::runtime_error("Cannot connect destination morph signal");
            if(!a.empty()) removeMorphCable(morphCable(c,a));
            if(!host.createConnection(*output,*plan.sink)) throw std::runtime_error("Cannot connect blended morph signal");
            blend->progress(0); // Publish resource bridges before evaluating backend readiness.
        };
        // A new audio island starts on another server only when every changed
        // audio cable swaps one wholesale; otherwise the whole morph keeps
        // today's single server, with the reason in the transition's Details.
        if(placement && placement->spread) {
            size_t islands=0; std::string reason;
            try { reason=morphIslandsReason(edits,islands); } catch(const std::exception& e) { reason=e.what(); }
            spread=islands>0 && reason.empty();
            if(!spread) { placement->spread=false; placement->reason=islands==0 ? "the morph changes no audio connection" : reason; }
            // The target's audio can play only on its pinned server, but the
            // morph has to stay with the running graph on another one: in
            // place it would be silent, so the graph falls back and the
            // second graph starts on the pinned server.
            if(!spread && placement->pinInstance && placement->instance && placement->pinInstance!=placement->instance)
                throw std::runtime_error("the destination's audio plays only on server "+std::to_string(placement->pin)
                    +" while the running graph plays on another server, and "+placement->reason);
        }
        for(auto& edit:edits) {
            auto& c=*edit.container;
            const auto buses=planPortalBuses(c,edit);
            for(const auto& bus:buses.buses) {
                if(!bus.reason.empty()) throw std::runtime_error(morphLocation(edit.path,"Portal bus "+bus.name)+": "+bus.reason);
                try { blendInput(c,bus.carrier,"Value",bus.a,bus.b,planMorphCable(c,edit.target,bus.carrier,"Value",bus.a,bus.b,policies,false,bus.carrier)); }
                catch(const std::exception& e) { throw std::runtime_error(morphLocation(edit.path,"Portal bus "+bus.name)+": "+e.what()); }
            }
            const auto before=savedEdges(edit.original.at("connections")),after=savedEdges(edit.target.at("connections"));
            std::map<std::pair<std::string,std::string>,std::vector<std::string>> oldInputs,newInputs;
            for(const auto& edge:before) oldInputs[{edge[2],edge[3]}]=edge;
            for(const auto& edge:after) newInputs[{edge[2],edge[3]}]=edge;
            auto inputs=oldInputs; for(const auto& entry:newInputs) inputs.emplace(entry.first,entry.second);
            for(const auto& input:inputs) {
                const auto& key=input.first.first; const auto& name=input.first.second;
                const auto old=oldInputs.find(input.first),next=newInputs.find(input.first);
                const std::vector<std::string> a=old==oldInputs.end()?std::vector<std::string>{}:old->second;
                const std::vector<std::string> b=next==newInputs.end()?std::vector<std::string>{}:next->second;
                if(a==b || !edit.target.at("nodes").contains(key)) continue;
                if(buses.owned.count(input.first)) {
                    // A bus's driver moved to another Portal or left it. Only
                    // the blended driver (signals) and the cables kept as they
                    // are reach here without a plan; the rest is the bus's.
                    if(!a.empty() && !std::any_of(buses.buses.begin(),buses.buses.end(),[&](const auto& bus) { return bus.a==a; }))
                        throw std::runtime_error(morphLocation(edit.path,key,name)+": Portal bus driver changed without a plan");
                    continue;
                }
                if(!edit.original.at("nodes").contains(key)) { addCable(c,b); continue; }
                try { blendInput(c,key,name,a,b,planMorphCable(c,edit.target,key,name,a,b,policies)); }
                catch(const std::exception& e) { throw std::runtime_error(morphLocation(edit.path,key,name)+": "+e.what()); }
            }
        }
        {
            ofxOceanodeShared::ScopedNestedPresetLoad nestedLoad; // The recall itself, as above.
            for(auto& entry:created) if(auto* node=morphNode(*entry.first,entry.second)) {
                const auto edit=std::find_if(edits.begin(),edits.end(),[&](const auto& e) { return e.container==entry.first; });
                auto json=edit->target.at("nodes").at(entry.second).at("settings");
                if(edit->joining.count(entry.second)) json.erase("Value");
                auto& model=node->getNodeModel();
                model.presetRecallBeforeSettingParameters(json); node->loadParametersFromJson(json);
                node->loadInspectorParametersFromJson(json); model.presetRecallAfterSettingParameters(json);
                node->activateConnections(); node->presetHasLoaded();
            }
        }
        for(auto& edit:edits) for(const auto& entry:edit.nodeMorphs) {
            auto* node=morphNode(*edit.container,entry.key);
            std::string reason="node is unavailable";
            if(!node || !node->getNodeModel().morphBegin(edit.target.at("nodes").at(entry.key).at("settings"),reason))
                throw std::runtime_error(morphLocation(edit.path,entry.key)+": "+reason);
            nodeMorphs.emplace_back(edit.container,entry.key);
        }
    }
};

MacroMixerSource::MorphSnapshot MacroMixerSource::Graph::captureMorphValues() const {
    MorphSnapshot values;
    captureMorphContainer(*this,*container,*macro,{},values);
    return values;
}
void MacroMixerSource::Graph::prepareMorph(const MorphSnapshot& captured, const Graph* originGraph, const MacroMixerMorphPolicies& policies, float logBlend) {
    morphStart.clear(); morphTarget.clear(); morphPolicies=policies; morphLogBlend=logBlend;
    MorphSnapshot aligned;
    if(originGraph) alignMorphValues(originGraph->liveMorphDefinition.is_null() ? originGraph->revision->sourceDefinition() : originGraph->liveMorphDefinition,
        revision->sourceDefinition(),captured,{},{},aligned);
    const auto& origin=originGraph ? aligned : captured;
    // This graph's own Project Tracks set what they move from their first
    // write: the control morph must not take those to their saved values.
    collectMorphStateDriven();
    const auto target = captureMorphValues();
    for(const auto& entry : target) {
        const auto start = origin.find(entry.first);
        if(start == origin.end() || start->second.value.index() != entry.second.value.index()) continue;
        if(start->second.value == entry.second.value) continue;
        // This graph loaded with its own snapshot slot: the origin's is never
        // recalled on it, its controls glide from the origin's values instead.
        if(entry.second.late) continue;
        morphStart.emplace(entry.first,start->second); morphTarget.emplace(entry.first,entry.second);
    }
}
// A node is matched to the target's by the part it plays, not by its number,
// so the running node may carry another number than the one the target's
// folder gives it (alignMorphDefinition notes that one as "saved"), while the
// target's timelines name the folder's. The pairs of one canvas, saved key ->
// running key (see ofxOceanodeTimelineAliases.h).
static ofxOceanodeTimelineAliases::Pairs morphAliases(const ofJson& definition) {
    ofxOceanodeTimelineAliases::Pairs aliases;
    if(!definition.is_object() || !definition.contains("nodes") || !definition.at("nodes").is_object()) return aliases;
    const auto& nodes=definition.at("nodes");
    for(auto it=nodes.begin();it!=nodes.end();++it) {
        if(!it.value().is_object()) continue;
        const auto saved=it.value().find("saved");
        if(saved!=it.value().end() && saved->is_string() && saved->get<std::string>()!=it.key()) aliases[saved->get<std::string>()]=it.key();
    }
    return aliases;
}
// The timelines and Custom GUI panels of each edited container's saved folder
// (the source's timeline.json, a nested Macro's sequence.json, either one's
// custom_guis.json) travel with an in-place morph like its nodes: the
// destination's load as the morph begins, the origin's come back when it
// rolls back. The mixer then opens or closes their windows for the source.
// Each canvas is first told which of its running nodes the timelines mean
// (morphAliases), so they drive the nodes that play the saved ones' parts.
static void loadMorphTimelines(const std::vector<MorphContainerEdit>& edits,bool target) {
    // The pairs of every canvas of the graph (the first edit is its own
    // canvas, the others the Macros inside it), set together. What a timeline
    // drove under the old pairs and nothing drives under the new ones is no
    // longer timelined: the timelines being replaced can only be asked that
    // before the change.
    std::string graph;
    std::map<std::string,ofxOceanodeTimelineAliases::Pairs> pairs;
    ofxOceanodeAutomationExtension* automation=nullptr;
    for(const auto& edit:edits) {
        if(!edit.container) continue;
        if(graph.empty()) graph=edit.container->getCanvasID();
        if(!automation) automation=edit.container->getAutomationExtension();
        auto aliases=morphAliases(target ? edit.target : edit.original);
        if(!aliases.empty()) pairs[edit.container->getCanvasID()]=std::move(aliases);
    }
    const bool renamed=!graph.empty() && ofxOceanodeTimelineAliases::differUnder(graph,pairs);
    std::unordered_set<ofxOceanodeAbstractParameter*> before;
    if(renamed && automation) automation->collectBoundParameters(before);
    if(renamed) ofxOceanodeTimelineAliases::replaceUnder(graph,pairs);
    for(const auto& edit:edits) {
        const auto& definition=target ? edit.target : edit.original;
        if(!edit.container || !definition.is_object() || !definition.contains("folder")) continue;
        const auto folder=definition.at("folder").get<std::string>();
        if(auto* extension=edit.container->getAutomationExtension()) extension->loadMacroPreset(*edit.container,folder);
        if(auto* gui=edit.container->getCustomGuiExtension()) gui->loadPreset(folder);
    }
    if(before.empty()) return;
    std::unordered_set<ofxOceanodeAbstractParameter*> after;
    automation->collectBoundParameters(after);
    for(auto* parameter:before) if(!after.count(parameter)) parameter->setTimelined(false);
}
// A destination timeline would otherwise set what it drives at once: the
// control morph leaves timelined controls alone, and a cabled one (a timeline
// over a cable) never was a morph control. Each continuous value the timeline
// writes blends from the control's value as the morph began instead, so it
// arrives exactly on the timeline at completion.
struct MacroMixerMorphAutomation {
    float progress=0;
    MacroMixerMorphPolicies policies;
};
// A morph's blend cable stands in for a cable the target does not have, until
// the morph completes. While a scope is alive, ofxOceanodeMorph::isControl
// reads the inputs it names as the target has them, without an incoming cable:
// a Project Track of the target is asked what it moves before that cable goes.
static const std::unordered_set<const ofxOceanodeAbstractParameter*>* morphUncabledInputs=nullptr;
struct MorphUncabledScope {
    const std::unordered_set<const ofxOceanodeAbstractParameter*>* previous;
    explicit MorphUncabledScope(const std::unordered_set<const ofxOceanodeAbstractParameter*>& inputs):previous(morphUncabledInputs) { morphUncabledInputs=&inputs; }
    ~MorphUncabledScope() { morphUncabledInputs=previous; }
    MorphUncabledScope(const MorphUncabledScope&)=delete;
    MorphUncabledScope& operator=(const MorphUncabledScope&)=delete;
};
template<typename T> static void blendMorphAutomation(ofxOceanodeAbstractParameter& p,const T& start,
                                                      const std::shared_ptr<MacroMixerMorphAutomation>& state) {
    std::weak_ptr<MacroMixerMorphAutomation> weak=state;
    p.cast<T>().setAutomationFilter([weak,start](const T& value) {
        const auto blend=weak.lock();
        if(!blend || blend->progress>=1) return value;
        return morphControl(start,value,std::max(0.0f,blend->progress),false,blend->policies);
    });
}
static void clearMorphAutomationFilters(ofxOceanodeContainer& container,size_t depth=0) {
    if(depth>=64) return;
    for(auto* node:container.getAllModules()) {
        auto& model=node->getNodeModel(); auto& params=model.getParameterGroup();
        for(int i=0;i<params.size();++i)
            if(auto* p=dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get(i))) p->clearAutomationFilter();
        if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model))
            if(auto child=macro->getContainer()) clearMorphAutomationFilters(*child,depth+1);
    }
}
void MacroMixerSource::Graph::clearMorphAutomation() {
    if(!morphAutomation) return;
    morphAutomation.reset(); // Any filter left behind now passes values through.
    if(container) clearMorphAutomationFilters(*container);
}
// After the destination's timelines loaded (they first write on a later
// update), so the start values are the running ones. Only nodes that run on
// through the morph have a start: added and replaced nodes start on the
// timeline's own values. Discrete controls (gates, switches, dropdowns) and
// note lanes follow the timeline at once.
void MacroMixerSource::Graph::collectMorphStateDriven(std::unordered_set<ofxOceanodeAbstractParameter*>* into) {
    morphStateDriven.clear();
    std::unordered_set<ofxOceanodeAbstractParameter*> driven;
    std::set<ofxOceanodeAutomationExtension*> asked;
    auto ask=[&](ofxOceanodeContainer* from) {
        if(auto* automation=from ? from->getAutomationExtension() : nullptr)
            if(asked.insert(automation).second) automation->collectStateDrivenParameters(driven);
    };
    ask(container.get());
    if(morphTopology) for(const auto& edit:morphTopology->edits) ask(edit.container);
    morphStateDriven.insert(driven.begin(),driven.end());
    if(into) into->insert(driven.begin(),driven.end());
}
void MacroMixerSource::Graph::startMorphAutomation() {
    clearMorphAutomation();
    morphStateDriven.clear();
    if(!morphTopology) return;
    std::unordered_set<ofxOceanodeAbstractParameter*> bound;
    std::set<ofxOceanodeAutomationExtension*> asked;
    for(const auto& edit:morphTopology->edits)
        if(auto* automation=edit.container ? edit.container->getAutomationExtension() : nullptr)
            if(asked.insert(automation).second) automation->collectBoundParameters(bound);
    // What a Project Track moves blends in like a bound control. An input
    // whose changed cable the target ends on a value is asked about as the
    // target has it: without the blend's cable.
    const auto ends=morphTopology->valueEnds();
    {
        std::unordered_set<const ofxOceanodeAbstractParameter*> uncabled;
        for(const auto& end:ends) uncabled.insert(end.second);
        MorphUncabledScope scope(uncabled);
        collectMorphStateDriven(&bound);
    }
    if(bound.empty()) return;
    auto state=std::make_shared<MacroMixerMorphAutomation>();
    state->policies=morphPolicies;
    bool any=false;
    // Those ends a timeline of the target drives: the changed cable glides
    // onto the timeline instead of the saved value (MorphSignal::follow).
    // Like the controls below: only where the morph reloaded the timelines,
    // and only what a timeline writes continuously.
    std::unordered_set<const ofxOceanodeAbstractParameter*> followed;
    for(const auto& end:ends) {
        auto* sink=end.second;
        if(!bound.count(sink)) continue;
        const auto edit=std::find_if(morphTopology->edits.begin(),morphTopology->edits.end(),
            [&](const auto& e) { return e.container==end.first->container; });
        if(edit==morphTopology->edits.end() || !edit->target.is_object() || !edit->target.contains("folder")) continue;
        const auto hint=sink->getNodeModel()->morphHint(*sink);
        if(hint!=ofxOceanodeNodeModel::MorphHint::Interpolate && hint!=ofxOceanodeNodeModel::MorphHint::Log) continue;
        const auto start=captureMorph(*sink);
        if(!start || start->discrete) continue;
        if(end.first->blend->follow(end.first->blend,*sink)) { followed.insert(sink); any=true; }
    }
    for(const auto& edit:morphTopology->edits) {
        // Only containers whose timelines the morph reloaded: another timeline
        // keeps playing through the morph and never jumps.
        if(!edit.container || !edit.target.is_object() || !edit.target.contains("folder")) continue;
        std::set<std::string> fresh(edit.added.begin(),edit.added.end());
        fresh.insert(edit.removed.begin(),edit.removed.end());
        for(auto* node:edit.container->getAllModules()) {
            auto& model=node->getNodeModel();
            if(fresh.count(morphNodeKey(model))) continue;
            auto& params=model.getParameterGroup();
            for(int i=0;i<params.size();++i) {
                auto* p=dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get(i));
                const auto hint=p ? model.morphHint(*p) : ofxOceanodeNodeModel::MorphHint::Skip;
                if(!p || !bound.count(p) || followed.count(p) || (hint!=ofxOceanodeNodeModel::MorphHint::Interpolate && hint!=ofxOceanodeNodeModel::MorphHint::Log)) continue;
                const auto start=captureMorph(*p);
                if(!start || start->discrete) continue;
                std::visit([&](const auto& value) { blendMorphAutomation(*p,value,state); },start->value);
                any=true;
            }
        }
    }
    if(any) morphAutomation=std::move(state);
}
void appendMorphEditDetails(std::vector<MacroMixerMorphDetail>& result,const std::vector<MorphContainerEdit>& edits,
                            const MorphSplits& splits,const MacroMixerMorphPolicies& policies);
bool MacroMixerSource::Graph::prepareMorphInPlace(Revision target,const MacroMixerMorphPolicies& policies,
                                                  std::vector<MacroMixerMorphDetail>* details,float logBlend) {
    MorphSnapshot destination;
    auto topology=std::make_shared<MacroMixerMorphTopology>();
    topology->hostLease=host; topology->logBlend=logBlend; topology->placement=placement;
    morphFallbackReason.clear(); morphPolicies=policies; morphLogBlend=logBlend;
    try {
        if(!target) throw std::runtime_error("No target Macro definition");
        const auto& original=liveMorphDefinition.is_null() ? revision->sourceDefinition() : liveMorphDefinition;
        MorphSplits splits;
        topology->targetDefinition=readSplitMorphTarget(*this,original,target->sourceDefinition(),destination,topology->edits,splits,
                                                        placement && placement->swap);
        // The transition's Details come from these edits (as inspectMorph
        // reads them), before staging changes the graph they describe.
        if(details) {
            details->clear();
            try { appendMorphEditDetails(*details,topology->edits,splits,policies); }
            catch(const std::exception& e) { details->push_back({"fallback","Graph",e.what()}); }
        }
        topology->prepare(*host,policies);
    } catch(const std::exception& e) { morphFallbackReason=e.what(); return false; } // Staged edits roll back before fallback.
    const auto start=captureMorphValues();
    MorphSnapshot from,to;
    for(const auto& entry:destination) {
        const auto found=start.find(entry.first);
        if(found!=start.end() && found->second.value.index()==entry.second.value.index() && found->second.value!=entry.second.value) {
            from.emplace(entry.first,found->second); to.emplace(entry.first,entry.second);
        }
    }
    morphStart=std::move(from); morphTarget=std::move(to); morphTopology=std::move(topology);
    // The destination's timelines start as the morph begins, like its added
    // nodes; what they drive follows them, not the control morph (applyMorph),
    // blending from its running value into theirs (startMorphAutomation).
    // (The pairs loadMorphTimelines may set for this graph go when it does.)
    if(!morphAliasLease && container) {
        const auto canvas=container->getCanvasID();
        morphAliasLease=std::shared_ptr<void>(nullptr,[canvas](void*) { ofxOceanodeTimelineAliases::dropUnder(canvas); });
    }
    loadMorphTimelines(morphTopology->edits,true);
    startMorphAutomation();
    return true;
}
void MacroMixerSource::Graph::drawMorphConnections() {
    if(morphTopology) morphTopology->draw();
}
bool MacroMixerSource::Graph::morphConnectionsReady() const {
    return !morphTopology || morphTopology->ready();
}
// The Details of a morph, read from its edits before the graph is staged:
// added, replaced and removed nodes, node morphs, Portal buses and every
// changed cable with its planned policy. The preparation reports them from
// the edits it already computed, so Start aligns and plans the target once.
void appendMorphEditDetails(std::vector<MacroMixerMorphDetail>& result,const std::vector<MorphContainerEdit>& edits,
                            const MorphSplits& splits,const MacroMixerMorphPolicies& policies) {
    for(const auto& edit:edits) {
        std::set<std::string> replacements;
        for(const auto& split:splits) if(split.first.first==edit.path) replacements.insert(split.second.replacement);
        for(const auto& key:edit.added) if(!replacements.count(key)) result.push_back({"added",morphLocation(edit.path,key),
            edit.joining.count(key) ? "Starts when the morph begins, with its Portal bus's value" : "Starts when the morph begins"});
        for(const auto& entry:edit.nodeMorphs) if(entry.changed) result.push_back({"node",morphLocation(edit.path,entry.key),
            "Blends its own saved state on the running node"});
        for(const auto& key:edit.pinMorphs) result.push_back({"node",morphLocation(edit.path,key),
            "Publishes the saved state's pins when the morph begins and removes the ones it lacks at completion"});
        for(const auto& key:edit.removed) {
            const auto split=splits.find({edit.path,key});
            if(split==splits.end()) result.push_back({"removed",morphLocation(edit.path,key),"Runs until the morph completes"});
            else result.push_back({"replaced",morphLocation(edit.path,key),"The "+split->second.reason+", so it cannot morph. "
                "The running node retires at completion, the saved one starts now and their connections blend."});
        }
        const auto buses=planPortalBuses(*edit.container,edit);
        for(const auto& bus:buses.buses) {
            const auto location=morphLocation(edit.path,"Portal bus "+bus.name);
            if(!bus.reason.empty()) { result.push_back({"fallback",location,bus.reason}); continue; }
            try {
                const auto plan=planMorphCable(*edit.container,edit.target,bus.live,"Value",bus.a,bus.b,policies,true,bus.carrier);
                const auto from=bus.a.empty() ? std::string("Bus value") : bus.a[0]+" / "+bus.a[1];
                const auto to=bus.b.empty() ? std::string("Saved value") : bus.b[0]+" / "+bus.b[1];
                result.push_back({"mix",location,from+" -> "+to,plan.type,plan.policy.policy,plan.policy.options});
            } catch(const std::exception& e) { result.push_back({"fallback",location,e.what()}); }
        }
        std::map<std::pair<std::string,std::string>,std::vector<std::string>> before,after;
        for(const auto& edge:savedEdges(edit.original.at("connections"))) before[{edge[2],edge[3]}]=edge;
        for(const auto& edge:savedEdges(edit.target.at("connections"))) after[{edge[2],edge[3]}]=edge;
        auto inputs=before; for(const auto& item:after) inputs.emplace(item.first,item.second);
        for(const auto& input:inputs) {
            const auto& key=input.first.first; const auto& name=input.first.second;
            const auto a=before.count(input.first)?before.at(input.first):std::vector<std::string>{};
            const auto b=after.count(input.first)?after.at(input.first):std::vector<std::string>{};
            if(a==b || !edit.original.at("nodes").contains(key) || !edit.target.at("nodes").contains(key) || buses.owned.count(input.first)) continue;
            const auto location=morphLocation(edit.path,key,name);
            // A pin published when the morph begins cannot be planned yet.
            if(!morphPort(*edit.container,key,name) && std::count(edit.pinMorphs.begin(),edit.pinMorphs.end(),key)) {
                ofParameter<float> pin; pin.setName(name);
                if(auto* node=morphNode(*edit.container,key)) {
                    const auto pins=node->getNodeModel().morphPins(edit.target.at("nodes").at(key).at("settings"));
                    if(std::count(pins.begin(),pins.end(),pin.getEscapedName())) {
                        const auto from=a.empty() ? std::string("Fixed value") : a[0]+" / "+a[1];
                        const auto to=b.empty() ? std::string("Fixed value") : b[0]+" / "+b[1];
                        result.push_back({"node",location,from+" -> "+to+", into the pin published when the morph begins"});
                        continue;
                    }
                }
            }
            try {
                const auto plan=planMorphCable(*edit.container,edit.target,key,name,a,b,policies,true);
                const auto endpoint=[&plan](const std::vector<std::string>& edge) { return edge.empty()?std::string(plan.type=="ScBus"?"Silence":"Fixed value"):edge[0]+" / "+edge[1]; };
                result.push_back({"mix",location,endpoint(a)+" -> "+endpoint(b),plan.type,plan.policy.policy,plan.policy.options});
            } catch(const std::exception& e) { result.push_back({"fallback",location,e.what()}); }
        }
    }
    // Whether the morph's new audio can start on another server (Audio
    // Servers: Alternate, with an SC Output on each server); the transition
    // adds where it went ("audio: server 0 -> 1").
    size_t islands=0; std::string island;
    try { island=morphIslandsReason(edits,islands); } catch(const std::exception& e) { island=e.what(); }
    if(islands>0) result.push_back({"audio","Audio servers",island.empty()
        ? "The destination's audio island is replaced wholesale: with Audio Servers on Alternate it starts on a server that is not playing, when one has an SC Output fed by the mixer"
        : "The destination's audio stays on the origin's server: "+island});
    if(result.empty()) result.push_back({"live","Graph","Matching graph controls morph on the running nodes"});
}
std::vector<MacroMixerMorphDetail> MacroMixerSource::Graph::inspectMorph(Revision target,const MacroMixerMorphPolicies& policies,bool swapSharedAudio) const {
    std::vector<MacroMixerMorphDetail> result;
    try {
        if(!target) throw std::runtime_error("No target Macro definition");
        const auto& original=liveMorphDefinition.is_null() ? revision->sourceDefinition() : liveMorphDefinition;
        MorphSnapshot values; std::vector<MorphContainerEdit> edits; MorphSplits splits;
        readSplitMorphTarget(*this,original,target->sourceDefinition(),values,edits,splits,swapSharedAudio);
        appendMorphEditDetails(result,edits,splits,policies);
    } catch(const std::exception& e) { result.push_back({"fallback","Graph",e.what()}); }
    return result;
}
void MacroMixerSource::Graph::cancelMorph() {
    // The staged edits roll back with the topology: the origin's timelines too.
    clearMorphAutomation();
    if(morphTopology && !morphTopology->complete) loadMorphTimelines(morphTopology->edits,false);
    morphTopology.reset(); morphStart.clear(); morphTarget.clear();
}
namespace {
// A morph in place blends what the graph does, not where its nodes are: the
// kept nodes stay where the origin had them and the added ones have no place
// yet. Once it ends on the target, every node takes the target's saved
// position and every canvas its comments, nested Macros included: the patch
// then looks as the target's folder holds it, and a save of it keeps that
// layout. Never fails the morph: what cannot be read stays as it is.
void applyMorphLayout(ofxOceanodeContainer& container,const ofJson& definition,int depth=0) {
    if(depth>=64 || !definition.is_object() || !definition.contains("nodes") || !definition.at("nodes").is_object()) return;
    const auto& nodes=definition.at("nodes");
    for(auto* node:container.getAllModules()) {
        auto& model=node->getNodeModel();
        const auto entry=nodes.find(morphNodeKey(model));
        if(entry==nodes.end() || !entry->is_object()) continue;
        const auto position=entry->find("position");
        if(position!=entry->end() && position->is_array() && position->size()==2 && (*position)[0].is_number() && (*position)[1].is_number())
            node->getNodeGui().setPosition(glm::vec2((*position)[0].get<float>(),(*position)[1].get<float>()));
        if(auto* macro=dynamic_cast<ofxOceanodeNodeMacro*>(&model))
            if(auto child=macro->getContainer()) if(entry->contains("graph")) applyMorphLayout(*child,entry->at("graph"),depth+1);
    }
    if(!definition.contains("folder") || !definition.at("folder").is_string()) return;
    const auto folder=definition.at("folder").get<std::string>();
    try {
        if(ofFile::doesFileExist(folder+"/comments.json")) container.loadPreset_loadComments(folder);
        else container.getComments().clear();
    } catch(...) {}
}
}
void MacroMixerSource::Graph::applyMorph(float progress) {
    setMorphProgress(progress);
    if(progress >= 1) commitMorph();
}
void MacroMixerSource::Graph::commitMorph() {
    clearMorphAutomation(); // At 1 a blend is the timeline's value: no step.
    if(morphTopology) {
        morphTopology->commit(); liveMorphDefinition=std::move(morphTopology->targetDefinition);
        if(container) applyMorphLayout(*container,liveMorphDefinition);
    }
    morphTopology.reset(); morphStart.clear(); morphTarget.clear();
}
void MacroMixerSource::Graph::adopt(Revision target) {
    revision=std::move(target); source=revision->source();
    if(macro) macro->adoptMacroSource(source);
}
void MacroMixerSource::Graph::setMorphProgress(float progress) {
    // The destination's timelines read it on their next writes.
    if(morphAutomation) morphAutomation->progress = progress;
    // Resolve each path anew: assigning a control may rebuild ports or a nested
    // Macro. Do not retain node/parameter pointers across listener callbacks.
    for(const auto& entry : morphTarget) {
        if(isInspectorMorphName(entry.first.back())) {
            auto inspector = findMorphInspector(*this,entry.first);
            if(!inspector) continue;
            const auto& start = morphStart.at(entry.first);
            std::visit([&](const auto& target) {
                using T = std::decay_t<decltype(target)>;
                if(inspector->valueType() != typeid(T).name()) return;
                auto value = morphControl(std::get<T>(start.value),target,progress,start.discrete || entry.second.discrete,morphPolicies,
                                          start.logarithmic || entry.second.logarithmic,morphLogBlend);
                auto& parameter = inspector->cast<T>();
                if(parameter.get() != value) parameter = value;
            },entry.second.value);
            continue;
        }
        auto* p = findMorphParameter(*this,entry.first);
        // A control the destination's timeline drives follows that timeline
        // (blended in by morphAutomation): the timeline re-asserts its value
        // after every node update anyway.
        if(!p || p->isTimelined() || morphStateDriven.count(p)) continue;
        const auto& start = morphStart.at(entry.first);
        std::visit([&](const auto& target) {
            using T = std::decay_t<decltype(target)>;
            if(p->valueType() != typeid(T).name()) return;
            // A snapshot slot (late) stays the origin's until the morph completes.
            auto value = start.late || entry.second.late ? (progress >= 1 ? target : std::get<T>(start.value))
                : morphControl(std::get<T>(start.value),target,progress,start.discrete || entry.second.discrete,morphPolicies,
                               start.logarithmic || entry.second.logarithmic,morphLogBlend);
            // Keep the underlying value alive even if its listener deletes the
            // port or reloads its owning nested Macro during this assignment.
            auto parameter = p->cast<T>().getParameter();
            if(parameter.get() != value) parameter = value;
        },entry.second.value);
    }
    if(morphTopology) morphTopology->progress(progress);
}
MacroMixerMorphPolicy MacroMixerSource::connectionPolicy(const std::string& type,const MacroMixerMorphPolicies& policies,bool discrete) {
    return resolveMorphPolicy(type,policies,discrete);
}
std::string MacroMixerSource::globalPortal(const ofJson& definition) {
    if(!definition.is_object() || !definition.contains("nodes")) return {};
    const auto& nodes=definition.at("nodes");
    for(auto it=nodes.begin();it!=nodes.end();++it) {
        if(morphPortal(it.value()) && !portalBus(it.value()).local) return it.key();
        if(it.value().contains("graph")) {
            const auto nested=globalPortal(it.value().at("graph"));
            if(!nested.empty()) return it.key()+" / "+nested;
        }
    }
    return {};
}

// ofxOceanodeMorph.h: the rules shared with other state interpolators.
bool ofxOceanodeMorph::isControl(ofxOceanodeNodeModel& model, ofxOceanodeAbstractParameter& p, ofxOceanodeNodeMacro* owner) {
    // Portal receivers have no incoming cable, but their values are driven by
    // the shared Portal service. Writing saved values here would feed them back
    // into their senders and compete with the graph's actual controls.
    if(model.nodeName().rfind("Portal ",0)==0) return false;
    // A node's own window is opened from MacroMixer, never by a source's save.
    if(auto* toggle=model.getWindowToggle()) if(toggle->getName()==p.getName()) return false;
    // A saved key owned by the node's sound morph must never also receive
    // generic parameter interpolation, even when it has a published port.
    const auto keys=model.morphKeys();
    if(std::find(keys.blended.begin(),keys.blended.end(),p.getEscapedName())!=keys.blended.end()) return false;
    const auto hint=model.morphHint(p);
    if(hint==ofxOceanodeNodeModel::MorphHint::Skip || hint==ofxOceanodeNodeModel::MorphHint::Structural) return false;
    // OF reports numeric vectors as non-serializable; the native Oceanode
    // preset saver explicitly handles them, so use that same exception here.
    const bool numericVector=p.valueType()==typeid(std::vector<float>).name() || p.valueType()==typeid(std::vector<int>).name();
    // (A morph's blend cable into an input the target leaves uncabled is not one: MorphUncabledScope.)
    const bool cabled=p.hasInConnection() && !(morphUncabledInputs && morphUncabledInputs->count(&p));
    if(cabled || (!p.isSerializable() && !numericVector) || p.isReadOnly() ||
       (p.getFlags() & (ofxOceanodeParameterFlags_DisableInConnection |
                        ofxOceanodeParameterFlags_DisableSavePreset | ofxOceanodeParameterFlags_ReadOnly))) return false;
    if(auto* router = dynamic_cast<abstractRouter*>(&model)) {
        // Names, bounds and library/interface metadata must remain the target's.
        if(p.getName() != "Value" || router->isExcludeFromSnapshot()) return false;
        const auto& name = router->getNameParam().get();
        if(owner && owner->getParameterGroup().contains(name)) {
            auto* pin = dynamic_cast<ofxOceanodeAbstractParameter*>(&owner->getParameterGroup().get(name));
            if(pin && pin->hasInConnection()) return false;
        }
    }
    return true;
}
ofxOceanodeMorph::Motion ofxOceanodeMorph::motionOf(ofxOceanodeNodeModel& model, ofxOceanodeAbstractParameter& p) {
    Motion motion;
    const auto value = captureMorph(p);
    const auto hint = model.morphHint(p);
    motion.discrete = !value || value->discrete || hint == ofxOceanodeNodeModel::MorphHint::Switch;
    motion.logarithmic = hint == ofxOceanodeNodeModel::MorphHint::Log;
    return motion;
}
std::vector<float> ofxOceanodeMorph::blend(const std::vector<float>& a, const std::vector<float>& b, float t, bool logarithmic) {
    return morphControl(a,b,t,false,MacroMixerMorphPolicies{},logarithmic,1.f);
}
std::vector<int> ofxOceanodeMorph::blend(const std::vector<int>& a, const std::vector<int>& b, float t) {
    return morphControl(a,b,t,false,MacroMixerMorphPolicies{},false,1.f);
}
