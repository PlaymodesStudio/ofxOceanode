//
//  ofxOceanodeNode.h
//  example-basic
//
//  Created by Eduard Frigola on 22/06/2017.
//
//

#ifndef ofxOceanodeNode_h
#define ofxOceanodeNode_h

#include "ofMain.h"
#include "ofxOceanodeNodeSnapshots.h"

class ofxOceanodeNodeGui;
class ofxOceanodeNodeModel;
class ofxOceanodeContainer;
class ofxOceanodeAbstractParameter;

class ofxOceanodeNode {
public:
    ofxOceanodeNode(std::unique_ptr<ofxOceanodeNodeModel> && _nodeModel);
    ~ofxOceanodeNode();

    // Changes whenever a node is created or destroyed in any container, so
    // per-frame scans of the whole graph can run only after a change.
    static std::uint64_t graphGeneration();
    
	void setup(string additionalInfo);
    void update(ofEventArgs &e);
    void draw(ofEventArgs &e);
    
    void setGui(std::unique_ptr<ofxOceanodeNodeGui>&& gui);
    ofxOceanodeNodeGui& getNodeGui();
    ofxOceanodeNodeModel& getNodeModel();
    
    ofColor getColor();
    
    void deleteSelf();
    
    bool loadPreset(string presetFolderPath);
    void savePreset(string presetFolderPath, bool saveBeforeConnectionValues = false);
    
    bool loadPersistentPreset(string presetFolderPath);
    void savePersistentPreset(string presetFolderPath);
    
    void presetWillBeLoaded();
    void presetHasLoaded();
    void loadPresetBeforeConnections(string presetFolderPath);
    // While one is alive, loadPresetBeforeConnections keeps each node file as
    // it read it, and the loadPreset of that same file takes it instead of
    // reading and parsing the file a second time. A container holds one for
    // the length of its preset load; nested loads share the outermost one's
    // files, which are dropped when it ends.
    struct PresetFileScope {
        PresetFileScope();
        ~PresetFileScope();
        PresetFileScope(const PresetFileScope&) = delete;
        PresetFileScope& operator=(const PresetFileScope&) = delete;
    };
    
    void activateConnections();
    void deactivateConnections();
    
    void deserializeParameter(ofJson &json, ofxOceanodeAbstractParameter &p, bool persistentPreset = false);
    
    bool loadConfig(string filename, bool persistentPreset = false);
    void saveConfig(string filename, bool persistentPreset = false);
    
    ofJson saveParametersToJson(bool persistentPreset = false, bool saveBeforeConnectionValues = false);
    void saveParameterToJson(ofJson &json, ofxOceanodeAbstractParameter &parameter,
                             bool persistentPreset = false, bool saveBeforeConnectionValues = false);
    bool loadParametersFromJson(ofJson json, bool persistentPreset = false);
    
    void saveInspectorParametersToJson(ofJson &json);
    void loadInspectorParametersFromJson(ofJson json);
    
    void setBpm(float bpm);
    void resetPhase();
    
    bool getIsPersistent(){return isPersistent;};
    void setIsPersistent(bool p){isPersistent = p;};
    
    void setActive(bool act);
    bool getActive(){return active;};
    
    ofEvent<void> deleteModule;
    
    ofParameterGroup& getParameters();
    ofParameterGroup& getInspectorParameters();

    // Per-parameter choices made in the Inspector. Hidden rows stay drawn
    // while connected, so no cable loses its pin.
    bool isParameterHidden(ofxOceanodeAbstractParameter& p) const;
    bool isParameterShownInGui(ofxOceanodeAbstractParameter& p) const;
    void setParameterHidden(ofxOceanodeAbstractParameter& p, bool hidden);
    // Whether the parameter is stored in Node Snapshots: settable inputs
    // of a value type a snapshot can hold.
    static bool canSnapshotParameter(ofxOceanodeAbstractParameter& p);
    // Shown as a scope when the node is folded (and in the Inspector).
    bool isParameterScopedWhenFolded(ofxOceanodeAbstractParameter& p) const;
    void setParameterScopedWhenFolded(ofxOceanodeAbstractParameter& p, bool scoped);
    // Separator groups folded in the node GUI, keyed by separator label.
    // A group is a labelled separator and the rows up to the next one.
    bool isGroupFolded(const std::string& label) const { return foldedGroups.count(label) != 0; }
    void setGroupFolded(const std::string& label, bool folded){
        if(folded) foldedGroups.insert(label); else foldedGroups.erase(label);
    }

    // Node Snapshots: stored parameter values, recalled with a glide.
    bool supportsSnapshots();
    ofxOceanodeNodeSnapshots& getSnapshots(){return *snapshots;}
    void storeSnapshot(int slot);
    void recallSnapshot(int slot);
    void removeSnapshot(int slot);

    // Settings saved beside the parameter values: snapshots and the
    // per-parameter choices. A missing key restores the defaults.
    void saveNodeSettings(ofJson& json);
    void loadNodeSettings(const ofJson& json);
    static const std::vector<std::string>& nodeSettingsKeys();

private:
    void updateSnapshotGlide();
    // Adds or removes the selector parameter ("Selector in node"), and keeps
    // its options and value in step with the slots.
    void syncSnapshotSelector();

    friend class ofxOceanodeContainer;
    // Declared before the model so local-macro backing files survive teardown.
    std::shared_ptr<void> canvasHistoryStorage;
    std::unique_ptr<ofxOceanodeNodeModel> nodeModel;
    std::unique_ptr<ofxOceanodeNodeGui> nodeGui;
	
    ofEventListeners nodeModelListeners;

    std::set<std::string> hiddenParameters;
    std::map<std::string, bool> scopeOverrides;
    std::set<std::string> foldedGroups;
    std::unique_ptr<ofxOceanodeNodeSnapshots> snapshots;
    std::shared_ptr<ofParameter<int>> snapshotSelector;
    std::vector<std::string> snapshotSelectorOptions;
    ofEventListener snapshotSelectorListener;
    bool settingSnapshotSelector = false;
    
    bool isPersistent;
    bool active;
};

#endif /* ofxOceanodeNode_h */
