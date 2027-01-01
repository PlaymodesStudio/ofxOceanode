//
//  ofxOceanodeTime.cpp
//  ofxOceanode
//
//  Created by Eduard Frigola Bagué on 13/10/2021.
//

#include "ofxOceanodeTime.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeNode.h"
#include "phasor.h"
#include "ofxOceanodeTimeController.h"
#include "ofxOceanodeNodeMacro.h"
#include "ofxOceanodeMacroMixer.h"
#include "ofxOceanodeAutomationExtension.h"
#include "ofxOceanodeShared.h"
#include <algorithm>
#include <cmath>

ofxOceanodeTime::ofxOceanodeTime(){
    // Shared must outlive any container still held by this singleton.
    ofxOceanodeShared::initialize();
}

void ofxOceanodeTime::setup(std::shared_ptr<ofxOceanodeContainer> c, std::shared_ptr<ofxOceanodeTimeController> contr){
    container = c;
    controller = contr;
    transport = container->getTransport();
    startTime = ofGetCurrentTime();
    const uint64_t nowUs = getSteadyNowUs();
    globalTimeState.steadyTimeUs = nowUs;
    frameGlobalTimeState.previous = globalTimeState;
    frameGlobalTimeState.current = globalTimeState;
    
    parameters.add(isPlaying.set("Is Playing", false));
    parameters.add(frameMode.set("Frame Mode", false));
    parameters.add(frameInterval.set("Frame Interval", 1, 1, 120));
    parameters.add(stop.set("Stop"));
    parameters.add(time.set("Time", 0));
    parameters.add(globalTime.set("Global Time", 0));
    parameters.add(resetGlobalTimeCounter.set("Reset Global Time"));
    parameters.add(scrub.set("Scrub", 0));
    listeners.push(isPlaying.newListener([this](bool &b){
        if(transport != nullptr){
            transport->setIsPlaying(b);
        }
        if(b){
            startTime = ofGetCurrentTime() + std::chrono::duration<double>(-time);
        }
    }));
    
    listeners.push(stop.newListener([this](){
        // Following an external clock: the master owns play state and position.
        if(transport != nullptr && transport->hasExternalClock()) return;
        if(transport != nullptr){
            transport->stop();
        }
        isPlaying = false;
        time = 0;
        container->resetPhase(false);
    }));

    listeners.push(resetGlobalTimeCounter.newListener([this](){
        resetGlobalTime();
        globalTime = 0;
    }));
    
    listeners.push(scrub.newListener([this](float &f){
        if(transport != nullptr){
            const auto state = transport->getState();
            const double beatsPerSecond = std::max(0.0f, state.bpm) / 60.0;
            const double currentTime = state.seconds;
            const double newTime = std::max(0.0, currentTime + static_cast<double>(f));
            const double newBeat = newTime * beatsPerSecond;
            transport->seekToBeat(newBeat);
            time = newTime;
            startTime = ofGetCurrentTime() + std::chrono::duration<double>(-time.get());
            return;
        }
        startTime = startTime + std::chrono::duration<double>(-f);
        if(!isPlaying){
            time += f;
            if(time < 0){
                time = 0;
            }
        }else{
            auto currentTime = ofGetCurrentTime();
            if(startTime > currentTime){
                startTime = currentTime;
            }
        }
    }));

    checkNodeModel = [this](ofxOceanodeNode* node)
    {
        ofxOceanodeNodeModel *nodeModel = &node->getNodeModel();
        if(dynamic_cast<timeGenerator*>(nodeModel) != nullptr){
            auto *timeNode = dynamic_cast<timeGenerator*>(nodeModel);
            if(dynamic_cast<counter*>(nodeModel) != nullptr) {
                timeNode->setTime(globalTime);
            } else {
                timeNode->setTime(time);
            }
        }
        else if(dynamic_cast<ofxOceanodeNodeMacro*>(nodeModel) != nullptr){
            newNodeInMacroListener.push(dynamic_cast<ofxOceanodeNodeMacro*>(nodeModel)->getContainer()->newNodeCreated.newListener(checkNodeModel));
        }
    };

    newNodeListener = container->newNodeCreated.newListener(checkNodeModel);
    
    controller->setTimeGroup(&parameters);
    
    
    ofSoundStreamSettings settings;

    // if you want to set the device id to be different than the default
    // auto devices = soundStream.getDeviceList();
    // settings.device = devices[4];

    // you can also get devices for an specific api
    // auto devices = soundStream.getDevicesByApi(ofSoundDevice::Api::PULSE);
    // settings.device = devices[0];

    // or get the default device for an specific api:
    // settings.api = ofSoundDevice::Api::PULSE;

    // or by name
    auto devices = soundStream.getMatchingDevices("Speakers");
    if(!devices.empty()){
        settings.setOutDevice(devices[0]);
    }

    settings.setOutListener(this);
    settings.sampleRate = 44100;
    settings.numOutputChannels = 1;
    settings.numInputChannels = 0;
    settings.bufferSize = 256;
    soundStream.setup(settings);
}

void ofxOceanodeTime::shutdown(const std::shared_ptr<ofxOceanodeContainer>& owner){
    if(container == nullptr || container != owner) return;

    // The audio callback can still access phasors from the graph. Stop it
    // before the nodes are cleared, then release every singleton-owned graph
    // reference while openFrameworks logging is still available.
    soundStream.close();
    newNodeListener.unsubscribe();
    newNodeInMacroListener.unsubscribeAll();
    listeners.unsubscribeAll();
    phasorsInThread2.clear();
    graphScan = GraphScan{};
    vector<shared_ptr<basePhasor>> queuedPhasors;
    while(phasorChannel2.tryReceive(queuedPhasors)) queuedPhasors.clear();
    checkNodeModel = nullptr;
    controller->setTimeGroup(nullptr);
    controller.reset();
    transport.reset();
    container.reset();
}

bool ofxOceanodeTime::rescanGraphIfChanged(){
    // Walking every node with dynamic_casts cost a tenth of each frame in large
    // patches. Nodes only appear or vanish through ofxOceanodeNode, and a
    // MacroMixer only changes which graphs take part when a morph starts or ends.
    const std::uint64_t generation = ofxOceanodeNode::graphGeneration();
    bool rescan = !graphScan.valid || graphScan.generation != generation;
    if(!rescan){
        for(const auto& mixer : graphScan.mixers){
            const auto* runtime = mixer.first->mixerRuntime();
            const bool morphing = runtime != nullptr && runtime->morphing();
            if(morphing != mixer.second){ rescan = true; break; }
        }
    }
    if(!rescan) return false;
    graphScan.phasors.clear();
    graphScan.timeGenerators.clear();
    graphScan.mixers.clear();
    graphScan.forceFrameMode = false;
    std::function<void(ofxOceanodeContainer*)> getPhasorsFromContainer = [this, &getPhasorsFromContainer](ofxOceanodeContainer* c){
        for(auto &n : c->getAllModules()){
            ofxOceanodeNodeModel *model = &n->getNodeModel();
            if(model->getFlags() & ofxOceanodeNodeModelFlags_ForceFrameMode){
                graphScan.forceFrameMode = true;
            }
            if(auto* p = dynamic_cast<phasor*>(model)){
                graphScan.phasors.push_back(p->getBasePhasor());
            }
            else if(auto* generator = dynamic_cast<timeGenerator*>(model)){
                graphScan.timeGenerators.push_back(generator);
            }
            else if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(model)){
                getPhasorsFromContainer(macro->getContainer().get());
            }
            else if(auto* mixer = dynamic_cast<ofxOceanodeMacroMixer*>(model)){
                // Only live graphs participate. Validation captures and pending
                // requests own no running clocks. Both sides advance in an
                // output fade; a graph morph advances only its destination.
                const auto* runtime = mixer->mixerRuntime();
                const bool morphing = runtime != nullptr && runtime->morphing();
                graphScan.mixers.emplace_back(mixer, morphing);
                if(runtime) {
                    if(!morphing) if(const auto* graph = runtime->origin()) getPhasorsFromContainer(graph->container.get());
                    if(const auto* graph = runtime->destination()) getPhasorsFromContainer(graph->container.get());
                }
            }
        }
    };
    getPhasorsFromContainer(container.get());
    // Graphs an extension runs beside the node graph (a timeline track's live
    // sources) are reached by no node: without this their phasors and time
    // generators never advance.
    if(auto* automation = container->getAutomationExtension())
        automation->forEachClockedGuest([&](ofxOceanodeContainer& guest){ getPhasorsFromContainer(&guest); });
    graphScan.generation = generation;
    graphScan.valid = true;
    return true;
}

void ofxOceanodeTime::update(){
    const bool graphChanged = rescanGraphIfChanged();
    const bool forceFrameMode = graphScan.forceFrameMode;
    const auto& phasors = graphScan.phasors;
    const auto& timeGenerators = graphScan.timeGenerators;
    if(graphChanged){
        // The audio thread keeps the last list it received, so a copy only
        // crosses the channel when the set of phasors changes.
        vector<shared_ptr<basePhasor>> oldPhasors;
        while(phasorChannel2.tryReceive(oldPhasors));
        phasorChannel2.send(phasors);
    }
    
    const TransportDriverMode desiredDriverMode = getDesiredDriverMode(forceFrameMode);
    if(transport != nullptr){
        transport->setDriverMode(desiredDriverMode);
    }
    {
        std::lock_guard<std::mutex> lock(globalTimeMutex);
        globalTimeState.driverMode = desiredDriverMode;
    }

    const bool shouldAdvanceFrameStep = desiredDriverMode == TransportDriverMode::FrameStep &&
                                        (ofGetFrameNum() % std::max(1, frameInterval.get()) == 0 || forceFrameMode);

    if(desiredDriverMode == TransportDriverMode::FrameStep){
        if(shouldAdvanceFrameStep){
            float targetFR = ofGetTargetFrameRate();
            if(targetFR == 0) targetFR = 60;
            const double deltaSeconds = 1.0 / targetFR;
            advanceGlobalTimeFrameStep(deltaSeconds);
            // The clock steps whether or not the root timeline plays, so
            // timelines playing independently keep running.
            if(transport != nullptr){
                transport->advanceFrameStep(deltaSeconds);
            }
            if(isPlaying){
                if(transport == nullptr){
                    time += deltaSeconds;
                }
                // Audio Rate phasors step every 256 samples when live. Stepped once
                // per frame, all they trigger landed on the frame grid of the
                // render, up to 17 ms late at 60 fps: they take finer steps here,
                // each with its own time for what gets written in the score.
                constexpr double audioStepSeconds = 0.003;
                const int steps = std::max(1, static_cast<int>(std::ceil(deltaSeconds / audioStepSeconds)));
                const bool anyAudio = std::any_of(phasors.begin(), phasors.end(), [](const auto& p){ return p->isAudio(); });
                if(anyAudio){
                    for(int step = 1; step <= steps; step++){
                        shiftGlobalTime(step == 1 ? -deltaSeconds + deltaSeconds / steps : deltaSeconds / steps);
                        for(auto p : phasors) if(p->isAudio()) p->advanceForFrameRate(static_cast<float>(targetFR * steps));
                    }
                }
                for(auto p : phasors) if(!p->isAudio()) p->advanceForFrameRate(targetFR);
            }
        }
    }else{
        syncGlobalTimeRealTime();
        if(transport != nullptr){
            transport->syncRealTime(); // the clock runs while stopped too
        }else if(isPlaying){
            time = std::chrono::duration<double>(ofGetCurrentTime() - startTime).count();
        }
    }

    latchGlobalTimeState();
    if(transport != nullptr){
        transport->latchFrameState();
        updateLegacyTimeFromTransport();
    }
    globalTime = frameGlobalTimeState.current.time;

    // Time generators get full double precision (the float parameters above
    // lose milliseconds after a few hours).
    const double preciseTime = transport != nullptr ? transport->getTimeInSeconds() : static_cast<double>(time.get());
    const double preciseGlobalTime = frameGlobalTimeState.current.time;
    for(auto c : timeGenerators){
        if(dynamic_cast<counter*>(c) != nullptr) {
            c->setTime(preciseGlobalTime);
        } else {
            c->setTime(preciseTime);
        }
    }
}

void ofxOceanodeTime::resetTransportToStart(){
    if(transport != nullptr){
        const bool wasPlaying = isPlaying.get();
        transport->stop();
        transport->seekToBeat(0.0);
        // transport->stop() also clears the transport's play state. Restore
        // the state owned by this controller so resetting while already
        // playing does not leave the frame-step driver permanently stopped.
        transport->setIsPlaying(wasPlaying);
    }
    time = 0.0f;
    resetGlobalTime();
}

void ofxOceanodeTime::audioIn(ofSoundBuffer & input){
    // Free-running phasors keep running in real time under an external clock too;
    // only frame-step (offline) rendering stops them here.
    if(transport != nullptr && transport->getState().driverMode == TransportDriverMode::FrameStep){
        return;
    }
    if(!frameMode){
        syncGlobalTimeRealTime();
        float nominalRate = (float)input.getSampleRate() / (float)input.getNumFrames();
        if(transport != nullptr){
            transport->syncRealTime();
        }
        phasorChannel2.tryReceive(phasorsInThread2);
        for(auto p : phasorsInThread2){
            if(p->isAudio())
                p->advanceForFrameRate(nominalRate);
            else
                p->threadedFunction(nominalRate);
        }
    }
}

void ofxOceanodeTime::audioOut(ofSoundBuffer & input){
    if(transport != nullptr && transport->getState().driverMode == TransportDriverMode::FrameStep){
        return;
    }
    if(!frameMode){
        syncGlobalTimeRealTime();
        // Measure actual elapsed time between callbacks to get true callback rate.
        // This is immune to hardware/software sample rate mismatches (e.g. built-in
        // speakers running at 48kHz while 44100 was requested).
        auto now = std::chrono::steady_clock::now();
        float nominalElapsed = (float)input.getNumFrames() / (float)input.getSampleRate();
        float elapsed;
        if(lastAudioCallbackTime.time_since_epoch().count() == 0){
            elapsed = nominalElapsed;
        } else {
            elapsed = std::chrono::duration<float>(now - lastAudioCallbackTime).count();
            // Clamp to [0.5x, 2x] nominal to guard against scheduler glitches
            elapsed = std::max(nominalElapsed * 0.5f, std::min(nominalElapsed * 2.0f, elapsed));
        }
        lastAudioCallbackTime = now;
        float effectiveRate = 1.0f / elapsed;
        if(transport != nullptr){
            transport->syncRealTime();
        }

        phasorChannel2.tryReceive(phasorsInThread2);
        for(auto p : phasorsInThread2){
            if(p->isAudio())
                p->advanceForFrameRate(effectiveRate);
            else
                p->threadedFunction(effectiveRate);
        }
    }
}

void ofxOceanodeTime::updateLegacyTimeFromTransport(){
    if(transport == nullptr){
        return;
    }
    const auto state = transport->getState();
    // Accumulated play time: a tempo change no longer makes it jump or run backwards.
    time = state.seconds;
    if(isPlaying.get() != state.isPlaying){
        isPlaying = state.isPlaying;
    }
    startTime = ofGetCurrentTime() + std::chrono::duration<double>(-time.get());
}

TransportDriverMode ofxOceanodeTime::getDesiredDriverMode(bool forceFrameMode) const{
    // An external clock (e.g. MIDI clock) owns the transport: it wins over frame mode.
    if(transport != nullptr && transport->hasExternalClock()){
        return TransportDriverMode::External;
    }
    if(frameMode || forceFrameMode){
        return TransportDriverMode::FrameStep;
    }
    return TransportDriverMode::RealTime;
}

ofxOceanodeTimeState ofxOceanodeTime::getGlobalTimeState() const{
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    return globalTimeState;
}

ofxOceanodeFrameTimeState ofxOceanodeTime::getFrameGlobalTimeState() const{
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    return frameGlobalTimeState;
}

void ofxOceanodeTime::syncGlobalTimeRealTime(){
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    globalTimeState.driverMode = TransportDriverMode::RealTime;
    advanceGlobalTimeToNowLocked(getSteadyNowUs());
}

void ofxOceanodeTime::advanceGlobalTimeFrameStep(double deltaSeconds){
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    globalTimeState.driverMode = TransportDriverMode::FrameStep;
    const uint64_t nowUs = getSteadyNowUs();
    advanceGlobalTimeToNowLocked(nowUs);
    if(globalTimeState.driverMode == TransportDriverMode::FrameStep){
        globalTimeState.time += std::max(0.0, deltaSeconds);
    }
    globalTimeState.steadyTimeUs = nowUs;
}

void ofxOceanodeTime::shiftGlobalTime(double seconds){
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    globalTimeState.time += seconds;
}

void ofxOceanodeTime::resetGlobalTime(){
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    const uint64_t nowUs = getSteadyNowUs();
    advanceGlobalTimeToNowLocked(nowUs);
    globalTimeState.time = 0.0;
    globalTimeState.generation++;
    globalTimeState.steadyTimeUs = nowUs;
}

void ofxOceanodeTime::latchGlobalTimeState(){
    std::lock_guard<std::mutex> lock(globalTimeMutex);
    frameGlobalTimeState.previous = frameGlobalTimeState.current;
    frameGlobalTimeState.current = globalTimeState;
}

uint64_t ofxOceanodeTime::getSteadyNowUs(){
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();
}

void ofxOceanodeTime::advanceGlobalTimeToNowLocked(uint64_t nowUs){
    if(globalTimeState.driverMode != TransportDriverMode::RealTime){
        globalTimeState.steadyTimeUs = nowUs;
        return;
    }

    if(globalTimeState.steadyTimeUs == 0){
        globalTimeState.steadyTimeUs = nowUs;
        return;
    }

    if(nowUs > globalTimeState.steadyTimeUs){
        const double deltaSeconds = static_cast<double>(nowUs - globalTimeState.steadyTimeUs) / 1000000.0;
        globalTimeState.time += deltaSeconds;
    }

    globalTimeState.steadyTimeUs = nowUs;
}

Timestamp::Timestamp() : currentTime(std::chrono::system_clock::now()) {
    
}

Timestamp::Timestamp(int64_t microsecondsSinceEpoch) {
    currentTime = std::chrono::system_clock::time_point(std::chrono::microseconds(microsecondsSinceEpoch));
}

uint64_t Timestamp::epochMicroseconds() const {
    auto epoch = currentTime.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(epoch).count();
}

int64_t Timestamp::epochMicrosecondsSigned() const {
    auto epoch = currentTime.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(epoch).count();
}

uint64_t Timestamp::epochMilliseconds() const {
    auto epoch = currentTime.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(epoch).count();
}

void Timestamp::update() {
    currentTime = std::chrono::system_clock::now();
}

void Timestamp::substractMs(float ms){
    // Convert milliseconds to microseconds for higher precision
    auto microDuration = std::chrono::microseconds(static_cast<int64_t>(ms * 1000.0f));
    
    // Subtract the duration from the current time
    currentTime -= microDuration;
}

bool Timestamp::operator==(const Timestamp& other) const {
    return currentTime == other.currentTime;
}

bool Timestamp::operator!=(const Timestamp& other) const {
    return currentTime != other.currentTime;
}

bool Timestamp::operator<(const Timestamp& other) const {
    return currentTime < other.currentTime;
}

bool Timestamp::operator<=(const Timestamp& other) const {
    return currentTime <= other.currentTime;
}

bool Timestamp::operator>(const Timestamp& other) const {
    return currentTime > other.currentTime;
}

bool Timestamp::operator>=(const Timestamp& other) const {
    return currentTime >= other.currentTime;
}
