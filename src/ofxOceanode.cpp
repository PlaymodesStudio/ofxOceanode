//
//  ofxOceanode.cpp
//  example-basic
//
//  Created by Eduard Frigola Bagué on 13/04/2020.
//

#include "ofxOceanode.h"
#include "ofxOceanodePresetsController.h"
#if defined(TARGET_GLFW_WINDOW)
#include "ofAppGLFWWindow.h"
#include <GLFW/glfw3.h>
#endif
#include "ofxOceanodeTheme.h"
#include "ofxOceanodeColors.h"
#include "ofxOceanodeMenu.h"
#include "ofxOceanodeMenuLabel.h"
#include "ofxOceanodeTransportWidgets.h"
#include "ofxOceanodeShared.h"
#include "ofxOceanodeTimeController.h"
#include "imgui_internal.h"
#include "ofxOceanodeClipboard.h"
#include "ofxOceanodeWindowManager.h"
#include "ofxOceanodeDockTabSpacing.h"
#include "ofxOceanodeHelp.h"
#include "ofxOceanodeNodePool.h"
#include "ofxOceanodeNodeMacro.h"
#include "ofxOceanodeMacroMixer.h"
#include "ofxOceanodeLayouts.h"
#include "ofxOceanodeThemeManager.h"
#include "ofxOceanodeAppConfig.h"
#include "ofxOceanodeSplash.h"
#include "ofxOceanodeDailyRestart.h"
#include "Controls/PresetFileCleanupReview.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#ifdef TARGET_WIN32
#include <shellapi.h>
#endif
#if defined(TARGET_OSX)
#include <objc/message.h>
#include <objc/runtime.h>
#include <crt_externs.h>
#endif
#include <fstream>
#include <iostream>

namespace {
// Recorded before main(): openFrameworks changes the working directory on
// startup, and a relative preset argument is relative to the launch folder.
const std::filesystem::path launchDirectory = [](){
    std::error_code error;
    return std::filesystem::current_path(error);
}();

// The process arguments, read without the host app's main() passing them on.
std::vector<std::string> processArguments(){
    std::vector<std::string> arguments;
#if defined(TARGET_OSX)
    const int count = *_NSGetArgc();
    char** values = *_NSGetArgv();
    for(int i = 1; i < count; i++) arguments.emplace_back(values[i]);
#elif defined(TARGET_WIN32)
    if(__argv != nullptr)
        for(int i = 1; i < __argc; i++) arguments.emplace_back(__argv[i]);
#elif defined(TARGET_LINUX)
    std::ifstream commandLine("/proc/self/cmdline", std::ios::binary);
    std::string argument;
    bool first = true;
    while(std::getline(commandLine, argument, '\0')){
        if(!first) arguments.push_back(argument);
        first = false;
    }
#endif
    return arguments;
}

#if defined(TARGET_GLFW_WINDOW)
std::map<GLFWwindow*, std::function<void()>> closeRequests;
void guardWindowClose(GLFWwindow* window){
    // GLFW has already raised this flag. Clear it before OF sees it: its
    // original callback immediately notifies the host's destructive exit().
    glfwSetWindowShouldClose(window, GLFW_FALSE);
    auto found = closeRequests.find(window);
    if(found != closeRequests.end()) found->second();
}
#endif
bool mainWindowIsFullscreen(){
    if(ofGetWindowMode() == OF_FULLSCREEN) return true;
#if defined(TARGET_OSX)
    // The green button enters native fullscreen, which ofGetWindowMode() does not report.
    auto window = static_cast<id>(ofGetCocoaWindow());
    if(window == nullptr) return false;
    constexpr unsigned long fullScreenMask = 1ul << 14; // NSWindowStyleMaskFullScreen
    const auto styleMask = reinterpret_cast<unsigned long(*)(id, SEL)>(objc_msgSend)(window, sel_registerName("styleMask"));
    return (styleMask & fullScreenMask) != 0;
#else
    return false;
#endif
}

void resetPresetCanvasViews(ofxOceanodeContainer* current, ofxOceanodeCanvas* currentCanvas){
    currentCanvas->resetViewToOrigin();
    for(auto* node : current->getAllModules()){
        if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel())){
            resetPresetCanvasViews(macro->getContainer().get(), macro->getCanvas());
        }
    }
}
}

ofxOceanode::ofxOceanode(){
    windows = std::make_unique<ofxOceanodeWindowManager>();
    appConfig = std::make_unique<ofxOceanodeAppConfig>();
    theme = std::make_unique<ofxOceanodeThemeManager>();
    nodeRegistry = make_shared<ofxOceanodeNodeRegistry>();
    typesRegistry = ofxOceanodeTypesRegistry::getInstance();
    scope = ofxOceanodeScope::getInstance();
    oceanodeTime = ofxOceanodeTime::getInstance();
#ifdef OFXOCEANODE_USE_OSC
    receiverPortChanged = oscReceiverPort.newListener([this](int &i){
        oscReceiver.setup(oscReceiverPort);
    });
#endif
    
    registerDefaultTypes();      // ofxOceanodeDefaultTypes.cpp
    registerDefaultNodes();      // ofxOceanodeDefaultNodes.cpp
    registerDefaultRouting();    // ofxOceanodeDefaultRouting.cpp
}

ofxOceanode::~ofxOceanode(){
    if(restoreCloseHandler) restoreCloseHandler();
    // Hosts that do not call exit() must still release the time singleton's
    // graph references before static logger destruction.
    oceanodeTime->shutdown(container);
}


void ofxOceanode::setup(){
    ofSetEscapeQuitsApp(false);
    container = make_shared<ofxOceanodeContainer>(nodeRegistry, typesRegistry);
    canvas.setContainer(container);
    canvas.setup();
    ofxOceanodeShared::setRootContainer(container.get());
    ofxOceanodeShared::setRootCanvas(&canvas);
    scope->setup();
    //controls = make_unique<ofxOceanodeControls>(container);
    controls = make_unique<ofxOceanodeControls>(container,&canvas, oscReceiverPort);
#if defined(TARGET_GLFW_WINDOW)
    if(auto window = std::dynamic_pointer_cast<ofAppGLFWWindow>(ofGetMainLoop()->getCurrentWindow())){
        auto* native = window->getGLFWWindow();
        const auto previous = glfwSetWindowCloseCallback(native, guardWindowClose);
        closeRequests[native] = [this](){ requestQuit(); };
        restoreCloseHandler = [weak = std::weak_ptr<ofAppGLFWWindow>(window), native, previous](){
            closeRequests.erase(native);
            if(auto alive = weak.lock()){
                if(alive->getGLFWWindow() == native) glfwSetWindowCloseCallback(native, previous);
            }
        };
    }
#endif
    help = make_unique<ofxOceanodeHelp>(container);
    nodePool = make_unique<ofxOceanodeNodePool>(container, &canvas);
    //        timelines.emplace_back("Phasor_1/Beats_Div");
    //        timelines.emplace_back("Oscillator_1/Pow");
    //        timelines.emplace_back("Indexer_1/NumWaves");
    //        timelines.emplace_back("Mapper_1/Min_Input");
    OceanodeTheme* oceanodeTheme = new OceanodeTheme();
    gui.setup(oceanodeTheme, false, ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_ViewportsEnable, false);
    windows->setup(container, *controls);
    windows->installImGuiHandlers();
    ofxOceanodeClipboard::install();
    theme->setup(canvas);
    layouts = std::make_unique<ofxOceanodeLayouts>(*windows);
    layouts->setup();
    presetLoadedListener = ofxOceanodeShared::getPresetHasLoadedEvent().newListener([this](){
        if(ofxOceanodeShared::getPresetLoadType() != ofxOceanodePresetLoadType_FullPreset){
            return; // Don't reload layout for clipboard paste / duplicate
        }
        layouts->onPresetLoaded();
        resetPresetCanvasViews(container.get(), &canvas);
        // Re-arm after applying the layout at the next frame boundary.
        presetCanvasCenterPending = true;
        if(ofxOceanodeShared::getCurrentPresetPath().empty()){
            canvas.resetForNewPreset();
            ofxOceanodeShared::setActiveCanvasUniqueID(canvas.getUniqueID());
            canvas.requestFocus();
        }
    });

    presetSavedListener = ofxOceanodeShared::getPresetWasSavedEvent().newListener([this](){
        layouts->onPresetSaved();
    });

    ofxOceanodeShared::readMacros();
    oceanodeTime->setup(container, controls->get<ofxOceanodeTimeController>());
    // Last: config.json also applies spaceTogglesPlay to the Time controller.
    appConfig->setup(canvas, *controls, *windows);
#ifdef TARGET_OSX
    // Retain the host window identity even when output windows become current.
    titleWindow = std::dynamic_pointer_cast<ofAppGLFWWindow>(ofGetMainLoop()->getCurrentWindow());
#endif
    readStartupArguments();
    // The Config menu's autorun preset, unless the command line names one.
    if(startupPreset.path.empty() && appConfig->getAutorunEnabled()){
        startupPreset.listed = appConfig->getAutorunPreset();
        // As the presets controller names the preset it loads from a bank.
        startupPreset.path = "./Presets/" + startupPreset.listed;
        startupPreset.delayMs = static_cast<uint64_t>(appConfig->getAutorunWaitSeconds() * 1000.0f);
        // Autorun's own show mode replaces the saved one, from the start.
        if(!startupPreset.show) windows->setShowMode(appConfig->getAutorunShowMode());
        std::cout << "[Oceanode] Autorun: will open preset '" << startupPreset.listed << "' "
                  << startupPreset.delayMs << " ms after startup, show mode "
                  << (windows->isShowMode() ? "on" : "off") << std::endl;
    }
    // Last: the splash tees the logger that the controls installed above.
    if(startupSplashEnabled){
        splash = std::make_unique<ofxOceanodeSplash>();
        splash->setup(*this);
    }
}

void ofxOceanode::holdStartupSplash(){
    if(splash) splash->hold();
}

void ofxOceanode::releaseStartupSplash(){
    if(splash) splash->release();
}

// Usage: <app> [path/to/preset] [delay=ms] [show]
//   path/to/preset  preset folder to open on startup: absolute, relative to the
//                   folder the app was launched from, or relative to the data folder.
//   delay=ms        milliseconds to wait, once the app has finished setting up,
//                   before opening it.
//   show            start in show mode, whatever the saved configuration says.
// Oceanode routes ofLog to its in-app console, so the outcome is also printed
// to the terminal the app was launched from.
void ofxOceanode::readStartupArguments(){
    const auto arguments = processArguments();
    for(size_t i = 0; i < arguments.size(); i++){
        const std::string& arg = arguments[i];
        if(arg.empty()) continue;
        if(arg[0] == '-'){
            // macOS / Xcode switches such as "-psn_0_1234" or "-NSDocumentRevisionsDebugMode YES".
            if(arg.rfind("-NS", 0) == 0 || arg.rfind("-Apple", 0) == 0) i++;
            continue;
        }
        if(arg == "show"){
            windows->setShowMode(true);
            startupPreset.show = true;
            std::cout << "[Oceanode] Starting in show mode" << std::endl;
            continue;
        }
        if(arg.rfind("delay=", 0) == 0){
            try{
                startupPreset.delayMs = std::stoull(arg.substr(6));
            }catch(const std::exception&){
                std::cerr << "[Oceanode] Ignoring '" << arg << "': delay must be a number of milliseconds" << std::endl;
            }
            continue;
        }
        if(!startupPreset.path.empty()){
            std::cerr << "[Oceanode] Ignoring extra argument '" << arg << "'" << std::endl;
            continue;
        }
        std::filesystem::path path(arg);
        std::error_code error;
        if(path.is_relative() && std::filesystem::is_directory(launchDirectory / path, error)){
            path = std::filesystem::weakly_canonical(launchDirectory / path, error);
            if(error) path = launchDirectory / arg;
        }
        startupPreset.path = path.string();
        while(startupPreset.path.size() > 1 && startupPreset.path.back() == '/') startupPreset.path.pop_back();
    }
    if(!startupPreset.path.empty()){
        std::cout << "[Oceanode] Will open preset '" << startupPreset.path << "' "
                  << startupPreset.delayMs << " ms after startup" << std::endl;
    }
}

void ofxOceanode::updateStartupPreset(){
    if(!startupPreset.path.empty()){
        // The first update comes after the host has registered its nodes.
        if(!startupPreset.timing){
            startupPreset.timing = true;
            startupPreset.firstUpdateMs = ofGetElapsedTimeMillis();
        }
        if(ofGetElapsedTimeMillis() - startupPreset.firstUpdateMs < startupPreset.delayMs) return;
        if(ofDirectory::doesDirectoryExist(startupPreset.path)){
            std::cout << "[Oceanode] Opening startup preset '" << startupPreset.path << "'" << std::endl;
            // The autorun preset loads from its bank, so the Presets menu shows it as loaded.
            if(startupPreset.listed.empty()) loadPreset(startupPreset.path);
            else controls->get<ofxOceanodePresetsController>()->loadPresetFolder(startupPreset.listed);
            startupPreset.requested = startupPreset.path;
            startupPreset.requestFrame = ofGetFrameNum();
        }else{
            ofLogError("ofxOceanode") << "Startup preset folder not found: '" << startupPreset.path << "'";
            std::cerr << "[Oceanode] Startup preset folder not found: '" << startupPreset.path << "'" << std::endl;
        }
        startupPreset.path.clear();
        return;
    }
    // The load is queued and runs on a later update: report how it ended.
    if(!startupPreset.requested.empty()){
        if(ofxOceanodeShared::getCurrentPresetPath() == startupPreset.requested && !ofxOceanodeShared::isPresetLoading()){
            std::cout << "[Oceanode] Startup preset loaded" << std::endl;
            startupPreset.requested.clear();
        }else if(ofGetFrameNum() - startupPreset.requestFrame > 120){
            ofLogError("ofxOceanode") << "Startup preset not loaded: '" << startupPreset.requested << "'";
            std::cerr << "[Oceanode] Startup preset NOT loaded: '" << startupPreset.requested << "'" << std::endl;
            startupPreset.requested.clear();
        }
    }
}

void ofxOceanode::updateDailyRestart(){
    const uint64_t countdownMs = 60000;
    const uint64_t clockCheckMs = 60000; // the clock is read once a minute: the restart needs no more precision
    const uint64_t nowMs = ofGetElapsedTimeMillis();
    bool due = false;
    if(dailyRestart.previousSeconds < 0 || nowMs - dailyRestart.lastCheckMs >= clockCheckMs){
        const int now = ofxOceanodeDailyRestart::secondsOfDay();
        const int previous = dailyRestart.previousSeconds;
        dailyRestart.previousSeconds = now;
        dailyRestart.lastCheckMs = nowMs;
        const int target = appConfig->getDailyRestartHour() * 3600 + appConfig->getDailyRestartMinute() * 60;
        due = appConfig->getDailyRestartEnabled() && previous >= 0
            && ofxOceanodeDailyRestart::reached(previous, now, target);
    }
    const bool test = appConfig->takeDailyRestartTest();
    if(!dailyRestart.counting && (due || test)){
        dailyRestart.counting = true;
        dailyRestart.focusPending = true;
        dailyRestart.deadlineMs = nowMs + countdownMs;
        std::cout << "[Oceanode] Daily restart: the computer restarts in " << countdownMs / 1000 << " s" << std::endl;
    }
    if(dailyRestart.counting && nowMs >= dailyRestart.deadlineMs){
        dailyRestart.counting = false;
        ofDirectory::createDirectory(ofToDataPath("config", true), true, true);
        if(ofxOceanodeDailyRestart::start(ofToDataPath("config/dailyRestart.log", true))){
            std::cout << "[Oceanode] Daily restart: quitting, the computer restarts" << std::endl;
            // No unsaved-changes dialog: nobody is there to answer it.
            ofExit();
        }else{
            ofLogError("ofxOceanode") << "Daily restart: could not start the restart of the computer";
        }
    }
}

void ofxOceanode::drawDailyRestartCountdown(){
    if(!dailyRestart.counting) return;
    const uint64_t now = ofGetElapsedTimeMillis();
    const int secondsLeft = dailyRestart.deadlineMs > now ? static_cast<int>((dailyRestart.deadlineMs - now + 999) / 1000) : 0;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if(dailyRestart.focusPending){
        ImGui::SetNextWindowFocus();
        dailyRestart.focusPending = false;
    }
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
        | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
    if(ImGui::Begin("Daily Restart", nullptr, flags)){
        ImGui::Text("The computer restarts in %d s.", secondsLeft);
        ImGui::TextDisabled("Oceanode quits without saving the open preset.");
        ImGui::Spacing();
        if(ImGui::Button("Cancel")){
            dailyRestart.counting = false;
            std::cout << "[Oceanode] Daily restart: cancelled" << std::endl;
        }
        ImGui::SameLine();
        if(ImGui::Button("Restart Now")) dailyRestart.deadlineMs = now;
    }
    ImGui::End();
}

void ofxOceanode::update(){
    container->getProfilingSession()->nextFrame();
    updateStartupPreset();
    updateDailyRestart();
    if(help) help->update();
    for(auto &item : configMenuItems)
        if(item.second.update) item.second.update();
    for(auto &item : utilityMenuItems)
        if(item.second.update) item.second.update();
#ifdef OFXOCEANODE_USE_OSC
    receiveOsc();
#endif
    oceanodeTime->update();
    container->update();
    controls->update();
#ifdef TARGET_OSX
    if(auto window = titleWindow.lock()){
        const std::string currentTitle = window->getSettings().title;
        if(!windowTitleCaptured){
            // Hosts may set their title after Oceanode's setup, before the first update.
            originalWindowTitle = currentTitle;
            windowTitleCaptured = true;
        }
        std::string title = originalWindowTitle;
        const std::string presetName = ofxOceanodeShared::getCurrentPresetName();
        if(!presetName.empty()){
            if(!title.empty()) title += " — ";
            title += presetName;
        }
        // Avoid asking macOS to redraw the title when its text has not changed.
        if(title != currentTitle) window->setWindowTitle(title);
    }
#endif
}

void ofxOceanode::draw(){
    // macOS can ask the window to repaint (ofAppGLFWWindow::refresh_cb) while
    // this frame is still rendering, for example when the window is tiled to a
    // screen corner. ImGui has no frame open by then and ofxImGui will not
    // start another, so the nested call must draw nothing.
    if(drawing) return;
    struct DrawScope {
        bool& flag;
        explicit DrawScope(bool& f) : flag(f) { flag = true; }
        ~DrawScope(){ flag = false; }
    } drawScope(drawing);

    theme->beforeFrame();
    layouts->beforeFrame();
    windows->beforeFrame(mainWindowIsFullscreen());
    if(presetCanvasCenterPending){
        resetPresetCanvasViews(container.get(), &canvas);
        presetCanvasCenterPending = false;
    }
    {
        ofxOceanodeDockTabSpacing tabSpacing;
        gui.begin();
    }
    // ImGui uses PopupBg for menus and modals; derive it from WindowBg each frame.
    ImGuiStyle& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_PopupBg] = style.Colors[ImGuiCol_WindowBg];
    windows->beginHostWindow();
    drawMenuBar();
    // NOTE: windows->endHostWindow() follows all popup OpenPopup/BeginPopupModal
    // calls below, so the DockSpace window is still the active window context
    // when the popups are registered.

    layouts->drawPopups();
    controls->drawPopups();
    oceanodePresetSave::CleanupReview::instance().draw();
    drawUnusedNodesWindow();
    help->draw();
    nodePool->draw();

    if(openQuickTips){
        ImGui::OpenPopup("Here are some tips:");
        openQuickTips = false;
    }
    showHelpPopUp();

    theme->drawPopups();

    // Connection errors are queued while presets load. Render them from the
    // persistent DockSpace window so OpenPopup and BeginPopupModal use the
    // same stable ImGui ID stack on every frame.
    ofxOceanodeContainer::drawPendingConnectionErrorDialog();
    ofxOceanodeMacroMixer::drawPendingBlockedNodeDialog();
    windows->endHostWindow();
    if(windows->isShowMode()){
        windows->drawShowModeWindow();
		container->draw();
    }else{
        scope->draw();
        container->draw();
        controls->draw();
        canvas.draw();
    }
    //        for(auto &t : timelines){
    //            t.draw();
    //        }
    
    theme->drawWindows();
    drawDailyRestartCountdown();

    for(auto &item : configMenuItems)
        if(item.second.draw) item.second.draw();
    for(auto &item : utilityMenuItems)
        if(item.second.draw) item.second.draw();

    windows->endFrame();
    gui.end();
    gui.draw();
    updateTopMostViewports();
    theme->afterRender();
}

// Windows asked to stay in front (ImGuiViewportFlags_TopMost: node windows, the
// timeline's piano roll and morph) are OS-level floating windows. They float only
// while the application is in front and no modal dialog is open; otherwise they
// drop to the normal level, behind the dialog or behind the app now in front.
// While a modal dialog is open its OS window is also kept in front of our
// other windows, floating or not.
void ofxOceanode::updateTopMostViewports(){
    if(!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)) return;
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();

    bool appInFront = false;
    for(ImGuiViewport* viewport : platform.Viewports){
        GLFWwindow* window = static_cast<GLFWwindow*>(viewport->PlatformHandle);
        if(window && glfwGetWindowAttrib(window, GLFW_FOCUSED)){ appInFront = true; break; }
    }
    // A modal popup and the viewport it is drawn in (null: none open).
    ImGuiWindow* modal = ImGui::GetTopMostAndVisiblePopupModal();
    ImGuiViewport* modalViewport = modal ? modal->Viewport : nullptr;
    // What a dropped window is put behind: the modal's window, else the main one.
    ImGuiViewport* reference = modalViewport ? modalViewport : ImGui::GetMainViewport();

    // A modal dialog blocks every other window, so its own OS window has to be
    // the one in front: a window of ours dragged out of the main one (a Custom
    // GUI panel, an undocked canvas) is an OS window of the normal level and
    // would otherwise cover the dialog while refusing every click, leaving no
    // way to answer it. Whenever another of our windows has the OS focus while
    // a modal is open, the modal's window takes it back. (A popup the modal
    // itself opened, in a window of its own, is left alone.)
    // It takes the front when it opens, when another window of ours appears
    // while it is open (a preset's panels come up a few frames after the
    // dialog its load raised), and whenever one of them has the OS focus.
    static ImGuiID frontedModal = 0;
    static int frontedWindowCount = 0;
    if(!modalViewport) frontedModal = 0;
    else if(appInFront){
        GLFWwindow* modalWindow = static_cast<GLFWwindow*>(modalViewport->PlatformHandle);
        int windowCount = 0;
        bool otherFocused = false, popupFocused = false;
        for(ImGuiViewport* viewport : platform.Viewports){
            GLFWwindow* window = static_cast<GLFWwindow*>(viewport->PlatformHandle);
            if(!window) continue;
            const ImGuiWindow* owner = static_cast<ImGuiViewportP*>(viewport)->Window;
            const bool popup = owner && (owner->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_ChildMenu));
            if(!popup) ++windowCount;
            if(window != modalWindow && glfwGetWindowAttrib(window, GLFW_FOCUSED)) (popup ? popupFocused : otherFocused) = true;
        }
        const bool changed = frontedModal != modal->ID || windowCount > frontedWindowCount;
        if(modalWindow && !popupFocused && (changed || otherFocused)) glfwFocusWindow(modalWindow);
        frontedModal = modal->ID;
        frontedWindowCount = windowCount;
    }

    for(ImGuiViewport* viewport : platform.Viewports){
        if(!(viewport->Flags & ImGuiViewportFlags_TopMost)) continue;
        ImGuiViewportP* viewportP = static_cast<ImGuiViewportP*>(viewport);
        if(viewportP->Window && (viewportP->Window->Flags & ImGuiWindowFlags_Tooltip)) continue;
        GLFWwindow* window = static_cast<GLFWwindow*>(viewport->PlatformHandle);
        if(!window) continue;
        const bool floatIt = appInFront && (!modalViewport || modalViewport == viewport);
        const bool floating = glfwGetWindowAttrib(window, GLFW_FLOATING) != 0;
        if(floatIt == floating) continue;
        glfwSetWindowAttrib(window, GLFW_FLOATING, floatIt ? GLFW_TRUE : GLFW_FALSE);
#if defined(TARGET_OSX)
        // Leaving the floating level keeps a window above the others of the normal
        // level: order it right behind the reference window instead.
        if(!floatIt && reference && reference != viewport && viewport->PlatformHandleRaw && reference->PlatformHandleRaw){
            id nsWindow = static_cast<id>(viewport->PlatformHandleRaw);
            id behind = static_cast<id>(reference->PlatformHandleRaw);
            const long number = ((long (*)(id, SEL))objc_msgSend)(behind, sel_registerName("windowNumber"));
            ((void (*)(id, SEL, long, long))objc_msgSend)(nsWindow, sel_registerName("orderWindow:relativeTo:"), -1 /* NSWindowBelow */, number);
        }
#endif
    }
}

void ofxOceanode::requestQuit(){
    if(auto presets = controls->get<ofxOceanodePresetsController>())
        presets->requestDestructiveAction([](){ ofExit(); });
}

void ofxOceanode::exit(){
    if(splash) splash->exit();
    layouts->saveDocking(ofxOceanodeShared::getCurrentPresetPath());
    oceanodeTime->shutdown(container);
    container->clearContainer();
}

void ofxOceanode::drawUnusedNodesWindow(){
    if(!showUnusedNodesWindow) return;
    ImGui::SetNextWindowSize(ImVec2(620, 480), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(520, 320), ImVec2(FLT_MAX, FLT_MAX));
    if(focusUnusedNodesWindow){
        ImGui::SetNextWindowFocus();
        focusUnusedNodesWindow = false;
    }
    if(ImGui::Begin("Remove unused nodes", &showUnusedNodesWindow, ImGuiWindowFlags_NoDocking)){
        auto target = unusedNodeContainer.lock();
        const bool targetChanged = target && target->getNodesRevision() != unusedNodePlan.revision;
        // Selecting from here never takes focus: this window stays the one the arrow
        // keys go to, and the canvas does not start nudging the nodes just selected.
        // Resolve by name only while the reviewed graph still owns the same nodes.
        // Never retain node pointers across frames: edits and preset loads can delete them.
        auto selectNode = [&](const string& name){
            if(!target || targetChanged) return false;
            const auto& nodes = target->getParameterGroupNodesMap();
            auto found = nodes.find(name);
            if(found == nodes.end() || !target->showNodeInCanvas(*found->second, {}, false)) return false;
            unusedNodesSelectedNode = name;
            unusedNodesSelectedGroup = -1;
            return true;
        };
        auto selectGroup = [&](int index){
            if(!target || targetChanged || index < 0 || index >= static_cast<int>(unusedNodePlan.groups.size())) return false;
            vector<ofxOceanodeNode*> members;
            const auto& nodes = target->getParameterGroupNodesMap();
            for(const auto& name : unusedNodePlan.groups[index].nodes){
                auto found = nodes.find(name);
                if(found != nodes.end()) members.push_back(found->second);
            }
            if(!target->showNodesInCanvas(members, false)) return false;
            unusedNodesSelectedGroup = index;
            unusedNodesSelectedNode.clear();
            return true;
        };
        auto drawNode = [&](const string& name){
            ImGui::BeginDisabled(!target || targetChanged);
            if(ImGui::Selectable(name.c_str(), unusedNodesSelectedNode == name)) selectNode(name);
            if(unusedNodesScrollToSelection && unusedNodesSelectedNode == name) ImGui::SetScrollHereY(0.5f);
            ImGui::EndDisabled();
        };
        // Recompute the plan, keeping groups the user unticked while they stay the same.
        auto refreshPlan = [&](){
            std::set<std::vector<string>> unticked;
            for(const auto& group : unusedNodePlan.groups)
                if(!group.selected) unticked.insert(group.nodes);
            unusedNodePlan = target->findUnusedNodes();
            for(auto& group : unusedNodePlan.groups)
                if(unticked.count(group.nodes) != 0) group.selected = false;
            unusedNodesSelectedNode.clear();
            unusedNodesSelectedGroup = -1;
        };
        size_t nodeCount = 0, groupCount = 0, connectionCount = 0;
        for(const auto& group : unusedNodePlan.groups){
            if(!group.selected) continue;
            nodeCount += group.nodes.size();
            connectionCount += group.connections;
            ++groupCount;
        }
        ImGui::Text("Canvas: %s", target ? target->getCanvasID().c_str() : "(closed)");
        ImGui::Text("Remove %zu nodes in %zu groups and %zu connections. Keep %zu nodes.",
                    nodeCount, groupCount, connectionCount, unusedNodePlan.kept.size());
        ImGui::TextWrapped("Sinks, bound parameters and everything feeding them are kept. "
                           "Undo (Cmd/Ctrl+Z) restores a removal.");
        ImGui::TextWrapped("Click a node to select it on its canvas, or a group to select all its nodes. "
                           "Up and Down move through the list, Left on a group goes to its first node, "
                           "Right goes back to the group, Space ticks or unticks the selected group. "
                           "Untick a group to keep it.");
        if(unusedNodePlan.groups.empty()) ImGui::TextUnformatted("No removable unused nodes found.");
        // The rows in the order they are drawn: a group header (node empty), a node
        // inside a group, or a kept node (group -1). Arrow keys walk this list.
        struct NavItem { int group; string node; };
        vector<NavItem> navItems;
        if(!unusedNodePlan.groups.empty() || !unusedNodePlan.kept.empty()){
            ImGui::BeginChild("Unused node summary", ImVec2(0, std::max(100.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f)), true);
            for(size_t i = 0; i < unusedNodePlan.groups.size(); ++i){
                auto& group = unusedNodePlan.groups[i];
                const int groupIndex = static_cast<int>(i);
                ImGui::PushID(groupIndex);
                ImGui::Checkbox(("##group" + ofToString(i)).c_str(), &group.selected);
                ImGui::SameLine();
                const string title = "Group " + ofToString(i + 1) + ": " + group.nodes.front()
                    + " (" + ofToString(group.nodes.size()) + " nodes, " + ofToString(group.connections) + " connections)";
                // Groups start closed. OpenOnArrow: only the arrow folds a group, a click on the label selects it.
                const ImGuiTreeNodeFlags headerFlags = ImGuiTreeNodeFlags_OpenOnArrow |
                    (unusedNodesSelectedGroup == groupIndex ? ImGuiTreeNodeFlags_Selected : 0);
                if(unusedNodesOpenGroup == groupIndex){
                    ImGui::SetNextItemOpen(true);
                    unusedNodesOpenGroup = -1;
                }
                const bool groupOpen = ImGui::TreeNodeEx(title.c_str(), headerFlags);
                navItems.push_back({groupIndex, ""});
                if(unusedNodesScrollToSelection && unusedNodesSelectedGroup == groupIndex) ImGui::SetScrollHereY(0.5f);
                // Clicking the header (not its arrow) selects the whole group on the canvas.
                if(ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) selectGroup(groupIndex);
                if(groupOpen){
                    for(const auto& name : group.nodes){
                        drawNode(name);
                        navItems.push_back({groupIndex, name});
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if(!unusedNodePlan.kept.empty()){
                ImGui::Separator();
                ImGui::TextUnformatted("Kept");
            }
            for(size_t i = 0; i < unusedNodePlan.kept.size(); ++i){
                const auto& kept = unusedNodePlan.kept[i];
                ImGui::PushID(static_cast<int>(i));
                const ImGuiTreeNodeFlags keptFlags = unusedNodesSelectedNode == kept.node ? ImGuiTreeNodeFlags_Selected : 0;
                const bool keptOpen = ImGui::TreeNodeEx(("Kept: " + kept.node).c_str(), keptFlags);
                navItems.push_back({-1, kept.node});
                if(unusedNodesScrollToSelection && unusedNodesSelectedNode == kept.node) ImGui::SetScrollHereY(0.5f);
                if(keptOpen){
                    drawNode(kept.node);
                    for(const auto& reason : kept.reasons) ImGui::TextWrapped("%s", reason.c_str());
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
        unusedNodesScrollToSelection = false;

        // Keyboard: only while this window has focus and nothing is being typed or dragged.
        const ImGuiIO& io = ImGui::GetIO();
        if(target && !targetChanged && !navItems.empty() &&
           ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           !io.KeyCtrl && !io.KeySuper && !io.KeyAlt && !io.KeyShift &&
           !io.WantTextInput && !ImGui::IsAnyItemActive()){
            const int groupCountNow = static_cast<int>(unusedNodePlan.groups.size());
            // The group a selected node belongs to, or -1 for a kept node.
            int selectedNodeGroup = -1;
            for(int g = 0; g < groupCountNow && !unusedNodesSelectedNode.empty(); ++g){
                const auto& names = unusedNodePlan.groups[g].nodes;
                if(std::find(names.begin(), names.end(), unusedNodesSelectedNode) != names.end()) selectedNodeGroup = g;
            }
            // Where the selection sits in this frame's list. A node inside a folded
            // group is not listed, so stand on its group header instead.
            int current = -1;
            for(int i = 0; i < static_cast<int>(navItems.size()) && current < 0; ++i){
                const auto& item = navItems[i];
                if(unusedNodesSelectedGroup >= 0 && item.group == unusedNodesSelectedGroup && item.node.empty()) current = i;
                else if(unusedNodesSelectedGroup < 0 && !unusedNodesSelectedNode.empty() && item.node == unusedNodesSelectedNode) current = i;
            }
            if(current < 0 && selectedNodeGroup >= 0){
                for(int i = 0; i < static_cast<int>(navItems.size()) && current < 0; ++i)
                    if(navItems[i].group == selectedNodeGroup && navItems[i].node.empty()) current = i;
            }
            const int step = int(ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) - int(ImGui::IsKeyPressed(ImGuiKey_UpArrow, true));
            bool moved = false;
            if(step != 0){
                const int next = current < 0 ? 0 : std::clamp(current + step, 0, static_cast<int>(navItems.size()) - 1);
                if(next != current){
                    const auto& item = navItems[next];
                    moved = item.node.empty() ? selectGroup(item.group) : selectNode(item.node);
                }
            }else if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)){
                // On a group header: open the group and go to its first node.
                if(unusedNodesSelectedGroup >= 0 && unusedNodesSelectedGroup < groupCountNow &&
                   !unusedNodePlan.groups[unusedNodesSelectedGroup].nodes.empty()){
                    const int groupIndex = unusedNodesSelectedGroup;
                    moved = selectNode(unusedNodePlan.groups[groupIndex].nodes.front());
                    if(moved) unusedNodesOpenGroup = groupIndex;
                }
            }else if(ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)){
                // On a node inside a group: back to the group.
                if(unusedNodesSelectedGroup < 0 && selectedNodeGroup >= 0) moved = selectGroup(selectedNodeGroup);
            }else if(ImGui::IsKeyPressed(ImGuiKey_Space, false)){
                // On a group header: tick or untick the group, like its checkbox.
                if(unusedNodesSelectedGroup >= 0 && unusedNodesSelectedGroup < groupCountNow){
                    auto& selectedGroup = unusedNodePlan.groups[unusedNodesSelectedGroup];
                    selectedGroup.selected = !selectedGroup.selected;
                }
            }
            if(moved) unusedNodesScrollToSelection = true;
        }

        if(unusedNodesPlanChanged) ImGui::TextWrapped("Usage changed. The summary has been refreshed; review it before removing.");
        if(!target) ImGui::TextWrapped("The reviewed canvas is closed. Reopen this window from Edit to review another canvas.");
        if(targetChanged) ImGui::TextWrapped("The canvas changed. Refresh the summary before removing.");
        ImGui::BeginDisabled(!target || targetChanged || nodeCount == 0);
        if(ImGui::Button("Remove", ImVec2(120, 0))){
            // Success or not, show the current state: the window stays open for the next review.
            unusedNodesPlanChanged = !target->removeUnusedNodes(unusedNodePlan);
            refreshPlan();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!target);
        if(ImGui::Button("Refresh", ImVec2(120, 0))){
            refreshPlan();
            unusedNodesPlanChanged = false;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::Button("Close", ImVec2(120, 0))) showUnusedNodesWindow = false;
    }
    ImGui::End();
}

// The host window's menu bar. Each owner draws its own menu or section.
void ofxOceanode::drawMenuBar(){
    if(showMetrics) ImGui::ShowMetricsWindow(&showMetrics);

    const ImRect menuBarRect = ImGui::GetCurrentWindow()->MenuBarRect();
    // Reserve the Global Menu's current width before laying out the labels.
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float height = menuBarRect.GetHeight();
    const float spacing = 4.0f;
    auto pushGlobalMenuStyle = [spacing](){
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 0));
    };
    pushGlobalMenuStyle();
    float digitWidth = 0.0f;
    for(char digit = '0'; digit <= '9'; ++digit)
        digitWidth = std::max(digitWidth, ImGui::CalcTextSize(&digit, &digit + 1).x);
    const float fps = ofGetFrameRate();
    char fpsText[32];
    std::snprintf(fpsText, sizeof(fpsText), "%d", static_cast<int>(fps));
    const float fpsWidth = std::max(3.0f * digitWidth, ImGui::CalcTextSize(fpsText).x);
    const float statusWidth = controls->menuBarStatusWidth();
    const float suffixWidth = controls->menuBarStatusSuffixWidth();
    const float rightGap = 8.0f;
    // Match the actual control widths and SameLine spacing so the FPS slot
    // stays close to the meters without changing the right edge alignment:
    // tap, BPM, position readout, play, stop.
    const float transportWidth = 72.0f + ofxOceanodeTransportWidgets::positionReadoutWidth + spacing
                               + 3.0f * (ImGui::GetFrameHeight() + 2.0f) + 6.0f;
    const float contentWidth = transportWidth + fpsWidth + spacing
                             + (statusWidth > 0 ? spacing + statusWidth : 0.0f)
                             + (suffixWidth > 0 ? spacing + suffixWidth : 0.0f);
    const float width = std::min(menuBarRect.GetWidth(), contentWidth + 4.0f + rightGap);
    ImGui::PopStyleVar(6);
    float menuTextY = menuBarRect.Min.y + (menuBarRect.GetHeight() - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 6.0f));
    if (ImGui::BeginMenuBar())
    {
        menuTextY = ImGui::GetCursorScreenPos().y + ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;
        std::vector<std::string> menuLabels = controls->menuControllerNames();
        for(const char* name : {"Edit", "Window", "Layouts", "Config", "Help"})
            menuLabels.emplace_back(name);
        const float available = std::max(0.0f, menuBarRect.Max.x - width - ImGui::GetCursorScreenPos().x - 4.0f);
        ImFont* menuFont = ofxOceanodeShared::getDefaultBoldFont();
        const float labelWidth = ofxOceanodeMenuLabel::widthLimit(menuLabels, available, menuFont,
                                                                ImGui::GetStyle().ItemSpacing.x * 1.5f);
        auto beginTopLevelMenu = [menuFont, labelWidth](const char* label){
            return ofxOceanodeMenuLabel::begin(label, menuFont, labelWidth);
        };
        controls->drawMenu("Presets", labelWidth);

        if(beginTopLevelMenu("Edit"))
        {
            const string activeCanvasId = ofxOceanodeShared::getActiveCanvasUniqueID().empty()
                ? canvas.getUniqueID() : ofxOceanodeShared::getActiveCanvasUniqueID();
            ofxOceanodeContainer* activeContainer = container->getContainerForCanvasID(activeCanvasId);
            shared_ptr<ofxOceanodeContainer> activeContainerOwner = container;
            ofxOceanodeCanvas* activeCanvas = nullptr;
            std::function<void(shared_ptr<ofxOceanodeContainer>, ofxOceanodeCanvas*)> findActiveCanvas =
            [&](shared_ptr<ofxOceanodeContainer> currentContainer, ofxOceanodeCanvas* currentCanvas){
                if(activeCanvas != nullptr || currentContainer == nullptr || currentCanvas == nullptr) return;
                if(currentCanvas->getUniqueID() == activeCanvasId){
                    activeCanvas = currentCanvas;
                    activeContainerOwner = currentContainer;
                    return;
                }
                for(auto* node : currentContainer->getAllModules()){
                    if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel())){
                        findActiveCanvas(macro->getContainer(), macro->getCanvas());
                    }
                }
            };
            findActiveCanvas(container, &canvas);
            if(activeContainer == nullptr) activeContainer = container.get();
            if(activeCanvas == nullptr) activeCanvas = &canvas;

            ofxOceanodeMenu::section("Selection");
            const bool hasSelection = activeContainer->getSelectedModules().size() > 1;
            if(ImGui::MenuItem("Portalize Selection", nullptr, false, hasSelection)){
                activeCanvas->requestPortalizeSelection();
            }
            if(ImGui::MenuItem("Auto Layout Selection", nullptr, false, hasSelection)){
                activeCanvas->requestAutoLayoutSelection();
            }
            ofxOceanodeMenu::section("Canvas");
            if(ImGui::MenuItem("Auto Layout Canvas", nullptr, false, activeContainer->getAllModules().size() > 1)){
                activeCanvas->requestAutoLayoutCanvas();
            }
            ofxOceanodeMenu::section("Cleanup");
            if(ImGui::MenuItem("Review leftover node files", nullptr, false,
                               !activeContainerOwner->getPresetStoragePath().empty())){
                oceanodePresetSave::CleanupReview::instance().request(activeContainerOwner);
            }
            if(ImGui::MenuItem("Remove unused nodes")){
                unusedNodeContainer = activeContainerOwner;
                unusedNodePlan = activeContainerOwner->findUnusedNodes();
                unusedNodesPlanChanged = false;
                showUnusedNodesWindow = true;
                focusUnusedNodesWindow = true;
                unusedNodesSelectedNode.clear();
                unusedNodesSelectedGroup = -1;
            }
            ofxOceanodeMenu::section("Variables");
            controls->drawVariablesMenus();
            ImGui::EndMenu();
        }

        controls->drawMenus("Presets", labelWidth);
		
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, viewport->WorkSize.y * 0.8f));
        if(beginTopLevelMenu("Window"))
        {
            nodePool->drawMenu();
            ImGui::Separator();
            windows->drawWindowMenu();
            ImGui::EndMenu();
        }

        if(beginTopLevelMenu("Layouts")){
            layouts->drawMenu();
            ImGui::EndMenu();
        }

		if(beginTopLevelMenu("Config"))
		{
            if(!configMenuItems.empty()) ofxOceanodeMenu::section("Extensions");
            for(auto &item : configMenuItems){
                const bool enabled = !item.second.enabled || item.second.enabled();
                if(ImGui::MenuItem(item.first.c_str(), nullptr, false, enabled) && item.second.selected)
                    item.second.selected();
            }
            appConfig->drawMenuSections();
            theme->drawMenuSection();
            appConfig->drawAutorunSection();

            appConfig->drawConfigButtons();

			ImGui::EndMenu();
		}

        if(beginTopLevelMenu("Help"))
        {
            ofxOceanodeMenu::section("Documentation");
            const std::string manual = userManualPath();
            if(ImGui::MenuItem("User Manual (PDF)", nullptr, false, !manual.empty())){
                openWithDefaultApp(manual);
            }
            if(ImGui::MenuItem("Quick tips", "CMD+H")){
                openQuickTips = true;
            }
            help->drawMenu();
            ImGui::Checkbox("Metrics", &showMetrics);
            if(ImGui::MenuItem("Reload Macros")){
                ofxOceanodeShared::updateMacrosStructure();
            }
            for(auto &item : utilityMenuItems){
                const bool enabled = !item.second.enabled || item.second.enabled();
                if(ImGui::MenuItem(item.first.c_str(), nullptr, false, enabled) && item.second.selected)
                    item.second.selected();
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }
    ImGui::PopStyleVar(2);

    // A separate window owns the whole area, including empty space between controls.
    // It remains above the menu bar for drawing and mouse hit testing.
    pushGlobalMenuStyle();
    ImGui::SetNextWindowPos(ImVec2(menuBarRect.Max.x - width, menuBarRect.Min.y));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_HorizontalScrollbar;
    if(ImGui::Begin("##OceanodeGlobalMenu", nullptr, flags)){
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        // Match the menu labels' text baseline while keeping the overlay and its
        // hit area confined to the menu bar.
        const float textOffset = std::max(0.0f, std::min(menuTextY - menuBarRect.Min.y,
            height - ImGui::GetTextLineHeight()));
        ImGui::SetCursorPosY(textOffset);

		// TRANSPORT: tap tempo, BPM, position readout, play/pause, stop (the shared global transport)
		if(auto transport = container->getTransport()) {
			const auto transportState = transport->getState();
			const bool externalClock = transport->hasExternalClock();
			const bool bpmLocked = externalClock || (container->getAutomationExtension() && container->getAutomationExtension()->isBpmAutomationEnabled());
			const char* bpmLockedTip = externalClock ? "Tempo from the external clock" : "Tempo from the tempo lane";
			const char* clockLockedTip = "Following an external clock";
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2,0));

			// Square icon buttons drawn like the timeline toolbar's.
			const float iconSize = ImGui::GetFrameHeight();
			enum { PlayIcon, PauseIcon, StopIcon, TapIcon };
			auto transportButton = [&](const char* id, int icon, bool on, bool enabled, const char* tooltip) {
				const ImVec2 pos = ImGui::GetCursorScreenPos();
				const ImVec2 size(iconSize + 2.0f, iconSize);
				const bool pressed = ImGui::InvisibleButton(id, size) && enabled;
				const bool hovered = ImGui::IsItemHovered() && enabled;
				const bool held = ImGui::IsItemActive() && enabled;
				auto* dl = ImGui::GetWindowDrawList();
				const ImU32 accent = IM_COL32(90, 205, 125, 255);
				const ImU32 bg = on ? accent : ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
				dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 3.0f);
				const ImU32 col = !enabled ? IM_COL32(120, 120, 120, 160) : on ? IM_COL32(15, 18, 24, 255) : IM_COL32(225, 228, 235, 255);
				const ImVec2 c(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);
				const float s = size.y * 0.52f;
				if(icon == PlayIcon) {
					dl->AddTriangleFilled(ImVec2(c.x - s * 0.35f, c.y - s * 0.45f), ImVec2(c.x - s * 0.35f, c.y + s * 0.45f),
					                      ImVec2(c.x + s * 0.45f, c.y), col);
				} else if(icon == PauseIcon) {
					dl->AddRectFilled(ImVec2(c.x - s * 0.38f, c.y - s * 0.42f), ImVec2(c.x - s * 0.1f, c.y + s * 0.42f), col, 1.0f);
					dl->AddRectFilled(ImVec2(c.x + s * 0.1f, c.y - s * 0.42f), ImVec2(c.x + s * 0.38f, c.y + s * 0.42f), col, 1.0f);
				} else if(icon == StopIcon) {
					dl->AddRectFilled(ImVec2(c.x - s * 0.36f, c.y - s * 0.36f), ImVec2(c.x + s * 0.36f, c.y + s * 0.36f), col, 1.5f);
				} else {
					ofxOceanodeTransportWidgets::drawTapIcon(dl, c, s, col);
				}
				if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
				return pressed;
			};

			// Tap tempo, as on the timeline toolbar.
			if(transportButton("##globalTap", TapIcon, false, !bpmLocked,
			                   bpmLocked ? bpmLockedTip : "Tap tempo: tap on the beat")){
				float tappedBpm = transportState.bpm;
				if(ofxOceanodeTransportWidgets::tapTempo(globalTapTimes, ofGetElapsedTimef(), tappedBpm))
					container->setBpm(tappedBpm);
			}

			ImGui::SameLine(0.0f, 2.0f);
			float globalBpm = transportState.bpm;
			ImGui::SetNextItemWidth(72);
			ImGui::BeginDisabled(bpmLocked);
			if(ImGui::DragFloat("##globalBpm", &globalBpm, 0.1f, 1.0f, 999.0f, "%.1f BPM") && !bpmLocked)
				container->setBpm(globalBpm);
			ImGui::EndDisabled();
			if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", bpmLocked ? bpmLockedTip : "Tempo (drag, or double-click to type)");

			// Position: the timeline toolbar's readout (bar . beat . sixteenth and
			// song time). Dragging it sideways moves the transport, as the beat
			// field it replaces did.
			ImGui::SameLine();
			ofxOceanodeTransportWidgets::positionReadout("##globalPosition", transportState.beatPosition,
			                                             transportState.beatsPerBar, transportState.seconds,
			                                             transportState.isPlaying, iconSize);
			const bool positionHovered = ImGui::IsItemHovered();
			const bool positionDragged = ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left);
			if(!externalClock) {
				if(positionHovered || positionDragged) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
				const float dragged = ImGui::GetIO().MouseDelta.x;
				if(positionDragged && dragged != 0.0f)
					transport->seekToBeat(std::max(0.0, transportState.beatPosition + dragged * 0.05));
			}
			if(positionHovered && !positionDragged)
				ImGui::SetTooltip("Bar . beat . sixteenth    song time\nBeat %.3f\n%s", std::max(0.0, transportState.beatPosition),
				                  externalClock ? clockLockedTip : "Drag to move the transport");

			ImGui::SameLine(0.0f, 2.0f);
			if(transportButton("##globalPlay", transportState.isPlaying ? PauseIcon : PlayIcon, transportState.isPlaying, !externalClock,
			                   externalClock ? clockLockedTip : transportState.isPlaying ? "Pause" : "Play"))
				transport->setIsPlaying(!transportState.isPlaying);
			ImGui::SameLine(0.0f, 2.0f);
			if(transportButton("##globalStop", StopIcon, false, !externalClock,
			                   externalClock ? clockLockedTip : "Stop (back to the start)"))
				transport->stop();

			ImGui::PopStyleVar();
		}

        if(statusWidth > 0.0f){
            ImGui::SameLine();
            controls->drawMenuBarStatus();
        }
        if(suffixWidth > 0.0f){
            ImGui::SameLine();
            controls->drawMenuBarStatusSuffix();
        }
        ImGui::SameLine();
        // Keep the readout against the right padding even when the estimated
        // width of the preceding controls leaves unused space in the overlay.
        const ImVec2 fpsCursor = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(std::max(fpsCursor.x, menuBarRect.Max.x - rightGap - fpsWidth), fpsCursor.y));
        const ImVec4 fpsColor = fps >= 60.0f ? OceanodeColors::FpsGood
                             : fps > 30.0f ? OceanodeColors::FpsWarning
                                           : OceanodeColors::FpsBad;
        const ImVec2 fpsSize(fpsWidth, ImGui::GetTextLineHeight());
        const ImVec2 fpsPos = ImGui::GetCursorScreenPos();
        ImGui::Dummy(fpsSize);
        ImGui::PushStyleColor(ImGuiCol_Text, fpsColor);
        ImGui::RenderTextClipped(fpsPos, ImVec2(fpsPos.x + fpsSize.x, fpsPos.y + fpsSize.y),
                                 fpsText, nullptr, nullptr, ImVec2(1.0f, 0.0f));
        ImGui::PopStyleColor();

    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(6);
}

// The PDF user manual (scripts/build_user_manual.py). A copy in the app's data
// folder wins, so a distributed app can ship it; otherwise the addon's docs/,
// found from where this file was compiled. Empty when there is neither.
std::string ofxOceanode::userManualPath(){
    const std::string name = "oceanode-user-manual.pdf";
    const std::string inData = ofToDataPath(name, true);
    if(ofFile::doesFileExist(inData, false)) return inData;
    std::filesystem::path source(__FILE__);
    // Makefile builds compile with paths relative to the project (bin/data/../..)
    if(source.is_relative()) source = std::filesystem::path(ofToDataPath("", true)) / ".." / ".." / source;
    std::error_code error;
    const auto inAddon = std::filesystem::weakly_canonical(source.parent_path().parent_path() / "docs" / name, error);
    return !error && std::filesystem::exists(inAddon, error) ? inAddon.string() : "";
}

// Opens a file with the system's default application for its type
// (ofLaunchBrowser only takes http and https URLs).
void ofxOceanode::openWithDefaultApp(const std::string& path){
#ifdef TARGET_WIN32
    ShellExecuteA(nullptr, "open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
#ifdef TARGET_OSX
    std::string command = "open ";
#else
    std::string command = "xdg-open ";
#endif
    command += "'";
    for(char c : path) command += c == '\'' ? std::string("'\\''") : std::string(1, c);
    command += "'";
    if(std::system(command.c_str()) != 0){
        ofLogError("ofxOceanode") << "Couldn't open " << path;
    }
#endif
}


void ofxOceanode::showHelpPopUp()
{
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize;
    bool p_open = true;
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if(ImGui::BeginPopupModal("Here are some tips:", &p_open, flags)){
        ImGui::Text("%s", " - Press RIGHT CLICK to open new node popup");
        ImGui::Spacing();
        ImGui::Text("%s", " - Drag empty to move canvas");
        ImGui::Spacing();
        ImGui::Text("%s", " - Hold SHIFT to multiselect");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press CMD and drag over canvas to select multiple nodes (SHIFT adds to current selection)");
        ImGui::Text("%s", "   * From Up to Down select all node");
        ImGui::Text("%s", "   * From Down to Up select region node");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press in empty space or drag a node to clear selection");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press BACKSPACE to delete selected nodes");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press CMD+C to copy selection");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press CMD+X to cut selection");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press CMD+V to paste selection on mouse position (SHIFT to also paste in connections)");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press CMD+D to duplicate selection on mouse position (SHIFT to also duplicate in connections)");
        ImGui::Spacing();
        ImGui::Text("%s", " - Press CMD+A to select are nodes");
        ImGui::EndPopup();
    }
}

#ifdef OFXOCEANODE_USE_OSC
void ofxOceanode::receiveOsc(){
    while(oscReceiver.hasWaitingMessages()){
        ofxOscMessage m;
        oscReceiver.getNextMessage(m);
        container->receiveOscMessage(m);
    }
}
#endif

void ofxOceanode::loadPreset(std::string presetPathRelativeToData){ //call preset via path
    controls->get<ofxOceanodePresetsController>()->requestLoadPreset(presetPathRelativeToData);
}

void ofxOceanode::loadPreset(std::string bank, std::string name){ //call preset via bank and name
    auto toSendPair = make_pair(bank, name);
    container->loadPresetEvent.notify(toSendPair);
}

void ofxOceanode::disableRenderAll(){
    ofxOceanodeShared::setConfigurationFlags(ofxOceanodeShared::getConfigurationFlags() | ofxOceanodeConfigurationFlags_DisableRenderAll);
}

void ofxOceanode::disableRenderHistograms(){
    ofxOceanodeShared::setConfigurationFlags(ofxOceanodeShared::getConfigurationFlags() | ofxOceanodeConfigurationFlags_DisableHistograms);
}
