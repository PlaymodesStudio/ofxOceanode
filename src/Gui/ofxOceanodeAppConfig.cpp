#include "ofxOceanodeAppConfig.h"
#include "ofxOceanodeWindowManager.h"
#include "ofxOceanodeCanvas.h"
#include "ofxOceanodeControls.h"
#include "ofxOceanodeTimeController.h"
#include "ofxOceanodePresetsController.h"
#include "ofxOceanodeShared.h"
#include "ofxOceanodeMenu.h"
#include "ofxOceanodeDailyRestart.h"
#include "ofMain.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
const char* configFile = "config/config.json";
}

void ofxOceanodeAppConfig::setup(ofxOceanodeCanvas& canvasRef, ofxOceanodeControls& controlsRef, ofxOceanodeWindowManager& windowManager){
    canvas = &canvasRef;
    controls = &controlsRef;
    windows = &windowManager;
    load();
}

void ofxOceanodeAppConfig::save(){
    ofJson config;
    config["version"] = 2;
    config["desiredFPS"] = desiredFPS;
    config["vsync"] = vsync;
    config["configurationFlags"] = ofxOceanodeShared::getConfigurationFlags();
    config["showMode"] = windows->isShowMode();
    config["colorTexturePrecision"] = ofxOceanodeShared::getColorTexturePrecision();
    config["nodeTextWidth"] = canvas->getNodeWidthText();
    config["nodeWidgetWidth"] = canvas->getNodeWidthWidget();
    config["gridDivisions"] = canvas->getGridDivisions();
    config["snapToGrid"] = canvas->getSnapToGrid();
    config["autoInspectorShowHide"] = ofxOceanodeShared::getAutoInspectorShowHide();
    config["selectionCentersCanvas"] = ofxOceanodeShared::getSelectionCentersCanvas();
    config["connectionWidth"] = ofxOceanodeShared::getConnectionWidth();
    auto timeController = controls->get<ofxOceanodeTimeController>();
    config["spaceTogglesPlay"] = timeController && timeController->getSpaceTogglesPlay();
    config["autorunEnabled"] = getAutorunEnabled();
    config["autorunPreset"] = autorunPreset;
    config["autorunWaitSeconds"] = autorunWaitSeconds;
    config["autorunShowMode"] = autorunShowMode;
    config["dailyRestartEnabled"] = dailyRestartEnabled;
    config["dailyRestartHour"] = dailyRestartHour;
    config["dailyRestartMinute"] = dailyRestartMinute;

    ofDirectory::createDirectory(ofToDataPath("config", true), true, true);
    if(!ofSavePrettyJson(ofToDataPath(configFile, true), config))
        ofLogError("ofxOceanodeAppConfig") << "Could not save " << configFile;
}

void ofxOceanodeAppConfig::load(){
    const auto path = ofToDataPath(configFile, true);
    if(!ofFile(path).exists()) return; // Every target keeps its own default.
    const ofJson config = ofLoadJson(path);
    if(!config.is_object() || config.value("version", 0) != 2){
        ofLogError("ofxOceanodeAppConfig") << "Ignoring " << path << ": unsupported version. Run scripts/migrate_gui_files.py.";
        return;
    }
    if(config.contains("desiredFPS")){
        desiredFPS = config["desiredFPS"].get<int>();
        ofSetFrameRate(desiredFPS);
    }
    if(config.contains("vsync")){
        vsync = config["vsync"].get<bool>();
        ofSetVerticalSync(vsync);
    }
    if(config.contains("configurationFlags"))
        ofxOceanodeShared::setConfigurationFlags(config["configurationFlags"].get<ofxOceanodeConfigurationFlags>());
    if(config.contains("colorTexturePrecision"))
        ofxOceanodeShared::setColorTexturePrecision(config["colorTexturePrecision"].get<int>());
    if(config.contains("showMode")) windows->setShowMode(config["showMode"].get<bool>());
    if(config.contains("nodeTextWidth")) canvas->setNodeWidthText(config["nodeTextWidth"].get<int>());
    if(config.contains("nodeWidgetWidth")) canvas->setNodeWidthWidget(config["nodeWidgetWidth"].get<int>());
    if(config.contains("snapToGrid")){
        const bool snap = config["snapToGrid"].get<bool>();
        canvas->setSnapToGrid(snap);
        ofxOceanodeShared::setSnapToGrid(snap);
    }
    if(config.contains("gridDivisions")){
        const int divisions = config["gridDivisions"].get<int>();
        canvas->setGridDivisions(divisions);
        canvas->updateGridSize();
        ofxOceanodeShared::setSnapGridDiv(divisions);
    }
    if(config.contains("autoInspectorShowHide"))
        ofxOceanodeShared::setAutoInspectorShowHide(config["autoInspectorShowHide"].get<bool>());
    if(config.contains("selectionCentersCanvas"))
        ofxOceanodeShared::setSelectionCentersCanvas(config["selectionCentersCanvas"].get<bool>());
    if(config.contains("connectionWidth"))
        ofxOceanodeShared::setConnectionWidth(config["connectionWidth"].get<float>());
    if(config.contains("spaceTogglesPlay")){
        if(auto timeController = controls->get<ofxOceanodeTimeController>())
            timeController->setSpaceTogglesPlay(config["spaceTogglesPlay"].get<bool>());
    }
    if(config.contains("autorunEnabled")) autorunEnabled = config["autorunEnabled"].get<bool>();
    if(config.contains("autorunPreset")) autorunPreset = config["autorunPreset"].get<std::string>();
    if(config.contains("autorunWaitSeconds"))
        autorunWaitSeconds = std::max(0.0f, config["autorunWaitSeconds"].get<float>());
    if(config.contains("autorunShowMode")) autorunShowMode = config["autorunShowMode"].get<bool>();
    if(config.contains("dailyRestartEnabled")) dailyRestartEnabled = config["dailyRestartEnabled"].get<bool>();
    if(config.contains("dailyRestartHour"))
        dailyRestartHour = std::clamp(config["dailyRestartHour"].get<int>(), 0, 23);
    if(config.contains("dailyRestartMinute"))
        dailyRestartMinute = std::clamp(config["dailyRestartMinute"].get<int>(), 0, 59);
}

void ofxOceanodeAppConfig::drawMenuSections(){
    ofxOceanodeMenu::section("Rendering");
    // Show actual running FPS (read-only) with color feedback
    int currentFPS = (int)ofGetFrameRate();
    
    // Calculate percentage difference from desired FPS
    float fpsDiff = abs(currentFPS - desiredFPS) / (float)desiredFPS * 100.0f;
    
    // Set colors based on difference
    ImVec4 sliderColor;
    if(fpsDiff <= 5.0f) {
        sliderColor = ImVec4(0.0f, 1.0f, 0.0f, 1.0f); // Green
    } else if(fpsDiff <= 15.0f) {
        sliderColor = ImVec4(1.0f, 0.6f, 0.0f, 1.0f); // Orange
    } else {
        sliderColor = ImVec4(1.0f, 0.0f, 0.0f, 1.0f); // Red
    }
    
    // Push the color styles for the slider
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, sliderColor);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(sliderColor.x*0.3f, sliderColor.y*0.3f, sliderColor.z*0.3f, 1.0f));
    
    // Draw the disabled FPS slider
    ImGui::BeginDisabled();
    ImGui::SliderInt("FPS", &currentFPS, 0, 240);
    ImGui::EndDisabled();
    
    // Pop the color styles
    ImGui::PopStyleColor(2);
    
    // Editable Desired FPS slider
    if(ImGui::SliderInt("Desired FPS", &desiredFPS, 1, 240)){
        ofSetFrameRate(desiredFPS);
    }
    
    if(ImGui::Checkbox("V Sync", &vsync)) ofSetVerticalSync(vsync);
    ofxOceanodeConfigurationFlags configurationFlags = ofxOceanodeShared::getConfigurationFlags();
    ImGui::CheckboxFlags("Disable Full Render", &configurationFlags, ofxOceanodeConfigurationFlags_DisableRenderAll);
    ImGui::CheckboxFlags("Disable Histograms", &configurationFlags, ofxOceanodeConfigurationFlags_DisableHistograms);
    ImGui::Checkbox("Show Mode", &windows->showModeRef());
    const int precision = ofxOceanodeShared::getColorTexturePrecision();
    int texturePrecision = precision == 16 ? 1 : precision == 8 ? 2 : 0;
    if(ImGui::Combo("Color texture precision", &texturePrecision, "RGBA32F\0RGBA16F\0RGBA8\0")){
        ofxOceanodeShared::setColorTexturePrecision(texturePrecision == 1 ? 16 : texturePrecision == 2 ? 8 : 32);
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Shared by compatible color nodes. Applied on their next render; history is reset.\nOscillators and numerical/index textures keep their precision.\n16F reduces precision; 8-bit clamps to [0,1]. Save Config to keep this choice.");
    
    ofxOceanodeMenu::section("Editor");
    ImGui::CheckboxFlags("Color Connections?", &configurationFlags, ofxOceanodeConfigurationFlags_ColorConnections);
    ImGui::CheckboxFlags("Dashed / Dotted lines", &configurationFlags, ofxOceanodeConfigurationFlags_DashedDottedLines);
    ofxOceanodeShared::setConfigurationFlags(configurationFlags);
    float connectionWidth = ofxOceanodeShared::getConnectionWidth();
    if(ImGui::SliderFloat("Connection Width", &connectionWidth, 1.0f, 8.0f, "%.1f")){
        ofxOceanodeShared::setConnectionWidth(connectionWidth);
    }
    bool autoInspector = ofxOceanodeShared::getAutoInspectorShowHide();
    if(ImGui::Checkbox("Inspector auto show/hide", &autoInspector)){
        ofxOceanodeShared::setAutoInspectorShowHide(autoInspector);
    }
    bool selectionCentersCanvas = ofxOceanodeShared::getSelectionCentersCanvas();
    if(ImGui::Checkbox("Selection centers canvas", &selectionCentersCanvas)){
        ofxOceanodeShared::setSelectionCentersCanvas(selectionCentersCanvas);
    }
    bool snap = canvas->getSnapToGrid();
    if(ImGui::Checkbox("Snap To Grid",&snap))
    {
        canvas->setSnapToGrid(snap);
        ofxOceanodeShared::setSnapToGrid(snap);
    }
    
    // Canvas zoom control
    float zoomLevel = canvas->getZoomLevel() * 100.0f;
    if(ImGui::SliderFloat("Canvas Zoom", &zoomLevel, 25.0f, 400.0f, "%.0f%%")) {
        canvas->setZoomLevel(zoomLevel / 100.0f);
    }
    ImGui::SameLine();
    if(ImGui::Button("Reset##zoom")) {
        canvas->setZoomLevel(1.0f);
    }
    
    int tw = canvas->getNodeWidthText();
    int ww = canvas->getNodeWidthWidget();
    int gd = canvas->getGridDivisions();
    
    if(ImGui::SliderInt("Node Text Width", &tw, 32, 128)) canvas->updateGridSize();
    if(ImGui::SliderInt("Node Widget Width", &ww, 64, 256)) canvas->updateGridSize();
    if(ImGui::SliderInt("Grid Divs",&gd,0,16))
    {
        canvas->setGridDivisions(gd);
        canvas->updateGridSize();
        ofxOceanodeShared::setSnapGridDiv(gd);
    }
    canvas->setNodeWidthText(tw);
    canvas->setNodeWidthWidget(ww);
}

void ofxOceanodeAppConfig::drawAutorunSection(){
    ofxOceanodeMenu::section("Autorun");
    const bool hasPreset = !autorunPreset.empty();
    if(!hasPreset) autorunEnabled = false;
    ImGui::BeginDisabled(!hasPreset);
    ImGui::Checkbox("Enable Autorun", &autorunEnabled);
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Loads the preset below by itself each time the app starts.\nA preset named on the command line is loaded instead. Save Config to keep this choice.");
    ImGui::Checkbox("Run in Show Mode", &autorunShowMode);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("With autorun enabled, the app starts with Show Mode on or off as set here,\nwhatever the Show Mode option above was saved as.");
    ImGui::TextDisabled("Preset: %s", hasPreset ? autorunPreset.c_str() : "None");
    if(ImGui::InputFloat("Wait before loading (s)", &autorunWaitSeconds, 0.0f, 0.0f, "%.1f"))
        autorunWaitSeconds = std::max(0.0f, autorunWaitSeconds);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds between the app starting and the preset loading.");
    if(ImGui::MenuItem("Select Preset...")){
        if(auto presets = controls->get<ofxOceanodePresetsController>())
            presets->pickPreset(autorunPreset, [this](const std::string& preset){ autorunPreset = preset; });
    }

    ImGui::Separator();
    const bool restartTicked = ImGui::Checkbox("Daily Restart", &dailyRestartEnabled);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Restarts the computer every day at the time below, after a 60 second countdown\nthat can be cancelled. Oceanode quits without saving the open preset.\nAdd the app to the Login Items to have it running again. Save Config to keep this choice.");
    // Asking sudo starts a process: only when the menu opens or the box is ticked.
    if(dailyRestartEnabled && (ImGui::IsWindowAppearing() || restartTicked || !canForceRestartKnown)){
        canForceRestart = ofxOceanodeDailyRestart::forcedRestartAvailable();
        canForceRestartKnown = true;
    }
    const auto timeCombo = [](const char* label, int& value, int count){
        char text[8];
        snprintf(text, sizeof(text), "%02d", value);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        if(ImGui::BeginCombo(label, text)){
            for(int i = 0; i < count; i++){
                snprintf(text, sizeof(text), "%02d", i);
                if(ImGui::Selectable(text, i == value)) value = i;
                if(i == value) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    };
    timeCombo("##dailyRestartHour", dailyRestartHour, 24);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(":");
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    timeCombo("##dailyRestartMinute", dailyRestartMinute, 60);
    ImGui::SameLine();
    ImGui::TextUnformatted("Restart time (h : min)");
    if(dailyRestartEnabled && !canForceRestart){
        ImGui::TextDisabled("Other apps can block this restart.");
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("This computer does not let Oceanode force a restart, so an app with unsaved\nwork can cancel it. docs/daily-restart.md has the one line that allows it.");
    }
    if(ImGui::MenuItem("Test Restart Now...")) dailyRestartTest = true;
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Starts the same 60 second countdown now, to try the restart on this computer.");
}

void ofxOceanodeAppConfig::drawConfigButtons(){
    ofxOceanodeMenu::section("Configuration");
    if(ImGui::Button("Save Config")){
        save();
    }
    ImGui::SameLine();
    if(ImGui::Button("Load Config")){
        load();
    }
}
