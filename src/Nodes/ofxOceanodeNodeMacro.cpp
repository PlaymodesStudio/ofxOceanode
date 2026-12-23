//
//  ofxOceanodeNodeMacro.cpp
//  example-basic
//
//  Created by Eduard Frigola Bagué on 20/06/2019.
//  Snapshot management added by Santi Vilanova on January 2025
//
//  Main implementation file.  GUI rendering lives in ofxOceanodeNodeMacroGui.cpp.
//

#include "ofxOceanodeNodeMacro.h"
#include "ofxOceanodeShared.h"
#include <sstream>
#include <filesystem>
#include <stdexcept>
#include <algorithm>
#include "PresetSaveCleanup.h"

namespace {
    thread_local unsigned canvasUndoSnapshotDepth = 0;
    struct CanvasUndoSnapshotScope {
        CanvasUndoSnapshotScope(){ ++canvasUndoSnapshotDepth; }
        ~CanvasUndoSnapshotScope(){ --canvasUndoSnapshotDepth; }
    };

    // Library paths arrive relative, absolute or with "..": compare them resolved.
    std::filesystem::path resolvedMacroPath(const string& path){
        const std::filesystem::path absolute = ofToDataPath(path, true);
        std::error_code error;
        const auto resolved = std::filesystem::weakly_canonical(absolute, error);
        return error ? absolute.lexically_normal() : resolved;
    }

    // The instance whose save is being broadcast, while the broadcast runs.
    const ofxOceanodeNodeMacro* definitionSaver = nullptr;

    // Every live Macro, so instances of one global Macro can share a tab.
    std::vector<ofxOceanodeNodeMacro*>& liveMacros(){
        static std::vector<ofxOceanodeNodeMacro*> macros;
        return macros;
    }

    int imguiFrame(){
        return ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
    }
}

// ─── Constructor ─────────────────────────────────────────────────────────────

ofxOceanodeNodeMacro::ofxOceanodeNodeMacro() : ofxOceanodeNodeModel("Macro"){
	color = ofColor(0,129,255);
	description = "";
	showWindow = false;
	lastActiveState = true;
	isLoadingPreset = false;

	matrixRows.set("Snapshot Matrix Rows", 2, 1, 8);
	matrixCols.set("Snapshot Matrix Cols", 8, 1, 8);
	showSnapshotNames.set("Show Names", true);
	showSnapshotMatrix = false;
	retriggerSnapshotOnActive.set("Retrigger Snapshot on Active", false);
	
	// Add minimized view update callback (body in ofxOceanodeNodeMacroGui.cpp)
	minimizedViewCallback = [this](ImVec2 size) { renderMinimizedView(size); };
	liveMacros().push_back(this);
}

void ofxOceanodeNodeMacro::markMacroReferenceUserEdited(){
	macroReferenceUserEdited = true;
	editedReferenceIsLocal = presetManager.isLocal();
	editedReferenceName = presetManager.getCurrentMacro();
	editedReferenceCategory = presetManager.getCurrentCategory();
}

bool ofxOceanodeNodeMacro::wasMacroReferenceUserEdited() const{
	return macroReferenceUserEdited &&
	       editedReferenceIsLocal == presetManager.isLocal() &&
	       editedReferenceName == presetManager.getCurrentMacro() &&
	       editedReferenceCategory == presetManager.getCurrentCategory();
}

void ofxOceanodeNodeMacro::clearUserEditMarkers(){
	macroReferenceUserEdited = false;
	pendingMacroReferenceUserEdited = false;
}

ofxOceanodeNodeMacro::~ofxOceanodeNodeMacro(){
	auto& macros = liveMacros();
	macros.erase(std::remove(macros.begin(), macros.end(), this), macros.end());
	if(!localWorkingDirectory.empty()){
		std::error_code error;
		std::filesystem::remove_all(localWorkingDirectory, error);
	}
}

const string& ofxOceanodeNodeMacro::getLocalWorkingDirectory(){
	if(localWorkingDirectory.empty()){
		localWorkingDirectory = (std::filesystem::temp_directory_path() /
			("oceanode-macro-" + ofToString(ofGetElapsedTimeMicros()) + "-" +
			 ofToString(reinterpret_cast<uintptr_t>(this)))).string();
		ofDirectory::createDirectory(localWorkingDirectory, false, true);
	}
	return localWorkingDirectory;
}

// ─── Lifecycle ───────────────────────────────────────────────────────────────

void ofxOceanodeNodeMacro::update(ofEventArgs &a){
	if(pendingGuiAction){
		auto action = std::move(pendingGuiAction);
		pendingGuiAction = nullptr;
		try { action(); }
		catch(const std::exception& e) { guiState.saveError = e.what(); }
	}
	if(presetManager.getNextPresetPath() != ""){
		const string targetPath = presetManager.getNextPresetPath();
		if(!ofFile::doesFileExist(targetPath + "/modules.json")){
			ofLogWarning("Macro") << "Cannot load selected macro: " << targetPath;
			presetManager.clearNextPresetPath();
			pendingMacroReferenceUserEdited = false;
			pendingLoadCarryOver.reset();
			return;
		}
		// Clear snapshots when changing presets to avoid data persistence
		snapshotSystem.clearAll();
		
		presetManager.setLocal(false);
		isLoadingPreset = true;

		// Load router sort order from the macro folder BEFORE loadPreset() so
		// allNodesCreated() can apply it (same logic as macroLoad global branch).
		{
			string sortOrderFile = targetPath + "/router_sort_order.json";
			ofJson sortJson;
			if(ofFile::doesFileExist(sortOrderFile)) {
				sortJson = ofLoadJson(sortOrderFile);
			}
			loadRouterSortFromJson(sortJson);
		}

		//if(clearContainerOnLoad) container->clearContainer();
		clearContentsForLoad(targetPath);
		presetManager.setInnerPresetLoadingPath(targetPath);
		const bool loaded = container->loadPreset(targetPath);
		presetManager.setInnerPresetLoadingPath("");
		if(!loaded){
			isLoadingPreset = false;
			ofLogWarning("Macro") << "Cannot load selected macro: " << targetPath;
			if(presetManager.getNextPresetPath() == targetPath){
				presetManager.clearNextPresetPath();
				pendingMacroReferenceUserEdited = false;
			}
			pendingLoadCarryOver.reset();
			return;
		}

		presetManager.updateCategoryFromPath(targetPath);
		presetManager.setCurrentMacroPath(targetPath);
		if(presetManager.getNextPresetPath() == targetPath){
			presetManager.clearNextPresetPath();
			if(pendingMacroReferenceUserEdited) markMacroReferenceUserEdited();
			pendingMacroReferenceUserEdited = false;
		}

		// Explicitly load snapshots from the global macro path
		snapshotSystem.loadFromPath(targetPath);
		if(!snapshotSystem.isEmpty()) {
			showSnapshotMatrix = true;
		}

		loadGlobalDescription(targetPath);
		isLoadingPreset = false;
		applyLoadCarryOver(targetPath);
	}
	if(active){
		container->update();

		morphEngine.update(routerManager.getRouterNodes());
	}
}

void ofxOceanodeNodeMacro::draw(ofEventArgs &a){
	const int frame = imguiFrame();
	lastDrawnFrame = frame;
	if(showWindow && frame >= 0){
		// Layout restores can open several instances of one global Macro:
		// the first one drawn this frame keeps the tab.
		for(auto* other : liveMacros()){
			if(other != this && other->showWindow && other->lastWindowDrawnFrame == frame &&
			   sharesGlobalMacroWith(*other)){
				showWindow = false;
				break;
			}
		}
	}
	if(showWindow){
		lastWindowDrawnFrame = frame;
		string title = presetManager.isLocal() ? localName.get() : presetManager.getCurrentMacro();
		const int instances = drawnSharedInstanceCount();
		if(instances > 1) title += " [" + ofToString(instances) + "x]";
		canvas.draw(&showWindow, color, title);
		// Closing the tab with unsaved library edits asks first. The tab stays
		// open meanwhile, so this instance still owns it and may save.
		if(!showWindow){
			showWindow = true;
			if(!reviewUnsavedChangesBeforeClose()) showWindow = false;
		}
		if(showWindow){
			ImGui::PushID(this);
			renderMacroUnsavedChangesDialog();
			ImGui::PopID();
		}
	}
	if(active){
		container->draw();
	}
}

void ofxOceanodeNodeMacro::setContainer(ofxOceanodeContainer* container){
	ofxOceanodeNodeModel::setContainer(container);
	parentContainer = container;
	registry = container->getRegistry();
	typesRegistry = container->getTypesRegistry();
	canvasParentID = container->getCanvasID();
}

// ─── Setup ───────────────────────────────────────────────────────────────────

void ofxOceanodeNodeMacro::setup(string additionalInfo){
	// node parameter : "Active"
	//--------------------------
	addParameter(active.set("Active", true));
	activeListener = active.newListener([this](bool &b){
		if(lastActiveState != b){
			if(b){
				container->activate();
				if(resetPhaseOnActive) container->resetPhase();
				if(retriggerSnapshotOnActive && snapshotSystem.getCurrentSlot() >= 0) {
					// Retrigger the current snapshot to fire its parameters again
					loadRouterSnapshot(snapshotSystem.getCurrentSlot());
				}
			}else{
				container->deactivate();
			}
		}
		lastActiveState = b;
	});
	
	// node parameter : "Macro Preset"
	//--------------------------------
	auto presetControlRef = addParameter(presetControl.set("Preset Control Gui", [this](){
		renderPresetControlGui();
	}));
		

	
	// Inspector parameters : "Local name"
	//-------------------------------------
	addInspectorSeparator("Macro Info",ofColor(250,250,250,255));
	addInspectorParameter(localName.set("Local Name", ""));
	addInspectorParameter(macroDescription.set("Description", ""));
	// Inspector parameters : "Color"
	//-------------------------------------
	addInspectorParameter(colorParam.set("Color", color));
	colorListener = colorParam.newListener([this](ofColor &c){
		color = c;
	});
	// Inspector parameters : "Reset Ph. on Active"
	//---------------------------------------------
	addInspectorParameter(resetPhaseOnActive.set("Reset Ph on Active", false));
	//addInspectorParameter(clearContainerOnLoad.set("Clear Container on Load Preset", false));

	// node parameter : "Snapshot"
	//--------------------------------
	activeSnapshotSlotParam = addParameter(activeSnapshotSlot.set("Snapshot", -1, -1, 64));
	activeSnapshotSlotParam->setFlags(activeSnapshotSlotParam->getFlags() | ofxOceanodeParameterFlags_NoGuiWidget);

	// Inspector parameters : "Show Snapshots, Show Names, Retrigger On Active"
	//-------------------------------------------------------------------------
	addInspectorSeparator("Snapshots",ofColor(0,200,0,128));
	addInspectorParameter(showSnapshotMatrix.set("Show Snapshot?", false));
	addInspectorParameter(showSnapshotNames.set("Show Names", true));
	addInspectorParameter(retriggerSnapshotOnActive.set("Retrigger Snapshot on Active", false));

	// Listener "Show Snapshot?"
	//--------------------------
	showSnapshotMatrixListener = showSnapshotMatrix.newListener([this](bool &show){
		if(activeSnapshotSlotParam) {
			if(show) {
				activeSnapshotSlotParam->setFlags(activeSnapshotSlotParam->getFlags() & ~ofxOceanodeParameterFlags_NoGuiWidget);
			} else {
				activeSnapshotSlotParam->setFlags(activeSnapshotSlotParam->getFlags() | ofxOceanodeParameterFlags_NoGuiWidget);
			}
		}
	});
	
	addInspectorParameter(matrixRows.set("Snapshot Rows", 2, 1, 8));
	addInspectorParameter(matrixCols.set("Snapshot Cols", 8, 1, 8));
	addInspectorParameter(addSnapshotButton.set("Add Snapshot"));
	addInspectorParameter(clearSnapshotsButton.set("Clear All Snapshots"));
	
	morphEngine.getMorphMs() = 0.f;
	morphEngine.getMorphBiPow() = 0.f;

	// Add snapshot inspector
	addInspectorParameter(snapshotInspector.set("Snapshot Names", [this]() {
		renderInspectorInterface();
	}));
	
	// Setup snapshot event listeners
	addSnapshotListener = addSnapshotButton.newListener([this](){
		int newSlot = snapshotSystem.count();
		storeRouterSnapshot(newSlot);
	});
	
	clearSnapshotsListener = clearSnapshotsButton.newListener([this](){
		guiState.showClearAllSnapshotsPopup = true;
	});
	
	matrixSizeListener = matrixRows.newListener([this](int& value){
		onMatrixSizeChanged(value);
	});
	
	activeSnapshotSlotListener = activeSnapshotSlot.newListener([this](int& slot){
		if(slot >= 0) {
			loadRouterSnapshot(slot);
		}
	});
	
	// Setup preset control
	auto presetNamingRef = addParameter(presetNaming.set("Preset Naming Gui", [this](){
		renderPresetNamingGui();
	}));
	
	presetControlRef->addReceiveFunc<int>([this](const int &i){
		clearUserEditMarkers();
		presetManager.loadMacroInsideCategory(i);
	});
	
	presetControlRef->addReceiveFunc<float>([this](const float &f){
		clearUserEditMarkers();
		presetManager.loadMacroInsideCategory(floor(f));
	});
	
	presetControlRef->addReceiveFunc<vector<int>>([this](const vector<int> &vi){
		if(vi.empty()) return;
		clearUserEditMarkers();
		presetManager.loadMacroInsideCategory(vi[0]);
	});
	
	presetControlRef->addReceiveFunc<vector<float>>([this](const vector<float> &vf){
		if(vf.empty()) return;
		clearUserEditMarkers();
		presetManager.loadMacroInsideCategory(floor(vf[0]));
	});
	
	// Initialize container
	container = make_shared<ofxOceanodeContainer>(registry, typesRegistry, hostContainer != nullptr ? hostContainer->getRootTransport() : nullptr);
	// Macros share the root timeline instead of keeping a hidden one.
	container->setTimelineHost(hostContainer);
	newNodeListener = container->newNodeCreated.newListener(this, &ofxOceanodeNodeMacro::newNodeCreated);
	allNodesCreatedListener = container->allNodesCreated.newListener(this, &ofxOceanodeNodeMacro::allNodesCreated);
	
	canvas.setContainer(container);
	canvas.setup("Macro " + ofToString(getNumIdentifier()), canvasParentID);
	// Resolve names when needed so renamed macros and preset changes stay current.
	container->setCanvasDisplayPathProvider([this](){
		string name = presetManager.isLocal() ? localName.get() : presetManager.getCurrentMacro();
		if(name.empty()) name = "Macro " + ofToString(getNumIdentifier());
		if(parentContainer == nullptr) return name;
		const string parentID = parentContainer->getCanvasID();
		if(parentID.empty() || parentID == "Canvas" || parentID == "0") return name;
		const string parentPath = parentContainer->getCanvasDisplayPath();
		return parentPath.empty() ? name : parentPath + " / " + name;
	});
	
	// get Snap params from shared
	bool b = ofxOceanodeShared::getSnapToGrid();
	canvas.setSnapToGrid(b);
	int i = ofxOceanodeShared::getSnapGridDivs();
	canvas.setGridDivisions(ofxOceanodeShared::getSnapGridDivs());
	canvas.updateGridSize();
	
	if(additionalInfo != ""){
		presetManager.setLocal(false);
		isLoadingPreset = true;
		// Load router sort order from macro folder before loadPreset()
		{
			string sortOrderFile = additionalInfo + "/router_sort_order.json";
			ofJson sortJson;
			if(ofFile::doesFileExist(sortOrderFile)) sortJson = ofLoadJson(sortOrderFile);
			loadRouterSortFromJson(sortJson);
		}
		presetManager.setInnerPresetLoadingPath(additionalInfo);
		// The name must be available if loading this macro raises a connection error.
		presetManager.setCurrentMacro(ofFilePath::getFileName(additionalInfo));
		container->loadPreset(additionalInfo);
		presetManager.setInnerPresetLoadingPath("");
		isLoadingPreset = false;
		presetManager.updateCategoryFromPath(additionalInfo);
		presetManager.setCurrentMacroPath(additionalInfo);

		loadGlobalDescription(additionalInfo);
		
		// Load snapshots if they exist
		snapshotSystem.loadFromPath(additionalInfo);
		if(!snapshotSystem.isEmpty()) {
			showSnapshotMatrix = true;
		}
	}
	
	snapshotUpdatedListener = ofxOceanodeShared::getSnapshotUpdatedEvent().newListener([this](string &path){
		// Instances hold the library path in different forms (relative,
		// absolute, with ".."), so match them resolved.
		if(usesLibraryMacro(path)) {
			snapshotSystem.loadFromPath(presetManager.getCurrentMacroPath());
			if(!snapshotSystem.isEmpty()) {
				showSnapshotMatrix = true;
			}
		}
	});
	
	macroUpdatedListener = ofxOceanodeShared::getMacroUpdatedEvent().newListener([this](string &s){
		// Another instance of this library Macro saved its definition: reload
		// it in place so new routers appear here at once. Paths are matched
		// resolved, since instances hold them relative, absolute or with "..".
		// The saver already is the saved definition; reloading it would only
		// drop its undo history and the skipped edits of Macros nested in it.
		if(this == definitionSaver) return;
		if(!usesLibraryMacro(s) || isLoadingPreset || !presetManager.getNextPresetPath().empty()) return;
		reloadGlobalDefinition();
	});
	
	// Router sort order inspector region
	addInspectorSeparator("Router Management",ofColor(255,128,0,255));

	memset(guiState.routerSortSepNameBuf, 0, sizeof(guiState.routerSortSepNameBuf));
	addInspectorParameter(routerSortInspector.set("Router Order", [this]() {
		renderRouterSortInterface();
	}));
}

// ─── Router node processing ──────────────────────────────────────────────────

void ofxOceanodeNodeMacro::processRouterNode(ofxOceanodeNode* node){
	shared_ptr<ofAbstractParameter> newCreatedParam;

	// Check for routerDropdown first — it doesn't go through the type registry
	auto* dropdownRouter = dynamic_cast<routerDropdown*>(&node->getNodeModel());
	if(dropdownRouter != nullptr){
		// Build a synced int parameter
		auto paramRef = dynamic_pointer_cast<ofParameter<int>>(dropdownRouter->getValue().newReference());
		auto param = make_shared<ofParameter<int>>();
		param->set(dropdownRouter->getNameParam().get(), paramRef->get(), 0,
		           dropdownRouter->getValue().getMax());

		deleteListeners.push(paramRef->newListener([paramRef, param](int &val){ param->set(paramRef->get()); }));
		deleteListeners.push(param->newListener([paramRef, param](int &val){ paramRef->set(param->get()); }));
		deleteListeners.push(dropdownRouter->getNameParam().newListener([param](string &s){
			param->setName(s);
		}));

		newCreatedParam = param;

		string paramName = newCreatedParam->getName();
		while(getParameterGroup().contains(paramName)) paramName = "_" + paramName;
		newCreatedParam->setName(paramName);

		auto addedAbstract = addParameter(*newCreatedParam.get());

		// The macro pin and router Value are the same metadata endpoint across
		// a canvas boundary. Discovery follows both sides, including nested macros.
		auto& routerValue = dynamic_cast<ofxOceanodeParameter<int>&>(node->getParameters().get("Value"));
		addedAbstract->setDropdownRelay(true);
		addedAbstract->linkDropdownPeer(routerValue);
		auto syncDropdown = [addedAbstract, param, &routerValue](){
		    param->setMin(routerValue.getParameter().getMin());
		    param->setMax(routerValue.getParameter().getMax());
		    addedAbstract->cast<int>().setDropdownOptions(routerValue.getDropdownOptions());
		};
		syncDropdown();
		routerManager.getDropdownListeners()[paramName + "_opts"] =
		    routerValue.dropdownOptionsChanged.newListener(syncDropdown);

		ofParameter<string> nameParamFromRouter = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam();
		nameParamFromRouter = paramName;

		parameterGroupChanged.notify(this);
		deleteListeners.push(node->deleteModule.newListener([this, nameParamFromRouter, paramName](){
			getParameterGroup().remove(nameParamFromRouter);
			routerManager.getDropdownListeners().erase(paramName);
			routerManager.getDropdownListeners().erase(paramName + "_opts");
		}, 0));

		routerManager.updateInfo(node);

		// Auto-register in sort order and set up rename/delete tracking.
		// shared_ptr<string> currentName is shared between the rename listener
		// and the delete listener so that a rename keeps both in sync.
		{
			string rName = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam().get();
			if(!isRouterInSortOrder(rName))
				sortOrder.getOrder().push_back(rName);

			auto currentName = make_shared<string>(rName);
			auto& nameRef = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam();

			deleteListeners.push(nameRef.newListener([this, currentName](string& newName) mutable {
				// Update sort order entry
				for(auto& e : sortOrder.getOrder())
					if(!isSortSeparatorEntry(e) && e == *currentName){ e = newName; break; }
				// Keep routerManager's map in sync so the inspector "isUnknown" check
				// reflects the new name immediately after a runtime rename.
				routerManager.renameRouter(*currentName, newName);
				*currentName = newName;
			}));

			deleteListeners.push(node->deleteModule.newListener([this, currentName](){
				sortOrder.getOrder().erase(
					remove(sortOrder.getOrder().begin(), sortOrder.getOrder().end(), *currentName),
					sortOrder.getOrder().end());
				routerManager.removeRouter(*currentName);
			}));
		}
		return;
	}

	// Generic path for all other router types, router<void> included: its pin
	// relays triggers both ways. A type without a registered router creator
	// gets no pin but is still tracked for rename/sort.
	newCreatedParam = typesRegistry->createRouterFromType(node);
	if(newCreatedParam != nullptr){
		string paramName = newCreatedParam->getName();
		while(getParameterGroup().contains(paramName)) paramName = "_" + paramName;
		newCreatedParam->setName(paramName);
		auto pin = addParameter(*newCreatedParam.get());

		// Types the router does not take (an SC audio port into a number
		// router) go through it to what it feeds inside the macro.
		// router<void> names its port "Val"; it has nothing to forward.
		auto* routerValue = node->getParameters().contains("Value")
			? dynamic_cast<ofxOceanodeAbstractParameter*>(&node->getParameters().get("Value")) : nullptr;
		if(routerValue != nullptr){
			routerValue->forwardToOutConnections();
			pin->setForwardTargets([routerValue](){ return std::vector<ofxOceanodeAbstractParameter*>{routerValue}; });
		}

		ofParameter<string> nameParamFromRouter = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam();
		nameParamFromRouter = paramName;

		parameterGroupChanged.notify(this);
		deleteListeners.push(node->deleteModule.newListener([this, nameParamFromRouter, pin](){
			pin->setForwardTargets(nullptr);
			getParameterGroup().remove(nameParamFromRouter);
		}, 0));
	}

	routerManager.updateInfo(node);

	// Auto-register in sort order and set up rename/delete tracking.
	// shared_ptr<string> currentName is shared between the rename listener
	// and the delete listener so that a rename keeps both in sync.
	{
		string rName = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam().get();
		if(!isRouterInSortOrder(rName))
			sortOrder.getOrder().push_back(rName);

		auto currentName = make_shared<string>(rName);
		auto& nameRef = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam();

		deleteListeners.push(nameRef.newListener([this, currentName](string& newName) mutable {
			// Update sort order entry
			for(auto& e : sortOrder.getOrder())
				if(!isSortSeparatorEntry(e) && e == *currentName){ e = newName; break; }
			// Keep routerManager's map in sync so the inspector "isUnknown" check
			// reflects the new name immediately after a runtime rename.
			routerManager.renameRouter(*currentName, newName);
			*currentName = newName;
		}));

		deleteListeners.push(node->deleteModule.newListener([this, currentName](){
			sortOrder.getOrder().erase(
				remove(sortOrder.getOrder().begin(), sortOrder.getOrder().end(), *currentName),
				sortOrder.getOrder().end());
			routerManager.removeRouter(*currentName);
		}));
	}
}

bool ofxOceanodeNodeMacro::replaceRouterType(ofxOceanodeNode* routerNode, const string& newTypeName){
	auto* oldRouter = routerNode == nullptr ? nullptr : dynamic_cast<abstractRouter*>(&routerNode->getNodeModel());
	if(oldRouter == nullptr || container == nullptr || oldRouter->nodeName() == newTypeName ||
	   newTypeName.rfind("Router ", 0) != 0)
		return false;
	const string name = oldRouter->getNameParam().get();

	// The pin goes with the old router, so its cables are taken off first and
	// put back on the pin of the new one.
	struct Cable {
		ofxOceanodeAbstractParameter* other;
		bool incoming;
		bool persistent;
	};
	vector<Cable> cables;
	auto pinNamed = [this](const string& pinName) -> ofxOceanodeAbstractParameter* {
		return getParameterGroup().contains(pinName)
			? dynamic_cast<ofxOceanodeAbstractParameter*>(&getParameterGroup().get(pinName)) : nullptr;
	};
	auto connectPin = [this](ofxOceanodeAbstractParameter& pin, const vector<Cable>& saved){
		bool all = true;
		for(const auto& cable : saved){
			auto* connection = cable.incoming
				? parentContainer->createConnection(*cable.other, pin)
				: parentContainer->createConnection(pin, *cable.other);
			if(connection != nullptr) connection->setIsPersistent(cable.persistent);
			else all = false;
		}
		return all;
	};
	if(auto* oldPin = parentContainer != nullptr ? pinNamed(name) : nullptr){
		for(auto* connection : oldPin->getInConnections())
			cables.push_back({&connection->getSourceParameter(), true, connection->getIsPersistent()});
		for(auto* connection : oldPin->getOutConnections())
			cables.push_back({&connection->getSinkParameter(), false, connection->getIsPersistent()});
		oldPin->removeAllConnections();
	}

	auto& order = sortOrder.getOrder();
	const auto oldEntry = std::find(order.begin(), order.end(), name);
	const bool wasOrdered = oldEntry != order.end();
	const size_t orderIndex = oldEntry - order.begin();

	// The pin is replaced outside any canvas edit: the parent's undo steps would
	// replay against a pin that no longer exists.
	if(parentContainer != nullptr) parentContainer->clearCanvasHistory();

	auto* newNode = container->replaceRouterType(routerNode, newTypeName);
	if(newNode == nullptr){
		if(auto* oldPin = pinNamed(name); oldPin != nullptr && !cables.empty()) connectPin(*oldPin, cables);
		return false;
	}
	const string newName = static_cast<abstractRouter&>(newNode->getNodeModel()).getNameParam().get();

	// The new router was appended to the pin order: move it back.
	if(wasOrdered){
		auto entry = std::find(order.begin(), order.end(), newName);
		if(entry != order.end()){
			order.erase(entry);
			order.insert(order.begin() + std::min(orderIndex, order.size()), newName);
		}
	}
	syncParameterGroupToSortOrder();

	// Snapshot values stored for the old type cannot be applied to the new one,
	// except between int and float (and their vectors), which are stored alike.
	auto* newValue = newNode->getParameters().contains("Value")
		? dynamic_cast<ofxOceanodeAbstractParameter*>(&newNode->getParameters().get("Value")) : nullptr;
	const string newValueType = newValue != nullptr ? newValue->valueType() : string(typeid(void).name());
	auto storedAlike = [](const string& a, const string& b){
		auto scalar = [](const string& t){ return t == typeid(float).name() || t == typeid(int).name(); };
		auto list = [](const string& t){ return t == typeid(vector<float>).name() || t == typeid(vector<int>).name(); };
		return (scalar(a) && scalar(b)) || (list(a) && list(b));
	};
	for(auto& slot : snapshotSystem.getSnapshots()){
		auto stored = slot.second.routerValues.find(newName);
		if(stored == slot.second.routerValues.end() || stored->second.type == newValueType) continue;
		if(storedAlike(stored->second.type, newValueType)) stored->second.type = newValueType;
		else slot.second.routerValues.erase(stored);
	}

	bool success = true;
	if(!cables.empty()){
		auto* newPin = pinNamed(newName);
		success = newPin != nullptr && connectPin(*newPin, cables);
	}
	// Input or output is read from the inner cables, which are back only now.
	routerManager.updateAllConnections(container.get());
	return success;
}

bool ofxOceanodeNodeMacro::loadMacroSource(const std::string& folder) {
    if(!ofFile::doesFileExist(folder + "/modules.json")) return false;
    presetManager.clearNextPresetPath();
    presetManager.setLocal(true);
    presetManager.setPresetPath(folder);
    presetManager.setCurrentMacroPath("");
    localName = ofFilePath::getFileName(folder);
    snapshotSystem.clearAll();
    isLoadingPreset = true;
    presetManager.setInnerPresetLoadingPath(folder);
    struct LoadingGuard {
        bool& loading; MacroPresetManager& manager;
        ~LoadingGuard() { loading = false; manager.setInnerPresetLoadingPath(""); }
    } guard{isLoadingPreset,presetManager};
    ofJson sort;
    if(ofFile::doesFileExist(folder + "/router_sort_order.json")) sort = ofLoadJson(folder + "/router_sort_order.json");
    loadRouterSortFromJson(sort);
    {
        // Loaded outside a full preset load (MacroMixer activation): nodes
        // still treat their recalled values as a preset recall.
        ofxOceanodeShared::ScopedNestedPresetLoad nestedLoad;
        if(!container->loadPreset(folder)) return false;
    }
    snapshotSystem.loadFromPath(folder);
    showSnapshotMatrix = !snapshotSystem.isEmpty();
    loadGlobalDescription(folder);
    return true;
}

void ofxOceanodeNodeMacro::adoptMacroSource(const std::string& folder) {
    presetManager.setPresetPath(folder);
    localName = ofFilePath::getFileName(folder);
    // (Kept, the origin's snapshots would be written into this folder.)
    snapshotSystem.clearAll();
    snapshotSystem.loadFromPath(folder);
    showSnapshotMatrix = !snapshotSystem.isEmpty();
    loadGlobalDescription(folder);
}

// ─── Node lifecycle callbacks ────────────────────────────────────────────────

void ofxOceanodeNodeMacro::newNodeCreated(ofxOceanodeNode* &node){
	string nodeName = node->getParameters().getName();
	if(ofSplitString(nodeName, " ")[0] == "Router"){
		if(isLoadingPreset){
			// Pre-load nameParam from the router's preset JSON so that
			// allNodesCreated() can build routerByName with the correct saved
			// names instead of the default type labels ("Float", "Int", …).
			// This mirrors what loadPresetBeforeConnections does (step 3), but
			// we need the name to be correct already at allNodesCreated() time
			// (step 2) so our sort-order lookup works.
			if(!presetManager.getInnerPresetLoadingPath().empty()){
				string escapedName = node->getNodeModel().nodeName();
				ofStringReplace(escapedName, " ", "_");
				string filePath = presetManager.getInnerPresetLoadingPath() + "/" + escapedName
				    + "_" + ofToString(node->getNodeModel().getNumIdentifier()) + ".json";
				if(ofFile::doesFileExist(filePath)){
					ofJson routerJson = ofLoadJson(filePath);
					if(!routerJson.empty()){
						// Call abstractRouter::loadBeforeConnections which does
						// ofDeserialize(json, nameParam) — sets the name param
						// to the saved value before allNodesCreated() fires.
						static_cast<abstractRouter*>(&node->getNodeModel())
						    ->loadBeforeConnections(routerJson);
					}
				}
			}
			toCreateRouters.push_back(node);
			return;
		}
		// Interactive creation (not during preset load): use processRouterNode()
		// so the router is immediately added to sortOrder.getOrder() and tracked for
		// renaming/deletion — making it appear in the inspector reorder list right away.
		processRouterNode(node);
	}
	ofEventArgs args;
    node->setActive(active);
    if(active) node->update(args);
}

void ofxOceanodeNodeMacro::allNodesCreated(){
	// ── Collect pre-existing router nodes ────────────────────────────────────
	// Routers that were already in the inner container (from a previous load
	// pass) are merely repositioned by loadPreset_loadNodes() — they do NOT
	// fire newNodeCreated() and therefore are NOT in toCreateRouters.  Without
	// this extra step, sortOrder.getOrder().clear() below would lose those routers
	// from the inspector list even though their parameters are still alive.
	// We must re-add their names to sortOrder.getOrder() WITHOUT calling
	// processRouterNode() again (which would create duplicate parameters and
	// duplicate listeners).
	set<ofxOceanodeNode*> toCreateSet(toCreateRouters.begin(), toCreateRouters.end());
	vector<ofxOceanodeNode*> preExistingRouters;
	for(auto& typeMap : container->getDynamicNodes()){
		if(!typeMap.first.empty() && ofSplitString(typeMap.first, " ")[0] == "Router"){
			for(auto& nodePair : typeMap.second){
				auto* node = nodePair.second.get();
				if(toCreateSet.find(node) == toCreateSet.end()){
					preExistingRouters.push_back(node);
				}
			}
		}
	}

	// Nothing newly created → decide whether we still need to do separator work.
	// If no router was newly created AND neither the parameter group nor the
	// pending sort order contains any separator entries, there is truly nothing
	// to rebuild — preserve the existing sortOrder.getOrder() and bail out early.
	// We must NOT bail when separators are involved: old ones may need to be
	// removed (they have no deleteModule listener) and/or the new preset may
	// bring a different separator layout via sortOrder.getPendingOrder().
	if(toCreateRouters.empty()){
		bool separatorWorkNeeded = false;
		for(int i = 0; i < getParameterGroup().size() && !separatorWorkNeeded; i++){
			const string& pn = getParameterGroup().get(i).getName();
			if(pn.size() > 11 && pn.substr(0, 11) == "SEPARATOR:|") separatorWorkNeeded = true;
		}
		for(const auto& e : sortOrder.getPendingOrder()){
			if(isSortSeparatorEntry(e)){ separatorWorkNeeded = true; break; }
		}
		if(!separatorWorkNeeded){
			sortOrder.getPendingOrder().clear();
			return;
		}
	}

	// Remove any separator parameters left over from a previous load.
	// Router parameters must NOT be removed here — their ofxOceanodeAbstractParameter
	// objects are referenced by existing outer connections and by the type-registry
	// listeners. Recreating them would break those connections. Separator ordering
	// is corrected at the end via syncParameterGroupToSortOrder().
	{
		vector<string> toRemove;
		for(int i = 0; i < getParameterGroup().size(); i++){
			const string& pName = getParameterGroup().get(i).getName();
			if(pName.size() > 11 && pName.substr(0, 11) == "SEPARATOR:|")
				toRemove.push_back(getParameterGroup().get(i).getEscapedName());
		}
		for(const auto& n : toRemove) getParameterGroup().remove(n);
	}

	// Rebuild sortOrder.getOrder() from scratch.
	// processRouterNode() pushes each NEW router name; pre-existing routers are
	// pushed inline below; separators are pushed inline in the sorted path.
	sortOrder.getOrder().clear();

	if(!sortOrder.getPendingOrder().empty()){
		// ── Sorted path ─────────────────────────────────────────────────────
		// Build name→node maps for both new routers (need processRouterNode)
		// and pre-existing ones (already fully set up, just need sort-order entry).
		// Router nameParams have been pre-loaded by newNodeCreated(), so the
		// map keys are the correct saved names, not the default type labels.
		map<string, ofxOceanodeNode*> newRouterByName;
		for(auto* node : toCreateRouters){
			string name = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam().get();
			newRouterByName[name] = node;
		}
		map<string, ofxOceanodeNode*> preExistingByName;
		for(auto* node : preExistingRouters){
			string name = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam().get();
			preExistingByName[name] = node;
		}

		set<ofxOceanodeNode*> processed;

		for(const auto& entry : sortOrder.getPendingOrder()){
			if(isSortSeparatorEntry(entry)){
				// Inject separator into the parameter group AND into the active order.
				addSeparator(getSortSeparatorLabel(entry), getSortSeparatorColor(entry));
				sortOrder.getOrder().push_back(entry);
			} else {
				// New router: needs full processRouterNode() setup.
				auto it = newRouterByName.find(entry);
				if(it != newRouterByName.end()){
					processRouterNode(it->second);   // pushes entry to sortOrder.getOrder()
					ofEventArgs args;
					it->second->update(args);
					processed.insert(it->second);
				} else {
					// Pre-existing router: parameter already exists in the group.
					// Just restore the sort-order entry; syncParameterGroupToSortOrder()
					// at the end will reorder the group correctly (including separators).
					auto it2 = preExistingByName.find(entry);
					if(it2 != preExistingByName.end()){
						if(!isRouterInSortOrder(entry))
							sortOrder.getOrder().push_back(entry);
						processed.insert(it2->second);
					}
					// Entries not found in either map (router was deleted): silently dropped.
				}
			}
		}

		// New routers not listed in the sort order: append in Y-position order
		// (backward compatibility — new routers added to the inner macro).
		vector<ofxOceanodeNode*> remainingNew;
		for(auto* node : toCreateRouters)
			if(processed.find(node) == processed.end()) remainingNew.push_back(node);
		sort(remainingNew.begin(), remainingNew.end(), [](ofxOceanodeNode* a, ofxOceanodeNode* b){
			return a->getNodeGui().getPosition().y < b->getNodeGui().getPosition().y;
		});
		for(auto* node : remainingNew){
			processRouterNode(node);
			ofEventArgs args;
			node->update(args);
		}

		// Pre-existing routers not listed in the sort order: append at the end.
		for(auto* node : preExistingRouters){
			if(processed.find(node) == processed.end()){
				string name = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam().get();
				if(!isRouterInSortOrder(name))
					sortOrder.getOrder().push_back(name);
			}
		}
	} else {
		// ── Unsorted path (no saved order) ──────────────────────────────────
		// Combine all routers (new + pre-existing) and sort by Y-position.
		// Call processRouterNode() only for truly new ones.
		vector<pair<ofxOceanodeNode*, bool>> allRoutersTagged; // {node, isNew}
		for(auto* n : toCreateRouters)    allRoutersTagged.push_back({n, true});
		for(auto* n : preExistingRouters) allRoutersTagged.push_back({n, false});
		sort(allRoutersTagged.begin(), allRoutersTagged.end(),
		     [](const pair<ofxOceanodeNode*, bool>& a, const pair<ofxOceanodeNode*, bool>& b){
			return a.first->getNodeGui().getPosition().y < b.first->getNodeGui().getPosition().y;
		});
		for(auto& tagged : allRoutersTagged){
			ofxOceanodeNode* node = tagged.first;
			bool isNew            = tagged.second;
			if(isNew){
				processRouterNode(node);
				ofEventArgs args;
				node->update(args);
			} else {
				string name = static_cast<abstractRouter*>(&node->getNodeModel())->getNameParam().get();
				if(!isRouterInSortOrder(name))
					sortOrder.getOrder().push_back(name);
			}
		}
	}

	sortOrder.getPendingOrder().clear();
	toCreateRouters.clear();

	// Reorder the parameter group in-place to match sortOrder.getOrder().
	// This places separators at the correct positions relative to router parameters
	// without removing or recreating any parameter objects, so outer connections
	// (which reference specific ofxOceanodeAbstractParameter objects) remain valid.
	syncParameterGroupToSortOrder();
}

// ─── Macro save/load ─────────────────────────────────────────────────────────

namespace {
void clearSavedUserEdits(ofxOceanodeContainer& container){
	container.clearUserEditedValues();
	for(auto* node : container.getAllModules()){
		auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
		if(macro != nullptr && macro->isLocal()) clearSavedUserEdits(*macro->getContainer());
	}
}
}

bool ofxOceanodeNodeMacro::saveLibraryDefinition(const string& path){
	if(path.empty() || isLoadingPreset || !presetManager.getNextPresetPath().empty()) return false;
	oceanodePresetSave::Scope save;
	if(!container->savePreset(path)) return false;
	// Write snapshots without broadcasting a half-written definition.
	snapshotSystem.save(true, "", path, nodeName(), getNumIdentifier());

	ofJson sortJson;
	if(!sortOrder.getOrder().empty()){
		ofJson entries = ofJson::array();
		for(const auto& entry : sortOrder.getOrder()) entries.push_back(entry);
		sortJson["RouterSortOrder"] = entries;
	}
	const bool savedOrder = oceanodePresetSave::saveJson(path + "/router_sort_order.json", sortJson);
	const bool savedDescription = saveGlobalDescription(path);
	if(!savedOrder || !savedDescription || !save.finish()) return false;
	clearSavedUserEdits(*container);
	routerOrderUserEdited = false;
	return true;
}

bool ofxOceanodeNodeMacro::saveGlobalDefinition(bool notifyOtherInstances){
	if(presetManager.isLocal()) return false;
	const string path = presetManager.getCurrentMacroPath();
	if(!saveLibraryDefinition(path)) return false;
	ofxOceanodeShared::snapshotUpdated(path);
	if(notifyOtherInstances) broadcastDefinitionSaved(path, this);
	return true;
}

void ofxOceanodeNodeMacro::broadcastDefinitionSaved(const string& path, const ofxOceanodeNodeMacro* saver){
	// Only compared against `this` by the listeners, never dereferenced.
	const auto* previous = definitionSaver;
	definitionSaver = saver;
	ofxOceanodeShared::macroUpdated(path);
	definitionSaver = previous;
}

bool ofxOceanodeNodeMacro::saveGlobalDefinitionAs(const string& path, bool notifyOtherInstances){
	if(!saveLibraryDefinition(path)) return false;
	presetManager.setLocal(false);
	presetManager.setCurrentMacroPath(path);
	ofxOceanodeShared::updateMacrosStructure();
	presetManager.updateCategoryFromPath(path);
	markMacroReferenceUserEdited();
	ofxOceanodeShared::snapshotUpdated(path);
	if(notifyOtherInstances) broadcastDefinitionSaved(path, this);
	return true;
}

bool ofxOceanodeNodeMacro::saveLocalDefinition(){
	if(!presetManager.isLocal() || isLoadingPreset || !presetManager.getNextPresetPath().empty()) return false;
	// Save just this node and its embedded graph, including Inspector metadata.
	// A new unsaved parent uses a workspace until the parent preset is saved.
	string parentPath = parentContainer ? parentContainer->getPresetStoragePath() : "";
	if(parentPath.empty()) parentPath = getLocalWorkingDirectory();
	if(parentContainer){
		for(auto* node : parentContainer->getAllModules()){
			if(&node->getNodeModel() != this) continue;
			oceanodePresetSave::Scope save;
			node->savePreset(parentPath);
			if(!save.finish()) return false;
			const string stem = nodeName() + "_" + ofToString(getNumIdentifier());
			return ofFile::doesFileExist(parentPath + "/" + stem + ".json") &&
			       ofFile::doesFileExist(parentPath + "/" + stem + "/modules.json");
		}
	}
	return false;
}

bool ofxOceanodeNodeMacro::importPresetContents(const string& path){
	if(!ofFile::doesFileExist(path + "/modules.json")) return false;
	// Work from an independent copy: layout/snapshot autosaves must never write
	// back into the selected preset or any of its embedded local Macros.
	const string importedPath = getLocalWorkingDirectory() + "/Import-" + ofToString(ofGetElapsedTimeMicros());
	if(!ofDirectory(path).copyTo(importedPath, true, true)) return false;
	if(!loadMacroSource(importedPath)) return false;
	string name = ofFilePath::getFileName(ofFilePath::removeTrailingSlash(path));
	const auto separator = name.find("--");
	if(separator != string::npos) name = name.substr(separator + 2);
	localName = name;
	presetManager.setCurrentMacro("");
	presetManager.getCurrentCategory().clear();
	presetManager.setCurrentCategoryMacro(nullptr);
	markMacroReferenceUserEdited();
	return true;
}

bool ofxOceanodeNodeMacro::detachLocalCopy(){
	const string path = getLocalWorkingDirectory() + "/Detached";
	if(!saveLibraryDefinition(path)) return false;
	localName = presetManager.getCurrentMacro();
	presetManager.setLocal(true);
	presetManager.setPresetPath(path);
	markMacroReferenceUserEdited();
	return true;
}

bool ofxOceanodeNodeMacro::usesLibraryMacro(const string& path) const{
	return !presetManager.isLocal() && !presetManager.getCurrentMacroPath().empty() &&
	       resolvedMacroPath(presetManager.getCurrentMacroPath()) == resolvedMacroPath(path);
}

bool ofxOceanodeNodeMacro::sharesGlobalMacroWith(const ofxOceanodeNodeMacro& other) const{
	if(presetManager.isLocal() || other.presetManager.isLocal()) return false;
	const string& path = resolvedGlobalMacroPath();
	return !path.empty() && path == other.resolvedGlobalMacroPath();
}

const string& ofxOceanodeNodeMacro::resolvedGlobalMacroPath() const{
	// Checked every frame by each Macro GUI: resolve only when the path changes.
	const string& path = presetManager.getCurrentMacroPath();
	if(path != resolvedPathSource){
		resolvedPathSource = path;
		resolvedPathCache = path.empty() ? "" : resolvedMacroPath(path).string();
	}
	return resolvedPathCache;
}

ofxOceanodeNodeMacro* ofxOceanodeNodeMacro::sharedWindowOwner() const{
	if(showWindow) return const_cast<ofxOceanodeNodeMacro*>(this);
	for(auto* other : liveMacros()){
		if(other != this && other->showWindow && sharesGlobalMacroWith(*other)) return other;
	}
	return nullptr;
}

int ofxOceanodeNodeMacro::drawnSharedInstanceCount() const{
	// Hidden Macros (Macro Mixer sources, undo captures) are never drawn.
	int count = 1;
	for(auto* other : liveMacros()){
		if(other != this && other->lastDrawnFrame >= lastDrawnFrame - 1 && sharesGlobalMacroWith(*other)) count++;
	}
	return count;
}

ofxOceanodeNodeMacro& ofxOceanodeNodeMacro::windowInstance(){
	if(auto* owner = sharedWindowOwner()) return *owner;
	// liveMacros() is in creation order. Skip instances that weren't drawn last
	// frame (Macro Mixer sources, undo captures, Macros inside inactive nodes).
	const int frame = imguiFrame();
	for(auto* other : liveMacros()){
		if(other == this) break;
		if(other->lastDrawnFrame >= frame - 1 && sharesGlobalMacroWith(*other)) return *other;
	}
	return *this;
}

ofxOceanodeNodeMacro::WindowTarget ofxOceanodeNodeMacro::windowTargetFor(ofxOceanodeNode* node){
	auto& window = windowInstance();
	if(&window == this) return {this, node};
	// Both instances load the same definition, so nodes share their ids.
	for(const auto& item : container->getParameterGroupNodesMap()){
		if(item.second != node) continue;
		const auto& shown = window.container->getParameterGroupNodesMap();
		const auto match = shown.find(item.first);
		return {&window, match == shown.end() ? nullptr : match->second};
	}
	return {&window, nullptr};
}

void ofxOceanodeNodeMacro::activateWindow(bool focus){
	// The open tab keeps its instance; with none open, Show opens this one.
	auto* owner = sharedWindowOwner();
	auto& window = owner != nullptr ? *owner : *this;
	window.showWindow = true;
	window.canvas.forceDockWindow();
	if(focus) window.canvas.requestFocus();
}

void ofxOceanodeNodeMacro::requestCloseSharedWindow(){
	auto* owner = sharedWindowOwner();
	if(owner == nullptr || !owner->reviewUnsavedChangesBeforeClose()) hideSharedWindow();
}

void ofxOceanodeNodeMacro::hideSharedWindow(){
	for(auto* other : liveMacros()){
		if(other == this || sharesGlobalMacroWith(*other)) other->showWindow = false;
	}
}

bool ofxOceanodeNodeMacro::deleteLibraryMacro(const string& path){
	namespace fs = std::filesystem;
	const fs::path target = resolvedMacroPath(path);
	const fs::path relative = target.lexically_relative(resolvedMacroPath("Macros"));
	// remove_all is unrecoverable: accept only a Macro definition inside the library.
	if(relative.empty() || *relative.begin() == ".." || *relative.begin() == "." ||
	   !fs::exists(target / "modules.json")){
		guiState.saveError = "Only Macros in the library can be deleted.";
		return false;
	}
	// Other instances keep their loaded contents; this one must not keep
	// pointing at a folder that no longer exists.
	if(usesLibraryMacro(path) && !detachLocalCopy()){
		guiState.saveError = "Could not keep a local copy, so the Macro was not deleted.";
		return false;
	}
	std::error_code error;
	fs::remove_all(target, error);
	ofxOceanodeShared::updateMacrosStructure();
	if(resolvedMacroPath(guiState.loadSelectionPath) == target){
		guiState.loadSelectionPath.clear();
		guiState.loadSelectionName.clear();
	}
	guiState.hoverMacroPath.clear();
	guiState.confirmOverwrite = false;
	if(error){
		guiState.saveError = "Could not delete Macro: " + error.message();
		return false;
	}
	return true;
}

void ofxOceanodeNodeMacro::requestMacroLoad(const string& path, bool isPreset){
	captureLoadCarryOver(path);
	if(isPreset){
		pendingGuiAction = [this, path](){
			if(ofFile::doesFileExist(path + "/modules.json")) clearContentsForLoad(path);
			if(importPresetContents(path)) applyLoadCarryOver(path);
			else {
				pendingLoadCarryOver.reset();
				guiState.saveError = "Could not import preset.";
			}
		};
	}else{
		presetManager.setNextPresetPath(path);
		pendingMacroReferenceUserEdited = true;
	}
}

void ofxOceanodeNodeMacro::captureLoadCarryOver(const string& path){
	LoadCarryOver carry;
	carry.path = path;
	carry.reuseConnections = guiState.loadReuseConnections;
	carry.keepValues = guiState.loadKeepValues;
	if(carry.keepValues) carry.values = captureInputRouterValues();
	std::set<ofxOceanodeAbstractConnection*> seen;
	for(auto& rawParameter : getParameterGroup()){
		auto pin = dynamic_pointer_cast<ofxOceanodeAbstractParameter>(rawParameter);
		if(pin == nullptr) continue;
		carry.pins.push_back(pin);
		if(!carry.reuseConnections) continue;
		auto connections = pin->getOutConnections();
		connections.insert(connections.end(), pin->getInConnections().begin(), pin->getInConnections().end());
		for(auto* connection : connections){
			if(!seen.insert(connection).second) continue;
			auto& source = connection->getSourceParameter();
			auto& sink = connection->getSinkParameter();
			carry.cables.push_back({source.getGroupHierarchyNames()[0], source.getName(),
			                        sink.getGroupHierarchyNames()[0], sink.getName()});
		}
	}
	pendingLoadCarryOver = std::move(carry);
}

void ofxOceanodeNodeMacro::clearContentsForLoad(const string& path){
	// Kept routers would be renamed one by one, and a name another kept router
	// still uses is refused. Starting empty gives every pin its saved name.
	if(pendingLoadCarryOver && pendingLoadCarryOver->path == path) container->clearContainer();
}

void ofxOceanodeNodeMacro::applyLoadCarryOver(const string& path){
	if(!pendingLoadCarryOver) return;
	const LoadCarryOver carry = std::move(*pendingLoadCarryOver);
	pendingLoadCarryOver.reset();
	if(carry.path != path) return;
	// Removed routers stay in the router list until it is rebuilt.
	routerManager.updateAllConnections(container.get());
	// Values first, so reconnected inputs end on their upstream value.
	if(carry.keepValues) restoreInputRouterValues(carry.values);
	if(parentContainer == nullptr) return;

	// Drop the old cables, except those that still match by pin name when
	// connections are reused, then connect the rest by name.
	auto sameCable = [](const LoadCarryOver::Cable& a, const LoadCarryOver::Cable& b){
		return a.sourceNode == b.sourceNode && a.sourceParameter == b.sourceParameter &&
		       a.sinkNode == b.sinkNode && a.sinkParameter == b.sinkParameter;
	};
	std::vector<LoadCarryOver::Cable> missing;
	if(carry.reuseConnections) missing = carry.cables;
	std::set<ofxOceanodeAbstractParameter*> livePins, oldPins;
	std::set<ofxOceanodeAbstractConnection*> current;
	auto collect = [&](ofxOceanodeAbstractParameter& pin){
		for(auto* connection : pin.getOutConnections()) current.insert(connection);
		for(auto* connection : pin.getInConnections()) current.insert(connection);
	};
	for(auto& rawParameter : getParameterGroup()){
		auto pin = dynamic_pointer_cast<ofxOceanodeAbstractParameter>(rawParameter);
		if(pin == nullptr) continue;
		livePins.insert(pin.get());
		collect(*pin);
	}
	for(auto& pin : carry.pins){
		oldPins.insert(pin.get());
		collect(*pin);
	}
	auto isRemovedPin = [&](ofxOceanodeAbstractParameter& parameter){
		return oldPins.count(&parameter) != 0 && livePins.count(&parameter) == 0;
	};
	for(auto* connection : current){
		auto& source = connection->getSourceParameter();
		auto& sink = connection->getSinkParameter();
		const LoadCarryOver::Cable cable{source.getGroupHierarchyNames()[0], source.getName(),
		                                 sink.getGroupHierarchyNames()[0], sink.getName()};
		auto match = std::find_if(missing.begin(), missing.end(), [&](const LoadCarryOver::Cable& old){ return sameCable(old, cable); });
		if(match == missing.end() || isRemovedPin(source) || isRemovedPin(sink)) connection->deleteSelf();
		else missing.erase(match);
	}
	const auto& nodes = parentContainer->getParameterGroupNodesMap();
	for(const auto& cable : missing){
		// A sink that already took another cable keeps it, as when connecting by hand.
		auto sinkNode = nodes.find(cable.sinkNode);
		if(sinkNode == nodes.end() || !sinkNode->second->getParameters().contains(cable.sinkParameter)) continue;
		auto& sink = static_cast<ofxOceanodeAbstractParameter&>(sinkNode->second->getParameters().get(cable.sinkParameter));
		if(sink.hasInConnection() && !sink.allowsMultipleInputs()) continue;
		parentContainer->createConnectionFromInfo(cable.sourceNode, cable.sourceParameter, cable.sinkNode, cable.sinkParameter);
	}
}

void ofxOceanodeNodeMacro::reloadGlobalDefinition(){
	const string path = presetManager.getCurrentMacroPath();
	// Load router sort order from macro folder before reloading
	{
		string sortOrderFile = path + "/router_sort_order.json";
		ofJson sortJson;
		if(ofFile::doesFileExist(sortOrderFile)) sortJson = ofLoadJson(sortOrderFile);
		loadRouterSortFromJson(sortJson);
	}
	// The saved definition carries the saving instance's router values;
	// keep this instance's exposed values across the reload.
	const auto instanceValues = captureInputRouterValues();
	{
		// Load like every other Macro load: new routers read their saved
		// name before allNodesCreated() places them in the saved order,
		// instead of being published under the type label and appended.
		isLoadingPreset = true;
		presetManager.setInnerPresetLoadingPath(path);
		struct LoadingGuard {
			bool& loading; MacroPresetManager& manager;
			~LoadingGuard() { loading = false; manager.setInnerPresetLoadingPath(""); }
		} guard{isLoadingPreset, presetManager};
		container->loadPreset(path);
	}
	restoreInputRouterValues(instanceValues);

	loadGlobalDescription(path);
}

void ofxOceanodeNodeMacro::discardGlobalEdits(){
	if(presetManager.isLocal() || presetManager.getCurrentMacroPath().empty()) return;
	reloadGlobalDefinition();
	clearSavedUserEdits(*container);
	routerOrderUserEdited = false;
}

void ofxOceanodeNodeMacro::requestMacroSave(){
	pendingGuiAction = [this](){
		if(!(presetManager.isLocal() ? saveLocalDefinition() : saveGlobalDefinition()))
			guiState.saveError = "Could not save Macro contents.";
	};
}

bool ofxOceanodeNodeMacro::saveGlobalDescription(const string& folderPath) const{
	ofJson json;
	json["Description"] = macroDescription.get();
	return oceanodePresetSave::saveJson(folderPath + "/description.json", json);
}

void ofxOceanodeNodeMacro::loadGlobalDescription(const string& folderPath){
	const string filename = folderPath + "/description.json";
	if(!folderPath.empty() && ofFile::doesFileExist(filename)){
		const ofJson json = ofLoadJson(filename);
		macroDescription = json.is_object() && json.contains("Description") && json["Description"].is_string()
			? json["Description"].get<string>() : "";
	}else{
		macroDescription = "";
	}
}

void ofxOceanodeNodeMacro::saveCanvasUndoState(ofJson& json, const string& path){
    const CanvasUndoSnapshotScope scope;
    oceanodePresetSave::Scope save;
    macroSave(json, path);
    if(!save.finish()) throw std::runtime_error("Cannot capture macro for canvas undo");
}

void ofxOceanodeNodeMacro::macroSave(ofJson &json, string path){
    if(canvasUndoSnapshotDepth && !presetManager.isLocal()){
        json["_CanvasUndoReference"] = {{"Macro", presetManager.getCurrentMacro()},
            {"MacroPath", presetManager.getCurrentMacroPath()},
            {"CategoryStruct", presetManager.getCurrentCategory()}};
    }
	if(presetManager.isLocal() || canvasUndoSnapshotDepth){
		string localPath = path + "/" + nodeName() + "_" + ofToString(getNumIdentifier());
		
		oceanodePresetSave::Scope::localMacro(path, nodeName() + "_" + ofToString(getNumIdentifier()));
		if(!container->savePreset(localPath)) return;
		presetManager.setPresetPath(localPath);
		saveGlobalDescription(localPath);
		
		json["LocalPreset"] = true;
		
		// Save snapshots to a separate file in the local macro folder
		snapshotSystem.save(true, "", localPath, nodeName(), getNumIdentifier());
		if(!snapshotSystem.isEmpty()) {
			// Keep saving to JSON for backward compatibility
			ofJson jsonSnapshots;
			for(const auto& pair : snapshotSystem.getSnapshots()) {
				ofJson slotJson;
				slotJson["name"] = pair.second.name;
				slotJson["morphTimeMs"] = pair.second.morphTimeMs;
				slotJson["morphBiPow"] = pair.second.morphBiPow;
				slotJson["routerValues"] = MacroSnapshotSystem::routerValuesToJson(pair.second.routerValues);
				jsonSnapshots[ofToString(pair.first)] = slotJson;
			}
			json["Snapshots"] = jsonSnapshots;
		}
	}
	else
	{
		json["LocalPreset"] = false;
		json["CategoryStruct"] = presetManager.getCurrentCategory();
		json["Macro"] = presetManager.getCurrentMacro();
		json["MacroPath"] = presetManager.getCurrentMacroPath();
	}

	json["RetriggerSnapshotOnActive"] = retriggerSnapshotOnActive.get();

	// Save router sort order for local macros (stored in the preset json).
	// Global macro sort order is saved to the macro folder above.
	if(presetManager.isLocal() || canvasUndoSnapshotDepth) {
		if(!sortOrder.getOrder().empty()) {
			ofJson sortArr = ofJson::array();
			for(const auto& e : sortOrder.getOrder()) sortArr.push_back(e);
			json["RouterSortOrder"] = sortArr;
		}
	}
}

void ofxOceanodeNodeMacro::macroLoad(ofJson &json, string path){
    macroLoadImpl(json,path,"");
}

void ofxOceanodeNodeMacro::macroLoadFromFolder(ofJson& json, const std::string& folder){
    macroLoadImpl(json,ofFilePath::getEnclosingDirectory(folder),folder);
}

void ofxOceanodeNodeMacro::macroLoadImpl(ofJson& json, const std::string& path, const std::string& localFolder){
	presetManager.clearNextPresetPath();
	pendingMacroReferenceUserEdited = false;
//	if(json.count(clearContainerOnLoad.getEscapedName()) == 0){
//		clearContainerOnLoad = false;
//	}else{
//		deserializeParameter(json, clearContainerOnLoad);
//	}
//	deserializeParameter(json, clearContainerOnLoad);

	if(json.count("RetriggerSnapshotOnActive") == 0){
		retriggerSnapshotOnActive = false;
	}else{
		retriggerSnapshotOnActive = json["RetriggerSnapshotOnActive"].get<bool>();
	}
	
//	if(clearContainerOnLoad) container->clearContainer();
	isLoadingPreset = true;

	// Clear existing snapshots to prevent old data persisting
	snapshotSystem.clearAll();

	try {
		presetManager.setLocal(json.value("LocalPreset", true));

		if(presetManager.isLocal()){
			// For local macros: router sort order is stored in the preset json.
			// Load it before container->loadPreset() so allNodesCreated() can use it.
			loadRouterSortFromJson(json);

			string localPath = localFolder.empty() ? path + "/" + nodeName() + "_" + ofToString(getNumIdentifier()) : localFolder;
			presetManager.setInnerPresetLoadingPath(localPath);
			container->loadPreset(localPath);
			presetManager.setInnerPresetLoadingPath("");
			
			// Store the local path for future snapshot saving
			presetManager.setPresetPath(localPath);

			// First check for snapshots.json file in the local macro folder
			string snapshotsFilePath = localPath + "/snapshots.json";
			if(ofFile::doesFileExist(snapshotsFilePath)) {
				snapshotSystem.loadFromPath(localPath);
				if(!snapshotSystem.isEmpty()) {
					showSnapshotMatrix = true;
				}
			}
			// If no separate file, check for embedded snapshots (backward compatibility)
			else if(json.contains("Snapshots") && !json["Snapshots"].is_null()) {
				snapshotSystem.loadFromJson(json["Snapshots"]);
				if(!snapshotSystem.isEmpty()) {
					showSnapshotMatrix = true;
				}
			}
		}else{
			// Reset local path since we're now using a global macro
			presetManager.setPresetPath("");
			
			auto currentCategoryVec = json["CategoryStruct"].get<deque<string>>();
			presetManager.getCurrentCategory() = currentCategoryVec;
			presetManager.setCurrentMacro(json["Macro"]);
			presetManager.setCurrentMacroPath("");
			
			if(presetManager.getCurrentMacroPath().empty()) {
				auto macroDirectoryStructure = ofxOceanodeShared::getMacroDirectoryStructure();
				for(int i = 0 ; i < presetManager.getCurrentCategory().size(); i++){
					string categoryNameToCompare = presetManager.getCurrentCategory()[i];
					macroDirectoryStructure = *std::find_if(macroDirectoryStructure->categories.begin(), macroDirectoryStructure->categories.end(),
															[categoryNameToCompare](shared_ptr<macroCategory> &mc){return mc->name == categoryNameToCompare;});
				}
				presetManager.setCurrentCategoryMacro(macroDirectoryStructure);
				auto iter = std::find_if(presetManager.getCurrentCategoryMacro()->macros.begin(), presetManager.getCurrentCategoryMacro()->macros.end(), [this](const std::pair<string, string> &pair){
					return pair.first == presetManager.getCurrentMacro();
				});
				if(iter != presetManager.getCurrentCategoryMacro()->macros.end()){
					// For global macros: router sort order is stored in the macro
					// folder (not the preset json). Load it before loadPreset() so
					// allNodesCreated() can apply it. Fall back to the preset json
					// for backward compatibility with old presets that stored it there.
					{
						string sortOrderFile = iter->second + "/router_sort_order.json";
						ofJson sortJson;
						if(ofFile::doesFileExist(sortOrderFile)) {
							sortJson = ofLoadJson(sortOrderFile);
						}
						if(!sortJson.empty()) {
							loadRouterSortFromJson(sortJson);
						} else {
							// Backward compat: try the preset json
							loadRouterSortFromJson(json);
						}
					}
					presetManager.setInnerPresetLoadingPath(iter->second);
					container->loadPreset(iter->second);
					presetManager.setInnerPresetLoadingPath("");
					presetManager.setCurrentMacroPath(iter->second);
				}
			} else {
				presetManager.setInnerPresetLoadingPath(presetManager.getCurrentMacroPath());
				container->loadPreset(presetManager.getCurrentMacroPath());
				presetManager.setInnerPresetLoadingPath("");
			}
			
			// Load snapshots if they exist
			if(!presetManager.getCurrentMacroPath().empty()) {
				snapshotSystem.loadFromPath(presetManager.getCurrentMacroPath());
				if(!snapshotSystem.isEmpty()) {
					showSnapshotMatrix = true;
				}
			}
		}
	} catch (ofJson::exception) {
		ofLog() << "Cannot get local preset";
		presetManager.setLocal(true);

		string localPath = localFolder.empty() ? path + "/" + nodeName() + "_" + ofToString(getNumIdentifier()) : localFolder;
		presetManager.setInnerPresetLoadingPath(localPath);
		container->loadPreset(localPath);
		presetManager.setInnerPresetLoadingPath("");

		// Store the local path for future snapshot saving
		presetManager.setPresetPath(localPath);
	}
    // History embeds every macro definition locally, then restores the original
    // library identity without replacing the just-restored live graph.
    if(json.contains("_CanvasUndoReference")){
        const auto& reference = json["_CanvasUndoReference"];
        presetManager.setLocal(false);
        presetManager.setPresetPath("");
        const auto sourcePath = reference["MacroPath"].get<string>();
        if(!sourcePath.empty()) presetManager.updateCategoryFromPath(sourcePath);
        presetManager.setCurrentMacro(reference["Macro"].get<string>());
        presetManager.setCurrentMacroPath(reference["MacroPath"].get<string>());
        presetManager.getCurrentCategory() = reference["CategoryStruct"].get<std::deque<string>>();
    }
	isLoadingPreset = false;
}

// ─── Preset lifecycle overrides ──────────────────────────────────────────────

void ofxOceanodeNodeMacro::loadBeforeConnections(ofJson &json){
	// Nested connection errors occur before the usual inspector-parameter load.
	if(json.contains(localName.getEscapedName()) && json[localName.getEscapedName()].is_string()){
		ofDeserialize(json, localName);
	}
}

void ofxOceanodeNodeMacro::presetRecallBeforeSettingParameters(ofJson &json){
	// A pin whose router is fed from inside is an output: what was saved for
	// it is only what the inner source gave on the day of the save. Loaded, it
	// would write over what that source gives now, and the source says nothing
	// more until it changes (a sample loader's buffer numbers, right for one
	// session only, reached the next Macro from the preset for good).
	if(container == nullptr || !json.is_object()) return;
	for(auto* node : container->getAllModules()){
		if(node == nullptr) continue;
		auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel());
		if(router == nullptr || !node->getParameters().contains("Value")) continue;
		auto* value = dynamic_cast<ofxOceanodeAbstractParameter*>(&node->getParameters().get("Value"));
		if(value == nullptr || !value->hasInConnection()) continue;
		const string name = router->getNameParam().get();
		if(!getParameterGroup().contains(name)) continue;
		json.erase(getParameterGroup().get(name).getEscapedName());
	}
}

void ofxOceanodeNodeMacro::presetRecallAfterSettingParameters(ofJson &json){
	if(!presetManager.isLocal()) loadGlobalDescription(presetManager.getCurrentMacroPath());
}

void ofxOceanodeNodeMacro::presetWillBeLoaded(){
	container->loadPreset_presetWillBeLoaded();
	snapshotSystem.clearAll();
}

void ofxOceanodeNodeMacro::presetHasLoaded(){
}

void ofxOceanodeNodeMacro::activateConnections(){
}

void ofxOceanodeNodeMacro::deactivateConnections(){
}

// ─── Snapshot store/load ─────────────────────────────────────────────────────

void ofxOceanodeNodeMacro::loadRouterSnapshot(int slot) {
	const SnapshotData* snapData = snapshotSystem.getSnapshot(slot);
	if(snapData == nullptr) return;

	routerManager.updateAllConnections(container.get());
	// A pin with a cable into it stays on what the cable gives: the recall
	// leaves its router alone, glide included. The cable writes only when its
	// source changes, so a recalled value would stay until then (a volume
	// pin held at 0 by a constant would open on the slot's level and never
	// close).
	auto values = snapData->routerValues;
	{
		auto& pins = getParameterGroup();
		for(auto it = values.begin(); it != values.end();) {
			auto* pin = pins.contains(it->first) ? dynamic_cast<ofxOceanodeAbstractParameter*>(&pins.get(it->first)) : nullptr;
			if(pin != nullptr && pin->hasInConnection()) it = values.erase(it);
			else ++it;
		}
	}

	activeSnapshotSlotListener.unsubscribe();
	activeSnapshotSlot = slot;
	activeSnapshotSlotListener = activeSnapshotSlot.newListener([this](int& slot){
		if(slot >= 0) {
			loadRouterSnapshot(slot);
		}
	});

	// Use the destination snapshot's morph time (and update the displayed sliders)
	morphEngine.getMorphMs() = snapData->morphTimeMs;
	morphEngine.getMorphBiPow() = snapData->morphBiPow;

	if(morphEngine.getMorphMs() > 0.f) {
		// Stop any ongoing interpolation
		morphEngine.stop();

		// Capture current router values as interpolation start
		std::map<std::string, RouterSnapshot> startValues;
		for(auto& routerPair : routerManager.getRouterNodes()) {
			if(!routerPair.second.isInput) continue;
			auto& router = routerPair.second;
			auto& params = router.node->getParameters();
			if(!params.contains("Value")) continue;
			auto valueParam = dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get("Value"));
			if(!valueParam) continue;
			abstractRouter* absRouter = dynamic_cast<abstractRouter*>(&router.node->getNodeModel());
			if(absRouter == nullptr || absRouter->isExcludeFromSnapshot()) continue;
			if(!shouldInterpolateType(valueParam->valueType())) continue;

			try {
				RouterSnapshot startSnap = MacroRouterValueDispatch::captureForInterpolation(valueParam);
				startValues[router.routerName] = startSnap;
			} catch(const std::exception& e) {
				ofLogError("Snapshot") << "Error capturing start value: " << e.what();
			}
		}

		// Set target values
		std::map<std::string, RouterSnapshot> targetValues;
		for(const auto& pair : values) {
			targetValues[pair.first] = pair.second;
		}

		// Apply non-interpolatable types immediately (bool, string, void)
		for(auto& routerPair : routerManager.getRouterNodes()) {
			if(!routerPair.second.isInput) continue;
			auto valueIt = values.find(routerPair.second.routerName);
			if(valueIt == values.end()) continue;
			if(shouldInterpolateType(valueIt->second.type)) continue;

			auto& router = routerPair.second;
			auto& params = router.node->getParameters();
			if(!params.contains("Value")) continue;
			auto valueParam = dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get("Value"));
			if(!valueParam) continue;
			abstractRouter* absRouter = dynamic_cast<abstractRouter*>(&router.node->getNodeModel());
			if(absRouter == nullptr || absRouter->isExcludeFromSnapshot()) continue;

			try {
				MacroRouterValueDispatch::applyValue(valueParam, valueIt->second);
			} catch(const std::exception& e) {
				ofLogError("Snapshot") << "Error applying immediate value: " << e.what();
			}
		}

		// Start interpolation
		morphEngine.startMorph(morphEngine.getMorphMs(), morphEngine.getMorphBiPow(),
		                       startValues, targetValues);

	} else {
		// Immediate apply
		morphEngine.setComplete();

		for(auto& routerPair : routerManager.getRouterNodes()) {
			if(!routerPair.second.isInput) continue;

			auto valueIt = values.find(routerPair.second.routerName);
			if(valueIt == values.end()) continue;

			auto& router = routerPair.second;
			auto& params = router.node->getParameters();
			if(!params.contains("Value")) continue; // void routers have no restorable value
			auto valueParam = dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get("Value"));
			if(!valueParam) continue;
			abstractRouter* absRouter = dynamic_cast<abstractRouter*>(&router.node->getNodeModel());
			if(absRouter == nullptr) continue;
			if(absRouter->isExcludeFromSnapshot()) continue;

			try {
				MacroRouterValueDispatch::applyValue(valueParam, valueIt->second);
			} catch(const std::exception& e) {
				ofLogError("Snapshot") << "Error loading value: " << e.what();
			}
		}
	}

	snapshotSystem.setCurrentSlot(slot);
}


std::map<std::string, RouterSnapshot> ofxOceanodeNodeMacro::captureInputRouterValues(){
	std::map<std::string, RouterSnapshot> values;
	routerManager.updateAllConnections(container.get());
	for(auto& routerPair : routerManager.getRouterNodes()){
		auto& router = routerPair.second;
		if(!router.isInput) continue;
		auto& params = router.node->getParameters();
		if(!params.contains("Value")) continue;
		auto valueParam = dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get("Value"));
		if(!valueParam) continue;
		try {
			values[router.routerName] = MacroRouterValueDispatch::captureValue(valueParam);
		} catch(const std::exception& e) {
			ofLogError("Macro") << "Error capturing router value: " << e.what();
		}
	}
	return values;
}

void ofxOceanodeNodeMacro::restoreInputRouterValues(const std::map<std::string, RouterSnapshot>& values){
	routerManager.updateAllConnections(container.get());
	for(auto& routerPair : routerManager.getRouterNodes()){
		auto& router = routerPair.second;
		if(!router.isInput) continue;
		auto valueIt = values.find(router.routerName);
		if(valueIt == values.end()) continue; // New router: keep the saved default
		auto& params = router.node->getParameters();
		if(!params.contains("Value")) continue;
		auto valueParam = dynamic_cast<ofxOceanodeAbstractParameter*>(&params.get("Value"));
		if(!valueParam || valueParam->valueType() != valueIt->second.type) continue;
		try {
			MacroRouterValueDispatch::applyValue(valueParam, valueIt->second);
		} catch(const std::exception& e) {
			ofLogError("Macro") << "Error restoring router value: " << e.what();
		}
	}
}

// ─────────────────────────────────────────────────────────────────────────────
// Snapshot methods — delegated to snapshotSystem
// ─────────────────────────────────────────────────────────────────────────────

void ofxOceanodeNodeMacro::storeRouterSnapshot(int slot) {
	routerManager.updateAllConnections(container.get());
	snapshotSystem.storeSnapshot(slot, routerManager.getRouterNodes(), morphEngine.getMorphMs(), morphEngine.getMorphBiPow());

	// Save snapshots to disk immediately for both local and global presets
	snapshotSystem.save(presetManager.isLocal(), presetManager.getCurrentMacroPath(), presetManager.getPresetPath(), nodeName(), getNumIdentifier());
}

void ofxOceanodeNodeMacro::syncSnapshotsFromDisk() {
	if(!presetManager.isLocal() && !presetManager.getCurrentMacroPath().empty()) {
		snapshotSystem.syncFromDisk(presetManager.getCurrentMacroPath());
		if(!snapshotSystem.isEmpty()) {
			showSnapshotMatrix = true;
		}
	}
}

void ofxOceanodeNodeMacro::onMatrixSizeChanged(int& value) {
	matrixRows.set(ofClamp(matrixRows.get(), 1, 8));
	matrixCols.set(ofClamp(matrixCols.get(), 1, 8));
}

// ─── changeRouterType ────────────────────────────────────────────────────────

void ofxOceanodeNodeMacro::changeRouterType(const std::string& routerName, const std::string& newTypeName) {
	auto it = routerManager.getRouterNodes().find(routerName);
	if(it == routerManager.getRouterNodes().end()) return;
	auto* routerNode = it->second.node;
	glm::vec2 oldPos = routerNode->getNodeGui().getPosition();

	// 1. Find where this router sits in the sort order so we can restore it later.
	int sortIdx = -1;
	for(int i = 0; i < (int)sortOrder.getOrder().size(); ++i){
		if(!isSortSeparatorEntry(sortOrder.getOrder()[i]) && sortOrder.getOrder()[i] == routerName){
			sortIdx = i; break;
		}
	}

	// 2. Capture inner-container connection info as plain strings before the node
	//    is deleted (pointers become invalid after deleteSelf()).
	string oldGroupEscaped = routerNode->getParameters().getEscapedName();
	struct ConnInfo { string srcGroup, srcParam, sinkGroup, sinkParam; };
	vector<ConnInfo> savedConns;
	for(auto& conn : container->getAllConnections()){
		string srcG = conn->getSourceParameter().getGroupHierarchyNames()[0];
		string snkG = conn->getSinkParameter().getGroupHierarchyNames()[0];
		if(srcG == oldGroupEscaped || snkG == oldGroupEscaped){
			savedConns.push_back({srcG, conn->getSourceParameter().getName(),
			                      snkG, conn->getSinkParameter().getName()});
		}
	}

	// 3. Delete the old router.
	//    Fires deleteModule listeners: removes the published param from
	//    getParameterGroup(), removes routerName from sortOrder.getOrder(),
	//    and removes the node from the container's dynamicNodes map.
	routerNode->deleteSelf();
	routerNode = nullptr;

	// 4. Create the new router.
	//    Because isLoadingPreset == false, the newNodeCreated event listener
	//    calls processRouterNode() immediately, which adds a new published
	//    parameter and pushes the default type-label name onto sortOrder.getOrder().
	auto* newNode = container->createNodeFromName(newTypeName);
	if(!newNode) return;

	newNode->getNodeGui().setPosition(oldPos);

	// 5. Rename the new router back to the original name.
	//    The rename listener installed by processRouterNode() will synchronise
	//    sortOrder.getOrder() (default label → routerName) and routerManager's map.
	//    It does NOT rename the published macro parameter for generic (non-dropdown)
	//    routers, so we do that manually afterwards.
	string newNodeDefaultParamName = static_cast<abstractRouter*>(&newNode->getNodeModel())->getNameParam().get();
	static_cast<abstractRouter*>(&newNode->getNodeModel())->getNameParam().set(routerName);
	// Rename the published macro parameter to match (generic routers only – dropdown
	// installs its own listener that already does this).
	if(!routerName.empty() && getParameterGroup().contains(newNodeDefaultParamName)){
		getParameterGroup().get(newNodeDefaultParamName).setName(routerName);
	}

	// 6. Restore sort-order position.
	//    After steps 4+5 routerName sits at the end of sortOrder.getOrder().
	//    Move it back to the saved index.
	if(sortIdx >= 0){
		auto entryIt = std::find(sortOrder.getOrder().begin(), sortOrder.getOrder().end(), routerName);
		if(entryIt != sortOrder.getOrder().end()){
			sortOrder.getOrder().erase(entryIt);
			int insertAt = std::min(sortIdx, (int)sortOrder.getOrder().size());
			sortOrder.getOrder().insert(sortOrder.getOrder().begin() + insertAt, routerName);
		}
	}

	// 7. Reconnect inner-container connections (best-effort).
	//    Incompatible type pairs will silently fail — that is expected when
	//    switching between fundamentally different types.
	string newGroupEscaped = newNode->getParameters().getEscapedName();
	for(auto& ci : savedConns){
		string srcG = (ci.srcGroup == oldGroupEscaped) ? newGroupEscaped : ci.srcGroup;
		string snkG = (ci.sinkGroup == oldGroupEscaped) ? newGroupEscaped : ci.sinkGroup;
		container->createConnectionFromInfo(srcG, ci.srcParam, snkG, ci.sinkParam);
	}

	// 8. Sync the macro's parameter-group order to the (restored) sort order
	//    and broadcast the structural change to the outer container.
	syncParameterGroupToSortOrder();
	parameterGroupChanged.notify(this);
}

std::map<string, ofxOceanodeAbstractParameter*> ofxOceanodeNodeMacro::getExposedRouterParameters() const {
    std::map<string, ofxOceanodeAbstractParameter*> parameters;
    for(const auto& entry : routerManager.getRouterNodes()){
        auto* node = entry.second.node;
        if(!node) continue;
        auto& group = node->getParameters();
        const string name = group.contains("Value") ? "Value" : group.contains("Val") ? "Val" : "";
        if(!name.empty()) parameters[entry.first] = &static_cast<ofxOceanodeAbstractParameter&>(group.get(name));
    }
    return parameters;
}
