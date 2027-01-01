//
//  ofxOceanode.h
//  example-basic
//
//  Created by Eduard Frigola on 19/06/2017.
//
//

#ifndef ofxOceanode_h
#define ofxOceanode_h

#include "ofxOceanodeCanvas.h"
#include "ofxOceanodeControls.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeNode.h"
#include "ofxOceanodeNodeRegistry.h"
#include "ofxOceanodeTypesRegistry.h"
#include "ofxOceanodeScope.h"
#include "ofxOceanodeTime.h"
#include "MacroMixerMixing.h"

//#include "ofxOceanodeAbstractTimeline.h"

#include "ofxImGui.h"
#include "imgui.h"
#include "ofxOceanodeColors.h"
#include "router.h"
#include "portal.h"
#include "Nodes/Default_Nodes/portalSelector.h"
#include "bufferNode.h"
#include "bufferHeader.h"
#include "bufferHeaderPro.h"

class ofxOceanodeWindowManager;
class ofxOceanodeHelp;
class ofxOceanodeNodePool;
class ofxOceanodeLayouts;
class ofxOceanodeThemeManager;
class ofxOceanodeAppConfig;
class ofxOceanodeSplash;

class ofxOceanode {
public:
    ofxOceanode();
    ~ofxOceanode();
    
    // Opens a file or folder with the system's default application
    // (Finder for a folder on macOS).
    static void openWithDefaultApp(const std::string& path);

    void setup();
    
    void update();
    
    void draw();
    
    void exit();

    // The startup splash is shown by every app. Call before setup() to opt out.
    void setStartupSplashEnabled(bool enabled){ startupSplashEnabled = enabled; }
    // An addon that starts something slow (an audio server, say) holds the
    // splash open until it is ready. Each hold needs one release; the splash
    // gives up waiting after a timeout.
    void holdStartupSplash();
    void releaseStartupSplash();

    // Hosts with custom Quit commands should call this before ofExit().
    void requestQuit();
    
    template<typename T>
    void registerModel(string category = "Default"){
        nodeRegistry->registerModel<T>(category);
    };
    
    template<typename T, typename... Args>
    void registerModel(string category, Args... args){
        nodeRegistry->registerModel<T>(category, args...);
    };

    template<typename T, typename... Args>
    void registerModel(string category, ofxOceanodeNodeRegistrationFlags registrationFlags, Args... args){
        nodeRegistry->registerModel<T>(category, registrationFlags, args...);
    }

    template<typename T, typename... Args>
    bool refreshModel(string category, Args... args){
        return nodeRegistry->refreshModel<T, Args...>(category, args...);
    }

    // The same when the node's name is known (no model built to read it)
    template<typename T, typename... Args>
    bool refreshModelNamed(const string& name, string category, Args... args){
        return nodeRegistry->refreshModelNamed<T, Args...>(name, category, args...);
    }

    // Addons own their menu action and optional background-task/UI callbacks.
    void registerConfigMenuItem(const std::string &label, std::function<void()> selected,
                                std::function<void()> update = {}, std::function<void()> draw = {},
                                std::function<bool()> enabled = {}){
        configMenuItems[label] = {std::move(selected), std::move(update), std::move(draw), std::move(enabled)};
    }

    // Utility actions appear in Help > Utilities and keep running when its menu is closed.
    void registerUtilityMenuItem(const std::string &label, std::function<void()> selected,
                                 std::function<void()> update = {}, std::function<void()> draw = {},
                                 std::function<bool()> enabled = {}){
        utilityMenuItems[label] = {std::move(selected), std::move(update), std::move(draw), std::move(enabled)};
    }
    
    template<typename T>
    void registerBuiltInType(string name, T defaultValue){
        typesRegistry->registerType<T>(name);
        nodeRegistry->registerModel<portalSelector<T>>("Portal", name, defaultValue);
    };

    template<typename T>
    void registerType(string name = typeid(T).name(), T defaultValue = T()){
        typesRegistry->registerType<T>(name);
        nodeRegistry->registerModel<router<T>>("Router", name, defaultValue);
		nodeRegistry->registerModel<portal<T>>("Portal", name, defaultValue);
		nodeRegistry->registerModel<portalSelector<T>>("Portal", name, defaultValue);
    };
    template<typename T>
    void registerType(string name,T defaultValue,MacroMixerMixing::Definition<T> mixing){
        registerType<T>(name,defaultValue);
        auto& registry=MacroMixerMixing::registry();
        if(registry.registerValueType<T>(mixing.type,"Router "+name,mixing.validate,defaultValue)) {
            registry.registerValuePolicy<T>(mixing.type,mixing.policy,mixing.label,mixing.mix,mixing.options,true);
            if(mixing.allowSwitch) registry.registerSwitchPolicy(mixing.type);
        }
    }
    
    template<typename T1, typename T2 = T1>
    void registerTypeWithBufferAndHeader(string name = typeid(T1).name(), T1 defaultValue = T1(),
                      std::function<void(T1&, T2&)> bufferAssignFunction = [](T1 &data, T2 &container){container = data;},
                      std::function<T1(T2&)> bufferReturnFunction = [](T2 &container)->T1{return container;},
                      std::function<bool(T1&)> bufferCheckFunction = [](T1 &data)->bool{return true;}){
        typesRegistry->registerType<T1>(name);
        nodeRegistry->registerModel<router<T1>>("Router", name, defaultValue);
        nodeRegistry->registerModel<portal<T1>>("Portal", name, defaultValue);
        nodeRegistry->registerModel<portalSelector<T1>>("Portal", name, defaultValue);
        nodeRegistry->registerModel<bufferNode<T1, T2>>("Buffer", name, defaultValue, false, bufferAssignFunction, bufferReturnFunction, bufferCheckFunction);
        typesRegistry->registerType<buffer<T1, T2>*>("buffer_" + name);
        nodeRegistry->registerModel<router<buffer<T1, T2>*>>("Router", "buffer_" + name, nullptr);
        nodeRegistry->registerModel<portal<buffer<T1, T2>*>>("Portal", "buffer_" + name, nullptr);
        nodeRegistry->registerModel<portalSelector<buffer<T1, T2>*>>("Portal", "buffer_" + name, nullptr);
        nodeRegistry->registerModel<bufferHeader<T1, T2>>("Header", name, defaultValue);
        nodeRegistry->registerModel<bufferHeaderPro<T1, T2>>("HeaderPro", name, defaultValue);
        registerType<std::vector<T1>>("v_" + name, std::vector<T1>(1, defaultValue));
    };
    
    template<typename T>
    shared_ptr<T> addController(){
        return controls->addController<T>();
    }
    
    template<typename T>
    shared_ptr<T> getController(){
        return controls->get<T>();
    }

    std::shared_ptr<ofxOceanodeContainer> getContainer() const { return container; }
    void addController(std::shared_ptr<ofxOceanodeBaseController> controller) {
        controls->getControllers().push_back(std::move(controller));
    }

    void loadPreset(std::string presetPathRelativeToData); //call preset via path
    
    void loadPreset(std::string bank, std::string name); //call preset via bank and name

    ofxOceanodeTimelineManager& getTimelineManager(){ return container->getTimelineManager(); }
    const ofxOceanodeTimelineManager& getTimelineManager() const { return container->getTimelineManager(); }
    
   template<typename T>
    void registerScope(std::function<void(ofxOceanodeAbstractParameter* p, ImVec2 size)> func){
        ofxOceanodeScope::getInstance()->addScopeRenderer(
            typeid(T).name(),
            std::move(func),
            true
        );
    }
    
    void togglePlay(){
        oceanodeTime->togglePlay();
    }
    
    void disableRenderAll();
    void disableRenderHistograms();

private:
    std::function<void()> restoreCloseHandler;
    void registerDefaultTypes();      // ofxOceanodeDefaultTypes.cpp
    void registerDefaultNodes();      // ofxOceanodeDefaultNodes.cpp
    void registerDefaultRouting();    // ofxOceanodeDefaultRouting.cpp
    struct MenuItemCallbacks {
        std::function<void()> selected, update, draw;
        std::function<bool()> enabled;
    };
    std::map<std::string, MenuItemCallbacks> configMenuItems, utilityMenuItems;
    ofxOceanodeCanvas canvas;
    shared_ptr<ofxOceanodeContainer> container;
    ofxOceanodeContainer::UnusedNodePlan unusedNodePlan;
    std::weak_ptr<ofxOceanodeContainer> unusedNodeContainer;
    bool showUnusedNodesWindow = false;
    bool focusUnusedNodesWindow = false;
    std::string unusedNodesSelectedNode;
    int unusedNodesSelectedGroup = -1;
    int unusedNodesOpenGroup = -1;            // fold state to open on the next frame
    bool unusedNodesScrollToSelection = false; // keep a key-selected row in view
    void drawUnusedNodesWindow();
    bool unusedNodesPlanChanged = false;
    unique_ptr<ofxOceanodeControls> controls;
    unique_ptr<ofxOceanodeHelp> help;
    unique_ptr<ofxOceanodeNodePool> nodePool;
    
    shared_ptr<ofxOceanodeNodeRegistry> nodeRegistry;
    shared_ptr<ofxOceanodeTypesRegistry> typesRegistry;
    ofxOceanodeScope* scope;
    
    ofxOceanodeTime* oceanodeTime;

    
//    vector<ofxOceanodeAbstractTimeline> timelines;
    
    ofxImGui::Gui gui;
    std::unique_ptr<ofxOceanodeWindowManager> windows;
#ifdef TARGET_OSX
    std::weak_ptr<ofAppGLFWWindow> titleWindow;
    std::string originalWindowTitle;
    bool windowTitleCaptured = false;
#endif
    static std::string userManualPath();
    void showHelpPopUp();
    void drawMenuBar();
    bool showMetrics = false;
    bool openQuickTips = false;
    std::vector<double> globalTapTimes; // the menu bar's tap tempo (seconds)

    
    ofParameter<int> oscReceiverPort;
#ifdef OFXOCEANODE_USE_OSC
    ofxOscReceiver oscReceiver;
    ofEventListener receiverPortChanged;
    
    void receiveOsc();
#endif
    
    // Startup preset from the command line: <app> [path/to/preset] [delay=ms] [show],
    // or else the Config menu's autorun preset.
    struct StartupPreset{
        std::string path;           // waiting to be requested
        std::string listed;         // the autorun preset as the Presets menu lists it: "<bank>/<number>--<name>"
        bool show = false;          // "show" was given: autorun leaves show mode on
        uint64_t delayMs = 0;
        uint64_t firstUpdateMs = 0;
        bool timing = false;
        std::string requested;      // requested, waiting for the load to finish
        uint64_t requestFrame = 0;
    } startupPreset;
    void readStartupArguments();
    void updateStartupPreset();

    // The Config menu's Daily Restart: a countdown the user can cancel, then
    // the computer is restarted and the app quits.
    struct DailyRestart{
        int previousSeconds = -1;   // the clock when it was last read, in seconds since midnight
        uint64_t lastCheckMs = 0;   // when that was: the clock is read once a minute
        bool counting = false;
        bool focusPending = false;  // the countdown window takes the focus when it opens
        uint64_t deadlineMs = 0;
    } dailyRestart;
    void updateDailyRestart();
    void drawDailyRestartCountdown();
    // Floating (TopMost) windows float only while the app is in front and no modal is open.
    void updateTopMostViewports();

    ofEventListener presetLoadedListener;
    ofEventListener presetSavedListener;
    bool presetCanvasCenterPending = false;
    bool drawing = false;   // true while draw() runs; see the guard there

    std::unique_ptr<ofxOceanodeLayouts> layouts;
    std::unique_ptr<ofxOceanodeThemeManager> theme;
    std::unique_ptr<ofxOceanodeAppConfig> appConfig;
    std::unique_ptr<ofxOceanodeSplash> splash;
    bool startupSplashEnabled = true;
};

#endif /* ofxOceanode_h */
