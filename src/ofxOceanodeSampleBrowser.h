//
//  ofxOceanodeSampleBrowser.h
//  ofxOceanode
//
//  The timeline's "+ Track > Wave track..." sample browser, without the timeline knowing
//  who browses. The timeline (ofxOceanodeTimeline) opens a window and draws
//  the provider's panel in it; an audio engine (the SuperCollider addon:
//  files, Freesound, Splice, with previews on its server) registers the
//  provider. Either can be missing: with no provider Wave track... opens the
//  file dialog, with no timeline nothing calls the provider. Header-only so the
//  core stays free of both (as ofxOceanodeTimelineRender.h).
//
//  A chosen sample reaches the timeline two ways:
//    • host.choose(path): a double-click or Enter in the panel; the timeline
//      makes a Wave track with the file at its playhead.
//    • an ImGui drag with payloadType() (the path, zero-terminated): dropped
//      on the timeline's tracks it is placed where a file from the Finder
//      would be (onto the Wave track under the mouse, else a new one).
//

#pragma once

#define OFXOCEANODE_HAS_SAMPLE_BROWSER 1

#include <functional>
#include <string>

namespace ofxOceanodeSampleBrowser {
    struct Host {
        // A sample picked in the panel (an absolute path to a WAV file).
        std::function<void(const std::string&)> choose;
    };

    struct Provider {
        // Draws the browser inside the current window, filling it.
        std::function<void(const Host&)> draw;
        // The window closed: stop any audition.
        std::function<void()> hidden;
    };

    inline Provider& provider() {
        static Provider instance;
        return instance;
    }
    inline bool available() { return static_cast<bool>(provider().draw); }

    // The ImGui drag-and-drop type of a sample being dragged (shared with the
    // SuperCollider nodes' own browsers, which accept it too).
    inline const char* payloadType() { return "FSS_SAMPLE"; }
}
