#pragma once
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeNodeMacro.h"
#include "MacroMixerMixing.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <unordered_set>
#include <utility>
#include <vector>
class abstractRouter;

// A nonempty node names a saved node whose macroMixerBlocker() stops the load;
// file is then its canonical folder. Such nodes can be kept out of the graph.
struct MacroMixerDiagnostic { std::string file, message, node, model; };
// Saved nodes left out of every graph a MacroMixer analyses or loads, as
// canonical folder and saved node key (for example "ILDA_Debugger_3").
using MacroMixerExclusions = std::set<std::pair<std::string, std::string>>;
struct MacroMixerContract {
    struct Router {
        std::string id, name, type = "Float", policy;
        ofJson options = ofJson::object();
        std::string direction = "Output";
    };
    std::vector<Router> routers{{"value", "Value", "Float"}};
};

// Analysis metadata, never a substitute for the native Macro source on disk.
class MacroMixerRevision {
public:
    const std::string& id() const { return macroID; }
    const std::string& name() const { return displayName; }
    const std::string& source() const { return sourcePath; }
    const MacroMixerContract& contract() const { return interface; }
    // Kept-out nodes the last analysis skipped, as canonical folder and node key.
    const MacroMixerExclusions& keptOut() const { return keptOutNodes; }
    // False for references restored from a preset until they are next read.
    bool analysed() const { return wasAnalysed; }
    const ofJson& sourceDefinition() const { return definition; }
private:
    friend class MacroMixerSource;
    friend class MacroMixerRuntime;
    std::string macroID, displayName, sourcePath;
    MacroMixerContract interface;
    MacroMixerExclusions keptOutNodes;
    ofJson definition;
    bool wasAnalysed = false;
    // What the analysis was made from, for MacroMixerSource::stillCurrent:
    // every file it read, with the file's modification time just before it
    // was read, and the kept-out choices it was read with.
    std::vector<std::pair<std::string, std::filesystem::file_time_type>> readFiles;
    MacroMixerExclusions readExclusions;
};

struct MacroMixerMorphPolicy { std::string policy; ofJson options = ofJson::object(); };
using MacroMixerMorphPolicies = std::map<std::string, MacroMixerMorphPolicy>;
struct MacroMixerMorphDetail {
    std::string kind, location, message, type, policy;
    ofJson options = ofJson::object();
};
struct MacroMixerMorphTopology;
struct MacroMixerMorphPreparation;
struct MacroMixerMorphAutomation;

class MacroMixerSource {
public:
    using Revision = std::shared_ptr<const MacroMixerRevision>;
    using Inputs = std::map<std::string, MacroMixerMixing::Value>;
    struct MorphValue {
        using Value = std::variant<float, int, bool, std::string, std::vector<float>, std::vector<int>, ofColor, ofFloatColor>;
        Value value;
        bool discrete = false;    // Switches half way.
        bool logarithmic = false; // Glides in log space when both ends are positive.
        bool late = false;        // Lands at completion: it selects a Macro's snapshot.
    };
    // Alternating model/ID components, followed by the parameter name. Separate
    // components avoid collisions with names containing slashes or underscores.
    using MorphPath = std::vector<std::string>;
    using MorphSnapshot = std::map<MorphPath, MorphValue>;
    struct Graph {
        // Host owns an ordinary Macro node; container exposes its child for the
        // existing clock traversal. The private registry carries resource checks
        // through every nested Macro and subsequent native Macro reload.
        std::shared_ptr<ofxOceanodeContainer> host, container;
        ofxOceanodeNodeMacro* macro = nullptr;
        Revision revision;
        std::string source, failure, morphFallbackReason;
        bool usesTextures = false;
        // Where its resources run on a backend with several instances (the SC
        // server playing its audio). Stamped on the resource values read from
        // it and moved with it; an in-place morph moves `incoming` into
        // `instance` when it completes.
        std::shared_ptr<MacroMixerMixing::Placement> placement = std::make_shared<MacroMixerMixing::Placement>();
        ofxOceanodeAbstractParameter& parameter(const std::string& id) const;
        // A Trigger router reads as the events it fired since clearTriggers().
        // Watching starts at activation, so loading a graph fires nothing.
        MacroMixerMixing::Value read(const std::string& id) const;
        void clearTriggers();
        // Fires a Trigger Input router once, as an outer trigger arrives.
        void trigger(const std::string& id);
        bool setInputs(const Inputs& inputs, bool publishTextures = true);
        void validateOutputs() const;
        bool update();
        bool draw();
        MorphSnapshot captureMorphValues() const;
        // logBlend: the mixer's Log Blend, scaling every Log morph hint (1 geometric, 0 linear).
        void prepareMorph(const MorphSnapshot& origin, const Graph* originGraph = nullptr, const MacroMixerMorphPolicies& policies = {}, float logBlend = 1);
        // Read saved controls and reconcile compatible native nodes. Changed
        // connections mix live signals with registered router policies; added
        // and removed nodes coexist until completion.
        // details, when given, receives the transition's Details as inspectMorph
        // would read them, from the same alignment, so Start plans the target once.
        bool prepareMorphInPlace(Revision target, const MacroMixerMorphPolicies& policies = {},
                                 std::vector<MacroMixerMorphDetail>* details = nullptr, float logBlend = 1);
        // The same morph prepared ahead of its start, a part at a time, so no
        // single frame pays for all of it. beginMorphAhead only notes what to
        // prepare. Each continueMorphAhead makes the next steps (reading the
        // graph against the target, creating its added nodes, blending its
        // changed cables, reading its timelines' files) until budgetMs have
        // passed, at least one, and says where it stands. The target is
        // aligned on another thread meanwhile: those calls return at once.
        // The graph's nodes changed by something else between two calls
        // (a nested Macro loading another graph) make it Failed.
        // Staged: the added nodes run and the blends carry the origin's
        // signals, so nothing is heard or seen of the target yet, as in a
        // morph held at 0; its timelines are not loaded and no control moves.
        // startMorphAhead then begins the morph at once (false when it is not
        // Staged), with the Details prepareMorphInPlace would give. atOnce:
        // the morph will stand at its end from its first update (a switch
        // with no overlap), so the target's timelines are not blended in.
        // Failed: the staged edits were rolled back, morphFallbackReason says
        // why. dropMorphAhead rolls back whatever was staged.
        // prepareMorphInPlace is these, with no budget, in one call.
        enum class MorphAhead { None, Working, Staged, Failed };
        void beginMorphAhead(Revision target, const MacroMixerMorphPolicies& policies = {}, bool details = true, float logBlend = 1);
        MorphAhead continueMorphAhead(double budgetMs);
        MorphAhead morphAheadState() const;
        Revision morphAheadTarget() const;
        bool startMorphAhead(std::vector<MacroMixerMorphDetail>* details = nullptr, bool atOnce = false);
        void dropMorphAhead();
        // swapSharedAudio: as the runtime would prepare it with Audio Servers
        // on Alternate (a kept node sharing the audio island is replaced).
        std::vector<MacroMixerMorphDetail> inspectMorph(Revision target, const MacroMixerMorphPolicies& policies = {}, bool swapSharedAudio = false) const;
        void drawMorphConnections();
        bool morphConnectionsReady() const;
        void cancelMorph();
        // setMorphProgress, then commitMorph once progress reaches 1.
        void applyMorph(float progress);
        // Moves the morph to a progress, in either direction. Reaching 1 ends
        // nothing: the morph stays prepared and can go back.
        void setMorphProgress(float progress);
        // Ends the morph on its destination (call it at progress 1): staged
        // edits become the graph's definition. cancelMorph rolls back instead.
        void commitMorph();
        // After commitMorph: the graph is the destination's from now on, its
        // Macro's name and folder included (what its tab and its saves use).
        void adopt(Revision target);
    private:
        struct TriggerLatch { ofParameter<void> port; ofEventListener listener; int count = 0; };
        mutable std::map<std::string, std::shared_ptr<TriggerLatch>> triggerLatches;
        MorphSnapshot morphStart, morphTarget;
        MacroMixerMorphPolicies morphPolicies; // Vector controls blend by their type's policy.
        float morphLogBlend = 1; // Log Blend of the running morph.
        // Saved target expressed in stable runtime node identities; none
        // until a morph in place ends on one. Shared with the next morph in
        // place, whose edits refer into it instead of copying it.
        std::shared_ptr<const ofJson> liveMorphDefinition;
        // Made by the first morph in place: when the graph goes, so do the
        // pairs its canvases have in ofxOceanodeTimelineAliases.
        std::shared_ptr<void> morphAliasLease;
        std::shared_ptr<MacroMixerMorphTopology> morphTopology;
        // A morph in place being prepared ahead (beginMorphAhead), with the
        // topology it stages until the morph starts.
        std::shared_ptr<MacroMixerMorphPreparation> morphAhead;
        // Keeps what is staged ahead on the origin's side, each update.
        void holdMorphAhead();
        // Controls the destination's timelines drive: each timeline write
        // blends from the control's start value by the morph's progress.
        std::shared_ptr<MacroMixerMorphAutomation> morphAutomation;
        // Controls a destination timeline drives without a binding (a Project
        // Track): applyMorph leaves them to it. Compared, never dereferenced.
        std::unordered_set<const ofxOceanodeAbstractParameter*> morphStateDriven;
        void collectMorphStateDriven(std::unordered_set<ofxOceanodeAbstractParameter*>* into=nullptr);
        void startMorphAutomation(bool blends = true);
        void clearMorphAutomation();
        // Router id -> its port, kept while the container's nodes and the
        // router's name are unchanged. parameter() is asked several times per
        // router per frame.
        struct ResolvedRouter {
            std::uint64_t nodesRevision = 0;
            abstractRouter* router = nullptr;
            ofxOceanodeAbstractParameter* parameter = nullptr;
        };
        mutable std::map<std::string, ResolvedRouter> resolvedRouters;
    };
    // Analysis never constructs source nodes or prunes a user's graph. Every
    // blocked node is reported; excluded nodes and their cables are left out.
    static Revision importFolder(ofxOceanodeContainer& parent, const std::string& folder,
        const MacroMixerContract& contract, std::vector<MacroMixerDiagnostic>& errors,
        const std::string& existingID = "", const MacroMixerExclusions* excluded = nullptr);
    // Whether reading this revision's folder again would give the same
    // revision: none of the files it was read from has another modification
    // time or is gone, its global Macros still resolve to the same folders,
    // and the routers and kept-out choices are the ones it was read with.
    // It reads no file. True also prepares the backends, as a read does.
    // (Node registrations are taken not to change while the app runs; a
    // node that can no longer be created still stops the native load.)
    static bool stillCurrent(const Revision& revision, const MacroMixerContract& contract,
        const MacroMixerExclusions* excluded = nullptr);
    // The graph's registry keeps reading the shared exclusions, so later
    // native reloads and live morphs leave the same nodes out.
    // validated: the caller read this revision (importFolder, with the same
    // exclusions) for this very activation, so it is not read and analysed a
    // second time here. Either way the first native load does not analyse
    // again the folders that reading covered.
    static std::unique_ptr<Graph> instantiate(ofxOceanodeContainer& parent, Revision revision,
        std::vector<MacroMixerDiagnostic>& errors, const Inputs& inputs = {},
        std::shared_ptr<const MacroMixerExclusions> excluded = nullptr, bool validated = false);
    static std::string resourceBlocker(ofxOceanodeNodeRegistry& registry, const std::string& model);
    // Policy a changed connection of this type uses, given configured policies.
    // Discrete controls default to Switch and textures to Crossfade.
    static MacroMixerMorphPolicy connectionPolicy(const std::string& type, const MacroMixerMorphPolicies& policies, bool discrete = false);
    // The first Global Portal in a source definition (nested Macros included),
    // or empty. Loading one publishes its saved value to the running patch.
    static std::string globalPortal(const ofJson& definition);
    // Display only: shortens a source path to start at the data folder
    // (data/Presets/...). Paths outside it are returned unchanged.
    static std::string displayPath(const std::string& path);
};
