//
//  ofxOceanodeTempoCurve.h
//  ofxOceanode
//
//  A tempo that changes along the beats of a transport, as one pure function
//  everything integrates alike: the transport moving its position, and
//  whoever looks ahead from a transport state (ofxOceanodeTransportState::
//  beatsIn / secondsFor). The core knows nothing about who provides one
//  (ofxOceanodeTransport::setTempoCurve); without one a transport runs at its
//  plain BPM, as ever.
//
//  Beats here are running beats: the transport's position, carrying on over
//  the loop it wraps in itself. The tempo is held over cells of 1/64 beat (at
//  the value in the middle of each), so seconds and beats convert exactly both
//  ways, whatever the spans they are asked in.
//
//  Header only.
//

#ifndef ofxOceanodeTempoCurve_h
#define ofxOceanodeTempoCurve_h

#include <algorithm>
#include <cmath>
#include <cstdint>

class ofxOceanodeTempoCurve {
public:
    virtual ~ofxOceanodeTempoCurve() = default;

    // BPM at a running beat, for one generation of the transport (a seek or a
    // stop starts the next). Pure, and called from any thread: an object never
    // changes once it is handed over; another tempo is another object.
    virtual double bpmAt(double runningBeat, uint64_t generation) const = 0;

    static constexpr double CellBeats = 1.0 / 64.0;

    // The tempo in force there (its cell's).
    double tempoAt(double runningBeat, uint64_t generation) const {
        return cellBpm(static_cast<int64_t>(std::floor(runningBeat / CellBeats + 1e-9)), generation);
    }
    // Seconds from one running beat to another (negative backwards).
    double secondsBetween(double from, double to, uint64_t generation) const {
        if(to < from) return -secondsBetween(to, from, generation);
        double seconds = 0.0;
        walk(from, generation, [&](double beats, double bpm) {
            const double step = std::min(beats, to - from);
            seconds += step * 60.0 / bpm;
            from += step;
            return from < to - 1e-12;
        });
        return seconds;
    }
    // Beats travelled in so many seconds from a running beat (negative: back).
    double beatsAfter(double from, double seconds, uint64_t generation) const {
        double travelled = 0.0;
        if(seconds < 0.0) {
            double left = -seconds;
            int64_t cell = static_cast<int64_t>(std::ceil(from / CellBeats - 1e-9)) - 1;
            double at = from;
            while(left > 0.0) {
                const double bpm = cellBpm(cell, generation);
                const double span = at - cell * CellBeats;
                const double need = span * 60.0 / bpm;
                if(need >= left) return travelled - left * bpm / 60.0;
                left -= need;
                travelled -= span;
                at = cell * CellBeats;
                --cell;
            }
            return travelled;
        }
        double left = seconds;
        if(left <= 0.0) return 0.0;
        walk(from, generation, [&](double beats, double bpm) {
            const double need = beats * 60.0 / bpm;
            if(need >= left) { travelled += left * bpm / 60.0; return false; }
            left -= need;
            travelled += beats;
            return true;
        });
        return travelled;
    }

private:
    double cellBpm(int64_t cell, uint64_t generation) const {
        const double bpm = bpmAt((static_cast<double>(cell) + 0.5) * CellBeats, generation);
        return std::isfinite(bpm) ? std::max(1.0, bpm) : 120.0;
    }
    // step(beats to the end of this cell, its BPM) until it returns false.
    template<typename Step> void walk(double from, uint64_t generation, Step&& step) const {
        int64_t cell = static_cast<int64_t>(std::floor(from / CellBeats + 1e-9));
        double at = from;
        for(;;) {
            const double end = static_cast<double>(cell + 1) * CellBeats;
            if(!step(std::max(0.0, end - at), cellBpm(cell, generation))) return;
            at = end;
            ++cell;
        }
    }
};

#endif
