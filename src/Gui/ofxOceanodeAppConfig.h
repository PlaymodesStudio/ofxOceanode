#pragma once
// getVerticalSync() is there (for addons built against older cores).
#define OFXOCEANODE_APP_CONFIG_HAS_VSYNC 1

#include <string>

class ofxOceanodeCanvas;
class ofxOceanodeControls;
class ofxOceanodeWindowManager;

// Owns config/config.json: rendering, editor and autorun preferences. Load
// applies only the keys present; Save writes every key from its live target.
class ofxOceanodeAppConfig {
public:
    void setup(ofxOceanodeCanvas& canvas, ofxOceanodeControls& controls, ofxOceanodeWindowManager& windows);
    void load();               // config/config.json -> targets, also called by setup()
    void save();               // targets -> config/config.json
    void drawMenuSections();   // Config menu sections "Rendering" and "Editor"
    void drawAutorunSection(); // Config menu section "Autorun"
    void drawConfigButtons();  // Config menu section "Configuration": Save Config / Load Config
    // The vertical sync the user chose (openFrameworks does not report it):
    // what an offline render that lifted it puts back.
    static bool getVerticalSync(){ return vsync; }
    // Autorun: the preset the app loads by itself, some seconds after it
    // starts. The preset is its folder below Presets, "<bank>/<number>--<name>",
    // empty for none. With it, show mode is set on or off, whatever showMode
    // says. Read once at startup, by ofxOceanode::setup().
    bool getAutorunEnabled() const { return autorunEnabled && !autorunPreset.empty(); }
    const std::string& getAutorunPreset() const { return autorunPreset; }
    float getAutorunWaitSeconds() const { return autorunWaitSeconds; }
    bool getAutorunShowMode() const { return autorunShowMode; }

private:
    bool autorunEnabled = false;
    std::string autorunPreset;
    float autorunWaitSeconds = 0.0f;
    bool autorunShowMode = false;
    ofxOceanodeCanvas* canvas = nullptr;
    ofxOceanodeControls* controls = nullptr;
    ofxOceanodeWindowManager* windows = nullptr;
    int desiredFPS = 60;
    static inline bool vsync = true; // openFrameworks' GLFW window enables vertical sync on setup
};
