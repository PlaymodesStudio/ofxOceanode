//
//  ofxOceanodeNodeMacro.h
//  example-basic
//
//  Created by Eduard Frigola Bagué on 20/06/2019.
//  Snapshot management added by Santi Vilanova on January 2025
//
//  Refactored in phases 1-8 (March 2025): extracted helper classes for
//  router management, snapshot system, morph engine, preset management,
//  router sort-order, and value dispatch.  GUI rendering lives in
//  ofxOceanodeNodeMacroGui.cpp.

#ifndef ofxOceanodeNodeMacro_h
#define ofxOceanodeNodeMacro_h

#include "ofxOceanode.h"
#include "ofxOceanodeShared.h"
#include "router.h"
#include <optional>

#include "MacroRouterSortOrder.h"
#include "MacroRouterValueDispatch.h"
#include "MacroSnapshotSystem.h"
#include "MacroMorphEngine.h"
#include "MacroRouterManager.h"
#include "MacroPresetManager.h"
#include "GlobalMacroSaveReview.h"

#ifdef OFXOCEANODE_USE_OSC
class ofxOscMessage;
#endif

// ─── Shared data types ────────────────────────────────────────────────────────
// RouterInfo is used by both the router manager and the snapshot system.
// RouterSnapshot and SnapshotData are defined in MacroSnapshotSystem.h.

struct RouterInfo {
	bool isInput;
	std::string routerName;
	std::string parameterType;
	ofxOceanodeNode* node;
};

// ─── GUI scratch state ────────────────────────────────────────────────────────
// Mutable buffers used by the router-sort inspector (renderRouterSortInterface).

struct MacroGuiState {
	char routerSortSepNameBuf[128] = {};
	float routerSortSepColor[4] = {0.78f, 0.78f, 0.78f, 1.0f}; // Default 200,200,200,255
	int  routerSortEditingIndex = -1;
	bool routerSortEditNeedsFocus = false;
	char routerSortEditBuf[256] = {};
	bool showClearAllSnapshotsPopup = false;
	bool openLoadPopup = false;
	bool loadSelectionIsPreset = false;
	std::string loadSelectionPath;
	std::string loadSelectionName;
	// Carry the old contents' cables and input values over to the loaded ones.
	bool loadReuseConnections = true;
	bool loadKeepValues = false;
	bool openSavePopup = false;
	bool closeSavePopup = false;
	bool saveToLibrary = false;
	bool confirmOverwrite = false;
	bool creatingSaveFolder = false;
	bool revealSaveFolder = false;
	char newFolderName[256] = {};
	char saveName[256] = {};
	std::vector<char> saveDescription;
	std::string saveError;
	std::string hoverMacroPath;
	std::string hoverMacroDescription;
	// Library Macro deletion, confirmed from the Load and Save As dialogs.
	bool openDeletePopup = false;
	bool deleteKeepsLocalCopy = false;
	std::string deleteMacroPath;
	std::string deleteMacroName;
	// Unsaved library edits, reviewed before Save, or before Load replaces them.
	bool openUnsavedPopup = false;
	bool unsavedForLoad = false;
	// Closing the shared tab: offer to save, else discard the edits.
	bool unsavedForClose = false;
	bool unsavedLoadIsPreset = false;
	std::string unsavedLoadPath;
	std::string unsavedLoadName;
	GlobalMacroSaveReview unsavedReview;
};

// ═══════════════════════════════════════════════════════════════════════════════
// ofxOceanodeNodeMacro — encapsulates a sub-graph (a "macro")
// ═══════════════════════════════════════════════════════════════════════════════

class ofxOceanodeNodeMacro : public ofxOceanodeNodeModel{
public:
	ofxOceanodeNodeMacro();
	~ofxOceanodeNodeMacro();
	// A macro is live through its cables or a hard sink inside it, never by shape.
	bool isSink() const override { return false; }
	// Macros have their own snapshots of their routers.
	bool supportsNodeSnapshots() const override { return false; }
	// The node colour and the order of the pins (RouterSortOrder) are
	// cosmetic: a different saved value must not stop a MacroMixer morph from
	// reusing the running Macro. A library Macro's title comes from the
	// library, so its Local Name is unused and cosmetic too.
	MorphKeys morphKeys() const override {
		if(presetManager.isLocal()) return {{}, {"Color", "RouterSortOrder"}};
		return {{}, {"Color", "Local_Name", "RouterSortOrder"}};
	}
	bool drawNodeParameter(ofxOceanodeAbstractParameter& parameter, float labelWidth, float widgetWidth) override;
	std::string getNodeTitleSuffix() const override {
		return presetManager.isLocal() ? localName.get() : presetManager.getCurrentMacro();
	}
	// Library Macros also show their folder inside Macros/, e.g. "Effects/Blur".
	std::string getNodeTitleTooltip() const override {
		if(presetManager.isLocal()) return localName.get();
		std::string path;
		for(const auto& folder : presetManager.getCurrentCategory()) path += folder + "/";
		return path + presetManager.getCurrentMacro();
	}
	
	// ─── Lifecycle ────────────────────────────────────────────────────────
	void setup(){setup("");};
	void setup(string additionalInfo);
	// Load a standalone Macro folder using native lifecycle, routers and snapshots.
	// The in-memory instance is local; it does not subscribe to library replacement.
	bool loadMacroSource(const std::string& folder);
	// A MacroMixer morph in place ended on another source: the running graph
	// is that source's now, and is left as the morph made it. Its name (the
	// tab's title), the folder its snapshots are saved to, its snapshots and
	// its description become that folder's, as loadMacroSource leaves them.
	void adoptMacroSource(const std::string& folder);
	void update(ofEventArgs &a);
	void draw(ofEventArgs &a);
	
	void setContainer(ofxOceanodeContainer* container);
	
	// ─── Preset save/load ─────────────────────────────────────────────────
	void macroSave(ofJson &json, string path);
    // Capture the current contents, including unsaved library-macro edits.
    void saveCanvasUndoState(ofJson& json, const string& path);
    std::map<string, ofxOceanodeAbstractParameter*> getExposedRouterParameters() const;
	void macroLoad(ofJson &json, string path);
    // Recall a saved wrapper from its resolved graph folder. Local source
    // folder names need not match the live node's ID during graph morphing.
    void macroLoadFromFolder(ofJson& json, const std::string& folder);
	
	void loadBeforeConnections(ofJson &json) override;
	void presetRecallBeforeSettingParameters(ofJson &json) override;
	void presetRecallAfterSettingParameters(ofJson &json) override;
	void presetWillBeLoaded() override;
	void presetHasLoaded() override;
	
	void activateConnections() override;
	void deactivateConnections() override;
	
	// ─── BPM / Phase ──────────────────────────────────────────────────────
	void setBpm(float bpm){container->setBpm(bpm);};
	void resetPhase(){container->resetPhase();};
	
	// ─── Snapshot sync ────────────────────────────────────────────────────
	void syncSnapshotsFromDisk();
	// The router values a snapshot slot holds, or null when the slot is empty.
	// (A MacroMixer morph reads where a driven Snapshot pin will take them.)
	const SnapshotData* routerSnapshot(int slot) const { return snapshotSystem.getSnapshot(slot); }

#ifdef OFXOCEANODE_USE_OSC
	bool receiveOscMessage(ofxOscMessage &m) override{
		container->receiveOscMessage(m);
		return true;};
#endif
	
	// ─── Accessors ────────────────────────────────────────────────────────
	shared_ptr<ofxOceanodeContainer> getContainer() {return container;};
	ofxOceanodeCanvas* getCanvas() {return &canvas;};
	
	string getCurrentMacroName(){
		return presetManager.getCurrentMacro();
	}
	
	bool isLocal(){
		return presetManager.isLocal();
	}
	const string& getCurrentMacroPath() const { return presetManager.getCurrentMacroPath(); }
	// The folder a local macro was last saved to or loaded from, at any
	// depth (inside its preset, or inside the macro around it). Empty: never saved.
	const string& getLocalPresetPath() const { return presetManager.getPresetPath(); }
	const std::deque<string>& getCurrentMacroCategory() const { return presetManager.getCurrentCategory(); }
	const std::vector<string>& getRouterSortOrder() const { return sortOrder.getOrder(); }
	// Swaps one of this macro's routers for another type. The pin keeps its
	// name, its place and the outer cables the new type still accepts.
	bool replaceRouterType(ofxOceanodeNode* routerNode, const string& newTypeName);
	bool wasRouterOrderUserEdited() const { return routerOrderUserEdited; }
	void markMacroReferenceUserEdited();
	bool wasMacroReferenceUserEdited() const;
	void clearUserEditMarkers() override;
	string getLocalMacroName() const { return localName.get(); }
	string getMacroDescription() const { return macroDescription.get(); }
	bool saveGlobalDefinition(bool notifyOtherInstances = true);
	// Writes the current contents to a new library folder and makes this
	// instance use it. Other instances keep the Macro they had.
	bool saveGlobalDefinitionAs(const string& path, bool notifyOtherInstances = true);
	// Tells every other instance of the library Macro at `path` to reload it.
	// `saver` already holds what was written and keeps its state (and undo).
	static void broadcastDefinitionSaved(const string& path, const ofxOceanodeNodeMacro* saver);

	bool isActive() const {
		return active.get();
	}
	
	// ─── Activation ───────────────────────────────────────────────────────
	void activate(){
		if(active){
			container->activate();
			if(resetPhaseOnActive) container->resetPhase();
			if(retriggerSnapshotOnActive && snapshotSystem.getCurrentSlot() >= 0) {
				loadRouterSnapshot(snapshotSystem.getCurrentSlot());
			}
		}
	}
	
	void deactivate(){
		if(active){
			container->deactivate();
		}
	}
	
	// Instances of the same global Macro share one tab, which always shows the
	// window instance: the one whose tab is open, else the first one in the patch.
	// Show opens the instance it is clicked on when no instance has the tab.
	ofxOceanodeNodeMacro& windowInstance();
	// Where a node inside this Macro is shown: the window instance and its
	// matching node (nullptr when the open graph no longer has that node).
	struct WindowTarget { ofxOceanodeNodeMacro* macro; ofxOceanodeNode* node; };
	WindowTarget windowTargetFor(ofxOceanodeNode* node);
	// Opens and focuses the window instance's tab.
	void activateWindow(bool focus = true);
	void hideSharedWindow();
	// Closes the shared tab, first asking to save or discard unsaved edits of
	// the instance shown in it, so they can't be left behind a closed tab.
	void requestCloseSharedWindow();
	// This instance's own tab, as saved in layouts.
	bool isWindowVisible() const { return showWindow; }
	// True when this instance or another instance of its global Macro has the tab.
	bool isSharedWindowVisible() const { return sharedWindowOwner() != nullptr; }
	// Only the window instance of a global Macro may save its definition.
	bool canSaveDefinition() { return &windowInstance() == this; }
	// True when both Macros are instances of the same global Macro.
	bool sharesGlobalMacroWith(const ofxOceanodeNodeMacro& other) const;
	// True when the shared tab belongs to another instance, so this one can't close it.
	bool isWindowShownByOtherInstance() const {
		auto* owner = sharedWindowOwner();
		return owner != nullptr && owner != this;
	}
	void setWindowVisible(bool visible, bool focus = true){
        if(!focus) { showWindow = visible; return; }
		if(visible) activateWindow();
		else requestCloseSharedWindow();
	}
	
private:
    void macroLoadImpl(ofJson& json, const std::string& path, const std::string& localFolder);
	// ─── Node management ──────────────────────────────────────────────────
	void newNodeCreated(ofxOceanodeNode* &node);
	void allNodesCreated();
	
	// ─── Router & snapshot logic ──────────────────────────────────────────
	void processRouterNode(ofxOceanodeNode* node);
	void changeRouterType(const std::string& routerName, const std::string& newTypeName);
	void storeRouterSnapshot(int slot);
	void loadRouterSnapshot(int slot);
	// Per-instance input router values, kept when a global definition reloads.
	std::map<std::string, RouterSnapshot> captureInputRouterValues();
	void restoreInputRouterValues(const std::map<std::string, RouterSnapshot>& values);
	// What a Load from the dialog keeps from the old contents, matched by pin
	// name. Captured when the load is requested, applied once it has loaded.
	struct LoadCarryOver {
		struct Cable { std::string sourceNode, sourceParameter, sinkNode, sinkParameter; };
		std::string path;
		bool reuseConnections = false;
		bool keepValues = false;
		std::vector<Cable> cables;
		std::map<std::string, RouterSnapshot> values;
		// Removed router pins keep their outer cables until applied.
		std::vector<std::shared_ptr<ofxOceanodeAbstractParameter>> pins;
	};
	std::optional<LoadCarryOver> pendingLoadCarryOver;
	void captureLoadCarryOver(const std::string& path);
	// Empties the contents before a dialog load, so no router keeps an old pin.
	void clearContentsForLoad(const std::string& path);
	void applyLoadCarryOver(const std::string& path);
	void updateMacroDirectoryStructure();
	// Reloads the library definition in place, keeping this instance's input values.
	void reloadGlobalDefinition();
	// Drops unsaved library edits: reloads the saved definition as clean.
	void discardGlobalEdits();
	
	// ─── Initialization helpers (called from setup) ───────────────────────
	void initializeContainer(const string& additionalInfo);
	void initializeParameters();
	void initializeEventListeners();
	void setupPresetControl();
	void initializeSnapshotSystem();

	bool saveGlobalDescription(const string& folderPath) const;
	void loadGlobalDescription(const string& folderPath);
	bool saveLocalDefinition();
	bool saveLibraryDefinition(const string& path);
	bool importPresetContents(const string& path);
	// Keeps the current contents as a local Macro, detached from the library.
	bool detachLocalCopy();
	bool usesLibraryMacro(const string& path) const;
	const string& resolvedGlobalMacroPath() const;
	// The instance whose tab shows this global Macro (this one, another, or none).
	ofxOceanodeNodeMacro* sharedWindowOwner() const;
	int drawnSharedInstanceCount() const;
	bool deleteLibraryMacro(const string& path);
	// Deferred to update(), outside the ImGui pass.
	void requestMacroLoad(const string& path, bool isPreset);
	void requestMacroSave();
	const string& getLocalWorkingDirectory();

	// ─── GUI rendering (implemented in ofxOceanodeNodeMacroGui.cpp) ──────
	void renderPresetControlGui();
	void renderMacroLoadDialog();
	void openMacroSaveDialog(bool toLibrary);
	void renderMacroSaveDialog();
	void renderMacroSaveLibraryTree();
	bool createMacroLibraryFolder(const string& name);
	void openMacroDeleteDialog(const string& path, const string& name);
	void renderMacroDeleteDialog();
	bool reviewUnsavedChanges(bool forLoad, const string& loadPath = "", const string& loadName = "", bool loadIsPreset = false);
	void renderMacroUnsavedChangesDialog();
	// Opens the unsaved-changes dialog for closing the tab; false when clean.
	bool reviewUnsavedChangesBeforeClose();
	void renderPresetNamingGui();
	void renderMinimizedView(ImVec2 size);
	void renderSnapshotMatrix();
	void renderInspectorInterface();
	void renderRouterSortInterface();
	void setSortSeparator(int index, const std::string& label, const ofColor& color);
	void syncParameterGroupToSortOrder();

	// ─── Router sort-order inline helpers (delegate to sortOrder) ─────────
	bool isSortSeparatorEntry(const std::string& entry) const { return sortOrder.isSortSeparatorEntry(entry); }
	std::string getSortSeparatorLabel(const std::string& entry) const { return sortOrder.getSortSeparatorLabel(entry); }
	ofColor getSortSeparatorColor(const std::string& entry) const { return sortOrder.getSortSeparatorColor(entry); }
	std::string makeSortSeparatorEntry(const std::string& label, const ofColor& color) const { return sortOrder.makeSortSeparatorEntry(label, color); }
	bool isRouterInSortOrder(const std::string& routerName) const { return sortOrder.isRouterInSortOrder(routerName); }
	void loadRouterSortFromJson(const ofJson& json) { sortOrder.loadRouterSortFromJson(json); routerOrderUserEdited = false; }

	// ─── Interpolation inline helper ──────────────────────────────────────
	bool shouldInterpolateType(const std::string& type) const { return MacroRouterValueDispatch::shouldInterpolate(type); }

	// ─── Event handlers ───────────────────────────────────────────────────
	void onMatrixSizeChanged(int& value);

	// ═════════════════════════════════════════════════════════════════════
	// Member variables
	// ═════════════════════════════════════════════════════════════════════

	// ─── Sub-systems ──────────────────────────────────────────────────────
	MacroRouterSortOrder sortOrder;
	MacroSnapshotSystem  snapshotSystem;
	MacroMorphEngine     morphEngine;
	MacroRouterManager   routerManager;
	MacroPresetManager   presetManager;

	// ─── GUI state ────────────────────────────────────────────────────────
	MacroGuiState guiState;
	std::function<void()> pendingGuiAction;
	string localWorkingDirectory;
	std::function<void(ImVec2)> minimizedViewCallback;

	// ─── Core containers ──────────────────────────────────────────────────
	ofxOceanodeCanvas canvas;
	shared_ptr<ofxOceanodeContainer> container;
	ofxOceanodeContainer* parentContainer = nullptr;
	shared_ptr<ofxOceanodeNodeRegistry> registry;
	shared_ptr<ofxOceanodeTypesRegistry> typesRegistry;
	
	// ─── Event listeners ──────────────────────────────────────────────────
	ofEventListener newNodeListener;
	ofEventListener macroUpdatedListener;
	ofEventListener activeListener;
	ofEventListener colorListener;
	ofEventListener addSnapshotListener;
	ofEventListener clearSnapshotsListener;
	ofEventListener matrixSizeListener;
	ofEventListener activeSnapshotSlotListener;
	ofEventListener snapshotUpdatedListener;
	ofEventListener showSnapshotMatrixListener;
	ofEventListener allNodesCreatedListener;
	ofEventListeners deleteListeners;
	ofEventListeners presetActionsListeners;
	std::unordered_map<string, ofEventListeners> inoutListeners;
	bool routerOrderUserEdited = false;
	bool macroReferenceUserEdited = false;
	bool pendingMacroReferenceUserEdited = false;
	bool editedReferenceIsLocal = true;
	string editedReferenceName;
	std::deque<string> editedReferenceCategory;
	
	// ─── Basic state ──────────────────────────────────────────────────────
	bool showWindow;
	// ImGui frames, used to pick one tab per global Macro and count instances.
	int lastDrawnFrame = -1;
	int lastWindowDrawnFrame = -1;
	mutable string resolvedPathSource;
	mutable string resolvedPathCache;
	bool lastActiveState;
	bool isLoadingPreset;
	string canvasParentID;
	std::vector<ofxOceanodeNode*> toCreateRouters;

	// ─── Parameters ───────────────────────────────────────────────────────
	ofParameter<bool> active;
	ofParameter<ofColor> colorParam;
	ofParameter<bool> resetPhaseOnActive;
//	ofParameter<bool> clearContainerOnLoad;
	ofParameter<string> localName;
	ofParameter<string> macroDescription;
	
	ofParameter<std::function<void()>> presetControl;
	ofParameter<std::function<void()>> presetNaming;
	
	// ─── Snapshot parameters ──────────────────────────────────────────────
	ofParameter<std::function<void()>> snapshotInspector;
	ofParameter<int> matrixRows;
	ofParameter<int> matrixCols;
	ofParameter<bool> showSnapshotNames;
	ofParameter<void> addSnapshotButton;
	ofParameter<void> clearSnapshotsButton;
	ofParameter<int> activeSnapshotSlot;
	shared_ptr<ofxOceanodeAbstractParameter> activeSnapshotSlotParam;
	ofParameter<bool> retriggerSnapshotOnActive;
	ofParameter<bool> showSnapshotMatrix;

	// ─── Router sort-order inspector ──────────────────────────────────────
	ofParameter<std::function<void()>> routerSortInspector;
};

#endif /* ofxOceanodeNodeMacro_h */
