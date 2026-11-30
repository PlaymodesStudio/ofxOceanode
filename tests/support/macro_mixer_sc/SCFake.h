#pragma once
#include "ofMain.h"
#include "ofxOscMessage.h"
#include <map>
#include <set>
#include <stdexcept>
#define RATE_AUDIO 2
#define RATE_CONTROL 1
class ofxSCBus;
class ofxSCServer;
class SCFakeAllocator {
    ofxSCServer* server;
public:
    explicit SCFakeAllocator(ofxSCServer* s):server(s) {}
    int alloc(int);
    void free(int);
    // What serverManager asks before a rebuild (available) and prints in its
    // report of a pool that ran out (usage, capacity, pos).
    struct Usage { int ranges=0; int free=0; };
    std::map<int,Usage> usage() const;
    int available(int) const;
    int capacity=0,pos=0;
};
class ofxSCServer {
public:
    SCFakeAllocator allocatorStorage{this};
    SCFakeAllocator* allocatorBusAudio=&allocatorStorage;
    struct Record { std::string name; std::map<std::string,double> controls; bool running=true; };
    std::map<int,Record> synths;
    std::map<int,ofxSCBus*> audioBusses;
    std::set<int> buses;
    int busLimit=32,allocations=0,frees=0,synthFrees=0;
    bool latency=false;
    float avgCPU=0; // Read by the MacroMixer server allocator.
    float getAvgCPU() const { return avgCPU; }
    ofEvent<ofxOscMessage> newFeedbackMessage;
    std::vector<int> syncs;
    int syncSequence=100000;
    int requestSync() {int id=++syncSequence;syncs.push_back(id);return id;}
    void acknowledge() {auto pending=std::move(syncs);syncs.clear();for(int id:pending) {ofxOscMessage m;m.setAddress("/synced");m.addIntArg(id);newFeedbackMessage.notify(m);}}
    bool nrtCapturing=false,nrtCaptureOnly=false;
    bool isNRTCapturing() const {return nrtCapturing;}
    bool isNRTCaptureOnly() const {return nrtCaptureOnly;}
    std::vector<std::string> messages;
    void setBLatency(bool b) { latency=b; }
    // Timing scopes scTransportSync uses (reached through scNode.cpp): no-ops here.
    static uint64_t timetagForSteadyTimeUs(uint64_t us) { return us; }
    struct ScopedTimetag { explicit ScopedTimetag(uint64_t) {} };
    struct ScopedNRTOffset { explicit ScopedNRTOffset(double) {} };
    void sendMsg(ofxOscMessage& m) { messages.push_back(m.getAddress()); }
};
inline int SCFakeAllocator::alloc(int) {
    if(server->buses.size()>=size_t(server->busLimit)) return -1;
    for(int i=256;i<256+server->busLimit*128;i+=128) if(!server->buses.count(i)) {server->buses.insert(i);++server->allocations;return i;}
    return -1;
}
inline void SCFakeAllocator::free(int index) {if(server->buses.erase(index)) ++server->frees;}
inline std::map<int,SCFakeAllocator::Usage> SCFakeAllocator::usage() const { return {{128,Usage{int(server->buses.size()),0}}}; }
inline int SCFakeAllocator::available(int) const { return std::max(0,server->busLimit-int(server->buses.size())); }
class ofxSCBus {
public:
    ofxSCServer* server; int index,channels;
    ofxSCBus(int,int n,ofxSCServer* s):server(s),index(-1),channels(n) {
        index=server->allocatorBusAudio->alloc(n);
        assert(index>=0); // Real ofxSCBus indexes a vector here, so failure must be caught before construction.
    }
    void free() { if(index>=0) {server->allocatorBusAudio->free(index);index=-1;} }
};
class ofxSCSynth {
    ofxSCServer* server;
public:
    static inline int sequence=100;
    static inline int live=0;
    int nodeID=++sequence;
    std::string name;
    std::map<std::string,double> controls;
    ofxSCSynth(std::string n,ofxSCServer* s):server(s),name(std::move(n)) { ++live; }
    ~ofxSCSynth() {--live;}
    template<typename T> void set(const std::string& key,const T& v) { controls[key]=double(v); if(server->synths.count(nodeID)) server->synths[nodeID].controls[key]=double(v); }
    bool requested=false;
    bool isCreationRequested() const { return requested; }
    // addAction 4 (replace) takes the target's place: the target is gone.
    void create(int position=0,int target=1) { createAndRun(position,target,true); }
    void createAndRun(int position=0,int target=1,bool run=true) { if(position==4) server->synths.erase(target); server->synths[nodeID]={name,controls,run}; requested=true; }
    void moveBefore(int) {}
    void free() { if(server->synths.erase(nodeID)) ++server->synthFrees; }
    void run(bool b) { if(server->synths.count(nodeID)) server->synths[nodeID].running=b; }
};
