//
//  ofxOceanodeNodeGui.h
//  example-basic
//
//  Created by Eduard Frigola Bagué on 22/02/2018.
//

#ifndef ofxOceanodeNodeGui_h
#define ofxOceanodeNodeGui_h

class ofxOceanodeContainer;
class ofxOceanodeNode;
class ofxOceanodeAbstractParameter;

#include "ofEvents.h"
#include "ofParameter.h"
#include "ofAppBaseWindow.h"
#include <algorithm>
#include <vector>

using namespace std;

class ofxOceanodeNodeGui{
public:
    ofxOceanodeNodeGui(ofxOceanodeContainer &container, ofxOceanodeNode &node);
    ~ofxOceanodeNodeGui();
    
    void update(ofEventArgs &e){};
    void draw(ofEventArgs &e){};
    
    bool constructGui(float nodeWidthText, float nodeWidthWidget, float zoomLevel = 1.0f);
    
    // Shared canvas/Node Pool decoration; returns the port bullet color.
    unsigned int drawFrame(glm::vec2 minimum, glm::vec2 maximum, float zoomLevel, bool selected);

    void setPosition(glm::vec2 position);
    void setSize(glm::vec2 size);
    
    ofParameterGroup &getParameters();
    glm::vec2 getPosition();
    ofRectangle getRectangle();
    
    void enable();
    void disable();
    
    ofColor getColor();
    
    bool getExpanded(){return expanded;};
    void setExpanded(bool e){expanded = e;};
    
    
    void setSelected(bool b){
        if(b == selected) return;
        selected = b;
        auto& guis = selectedGuis();
        if(b) guis.push_back(this);
        else guis.erase(std::remove(guis.begin(), guis.end(), this), guis.end());
    }
    // Selected node GUIs across every container, so the Inspector can tell
    // what is selected without walking the graph each frame.
    static std::vector<ofxOceanodeNodeGui*>& selectedGuis(){ static std::vector<ofxOceanodeNodeGui*> guis; return guis; }
    static int selectedCount(){ return static_cast<int>(selectedGuis().size()); }
    ofxOceanodeNode& getNode(){ return node; }
    // False when no mouse button, wheel, key or active item could have edited a
    // widget this frame. Edit tracking serialises every editable parameter
    // before and after its widget, which it then only has to do while input
    // is possible. Computed once per frame.
    static bool userInputPossibleThisFrame();
    bool getSelected(){return selected;};
    bool isHeaderControlHovered() const { return headerControlHovered; }
    
    void setVisibility(bool b){visible = b;};
    bool getVisibility(){return visible;};
    
    glm::vec2 getSourceConnectionPositionFromParameter(ofxOceanodeAbstractParameter& parameter);
    glm::vec2 getSinkConnectionPositionFromParameter(ofxOceanodeAbstractParameter& parameter);
    // False until the node has been drawn once with its current parameters
    // (a node made during this frame): its pin positions are not known yet.
    bool hasConnectionPositions(){ return outputPositions.size() == (size_t)getParameters().size(); }
    // False until the node has been drawn with its current parameter list
    bool hasConnectionPosition(ofxOceanodeAbstractParameter& parameter);
    // True when the row sits inside a folded separator group (as of the
    // last detailed draw). Its pins sit on the group's header row.
    bool isParameterFolded(ofxOceanodeAbstractParameter& parameter);
    
#ifdef OFXOCEANODE_USE_MIDI
    void setIsListeningMidi(bool b){isListeningMidi = b;};
#endif
    
private:
    void renderParameterPopup(ofxOceanodeAbstractParameter& parameter);
    
    ofEventListeners keyAndMouseListeners;
    
    ofxOceanodeContainer& container;
    
    ofxOceanodeNode& node;
    
    vector<glm::vec2> inputPositions;
    vector<glm::vec2> outputPositions;
    vector<char> foldedRows;

    ofRectangle guiRect;
    
    bool guiToBeDestroyed;
    bool lastExpandedState;
    bool isGuiCreated;
    
    bool expanded;
    bool selected = false;
    bool headerControlHovered = false;
    bool visible;
    
    bool valueHasBeenReseted = false;
    
    float cachedContentHeight = 0.0f;  // Last measured full-zoom content height
    
#ifdef OFXOCEANODE_USE_MIDI
    bool isListeningMidi;
#endif
};

#endif /* ofxOceanodeNodeGui_h */
