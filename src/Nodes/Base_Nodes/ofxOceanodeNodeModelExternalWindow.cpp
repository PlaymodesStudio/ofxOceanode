//
//  ofxOceanodeNodeModelExternalWindow.cpp
//  example-basic
//
//  Created by Eduard Frigola Bagué on 23/03/2018.
//

#include "ofxOceanodeNodeModelExternalWindow.h"

namespace {
// Creating, resizing or toggling fullscreen on the external window makes its
// GL context current (ofAppGLFWWindow::setup, and the GLFW resize callbacks
// that fire synchronously from setWindowShape on macOS). FBOs and VAOs are not
// shared between contexts, so anything the rest of the frame allocates after
// that (a preset load, nodes drawn later in the same frame) would live in the
// external context and render black in the main one. Restore whatever window
// was current when the scope ends.
struct ScopedCurrentWindow {
    std::shared_ptr<ofAppBaseWindow> previous;
    ScopedCurrentWindow() : previous(ofGetCurrentWindow()) {}
    ~ScopedCurrentWindow(){
        if(previous == nullptr) return;
        auto mainLoop = ofGetMainLoop();
        if(mainLoop) mainLoop->setCurrentWindow(previous);
        previous->makeCurrent();
    }
};

std::vector<ofxOceanodeNodeModelExternalWindow*>& windowNodes(){
    static std::vector<ofxOceanodeNodeModelExternalWindow*> nodes;
    return nodes;
}
}

std::vector<std::shared_ptr<ofAppBaseWindow>> ofxOceanodeNodeModelExternalWindow::getOpenWindows(){
    std::vector<std::shared_ptr<ofAppBaseWindow>> open;
    for(auto* node : windowNodes()) if(node->externalWindow) open.push_back(node->externalWindow);
    return open;
}

ofxOceanodeNodeModelExternalWindow::ofxOceanodeNodeModelExternalWindow(string name)  : ofxOceanodeNodeModel(name){
	addParameter(showWindow.set("Show.Win", false), ofxOceanodeParameterFlags_DisableInConnection | ofxOceanodeParameterFlags_DisableOutConnection);
    addParameter(fullscreenWindow.set("Fullscr.", false), ofxOceanodeParameterFlags_DisableInConnection | ofxOceanodeParameterFlags_DisableOutConnection | ofxOceanodeParameterFlags_DisableSavePreset);
    windowListenerEvents.push(showWindow.newListener(this, &ofxOceanodeNodeModelExternalWindow::showExternalWindow));
    windowListenerEvents.push(fullscreenWindow.newListener([this](bool &b){
        if(externalWindow != nullptr){
            ScopedCurrentWindow keepCurrent;
            externalWindow->setFullscreen(b);
        }
    }));
    externalWindowRect.setPosition(-1, -1);
    externalWindow = nullptr;
    externalWindowMode = OF_WINDOW;
    saveStateOnPreset = true;
    windowNodes().push_back(this);
}

ofxOceanodeNodeModelExternalWindow::~ofxOceanodeNodeModelExternalWindow(){
    auto& nodes = windowNodes();
    nodes.erase(std::remove(nodes.begin(), nodes.end(), this), nodes.end());
    if(externalWindow != nullptr){
        externalWindow->setWindowShouldClose();
    }
}

void ofxOceanodeNodeModelExternalWindow::setExternalWindowPosition(int px, int py)
{
    if(externalWindow != nullptr){
        ScopedCurrentWindow keepCurrent;
        externalWindow->setWindowPosition(px,py);
    }
    else externalWindowRect.setPosition(px, py);
}

void ofxOceanodeNodeModelExternalWindow::setExternalWindowShape(int w, int h)
{
    if(externalWindow != nullptr){
        ScopedCurrentWindow keepCurrent;
        externalWindow->setWindowShape(w,h);
    }
    else externalWindowRect.setSize(w, h);
}
void ofxOceanodeNodeModelExternalWindow::setExternalWindowFullScreen(bool b)
{
    if(externalWindow != nullptr){
        ScopedCurrentWindow keepCurrent;
        externalWindow->setFullscreen(b);
    }
}

void ofxOceanodeNodeModelExternalWindow::toggleFullscreen()
{
    if(externalWindow != nullptr){
        ScopedCurrentWindow keepCurrent;
        externalWindow->toggleFullscreen();
    }
}




void ofxOceanodeNodeModelExternalWindow::showExternalWindow(bool &b){
    if(b && externalWindow == nullptr){
        // ofCreateWindow leaves the new context current; setVerticalSync and
        // setupForExternalWindow below need it, the caller's frame does not.
        ScopedCurrentWindow keepCurrent;
        ofGLFWWindowSettings prevSettings;
        if(externalWindowRect.getPosition() == glm::vec3(-1, -1, 0)){
            prevSettings.setSize(1024, 1024);
            prevSettings.setPosition(ofVec2f(ofGetScreenWidth()-1024, ofGetScreenHeight()-1024));
        }
        else{
            prevSettings.setSize(externalWindowRect.width, externalWindowRect.height);
            prevSettings.setPosition(externalWindowRect.position);
        }
        prevSettings.windowMode = fullscreenWindow ? OF_FULLSCREEN : OF_WINDOW;
        prevSettings.resizable = true;
        prevSettings.shareContextWith = ofGetCurrentWindow();
        prevSettings.setGLVersion(ofGetGLRenderer()->getGLVersionMajor(), ofGetGLRenderer()->getGLVersionMinor());
        prevSettings.monitor = 1;
        externalWindow = ofCreateWindow(prevSettings);
        externalWindow->setWindowTitle(nodeName() + " " + ofToString(getNumIdentifier()));
        externalWindow->setVerticalSync(true);
        windowListenerEvents.push(externalWindow->events().draw.newListener(this, &ofxOceanodeNodeModelExternalWindow::drawInExternalWindow));
        windowListenerEvents.push(externalWindow->events().update.newListener(this, &ofxOceanodeNodeModelExternalWindow::updateForExternalWindow));
        const std::weak_ptr<ofAppBaseWindow> openedWindow = externalWindow;
        windowListenerEvents.push(externalWindow->events().exit.newListener([this, openedWindow](ofEventArgs& e){
            // A hidden window can finish closing after another has opened.
            if(auto closingWindow = openedWindow.lock())
                if(externalWindow == closingWindow) closeExternalWindow(e);
        }));
        windowListenerEvents.push(externalWindow->events().keyPressed.newListener(this, &ofxOceanodeNodeModelExternalWindow::keyPressed));
        windowListenerEvents.push(externalWindow->events().keyReleased.newListener(this, &ofxOceanodeNodeModelExternalWindow::keyReleased));
        windowListenerEvents.push(externalWindow->events().mouseMoved.newListener(this, &ofxOceanodeNodeModelExternalWindow::mouseMoved));
        windowListenerEvents.push(externalWindow->events().mousePressed.newListener(this, &ofxOceanodeNodeModelExternalWindow::mousePressed));
        windowListenerEvents.push(externalWindow->events().mouseReleased.newListener(this, &ofxOceanodeNodeModelExternalWindow::mouseReleased));
        windowListenerEvents.push(externalWindow->events().mouseDragged.newListener(this, &ofxOceanodeNodeModelExternalWindow::mouseDragged));
        windowListenerEvents.push(externalWindow->events().mouseScrolled.newListener(this, &ofxOceanodeNodeModelExternalWindow::mouseScrolled));
        windowListenerEvents.push(externalWindow->events().mouseEntered.newListener(this, &ofxOceanodeNodeModelExternalWindow::mouseEntered));
        windowListenerEvents.push(externalWindow->events().mouseExited.newListener(this, &ofxOceanodeNodeModelExternalWindow::mouseExited));
        windowListenerEvents.push(externalWindow->events().windowResized.newListener(this, &ofxOceanodeNodeModelExternalWindow::windowResizedOwnEvent));
        windowListenerEvents.push(externalWindow->events().fileDragEvent.newListener(this, &ofxOceanodeNodeModelExternalWindow::dragEvent));
        setupForExternalWindow();
    }
    else if(!b && externalWindow != nullptr){
        externalWindowRect.setPosition(glm::vec3(externalWindow->getWindowPosition(), 0));
        externalWindowRect.setSize(externalWindow->getWidth(), externalWindow->getHeight());
        externalWindow->setWindowShouldClose();
        externalWindow = nullptr;
    }
}

void ofxOceanodeNodeModelExternalWindow::windowResizedOwnEvent(ofResizeEventArgs &a){
    externalWindowRect.setPosition(glm::vec3(externalWindow->getWindowPosition(), 0));
    externalWindowRect.setSize(externalWindow->getWidth(), externalWindow->getHeight());
    windowResized(a);
}

void ofxOceanodeNodeModelExternalWindow::closeExternalWindow(ofEventArgs &e){
    if(!externalWindow) return;
    externalWindowRect.setPosition(glm::vec3(externalWindow->getWindowPosition(), 0));
    externalWindowRect.setSize(externalWindow->getWidth(), externalWindow->getHeight());
    showWindow = false;
}

void ofxOceanodeNodeModelExternalWindow::presetSave(ofJson &json){
    if(saveStateOnPreset){
        json["ExtWindowRect"] = {externalWindowRect.x, externalWindowRect.y, externalWindowRect.width, externalWindowRect.height};
        json["ExtWindowMode"] = fullscreenWindow ? OF_FULLSCREEN : OF_WINDOW;
    }
}

void ofxOceanodeNodeModelExternalWindow::presetRecallBeforeSettingParameters(ofJson &json){
    // Wrapped OF booleans may serialize as "0"/"1" strings. The normal
    // parameter loader handles conversion; only absence means legacy default.
    hasSavedWindowVisibility = json.contains(showWindow.getEscapedName());
    if(saveStateOnPreset){
        if(json.count("ExtWindowRect") == 1){
            auto infoVec = json["ExtWindowRect"];
            externalWindowRect = ofRectangle(infoVec[0], infoVec[1], infoVec[2], infoVec[3]);
        }
    }
}

void ofxOceanodeNodeModelExternalWindow::loadCustomPersistent(ofJson &json){
    if(json.count("ExtWindowRect") == 1){
        auto infoVec = json["ExtWindowRect"];
        externalWindowRect = ofRectangle(infoVec[0], infoVec[1], infoVec[2], infoVec[3]);
    }
    if(json.count("ExtWindowMode") == 1){
        auto windowMode = json["ExtWindowMode"];
        fullscreenWindow = windowMode == OF_FULLSCREEN ? true : false;
    }
}
