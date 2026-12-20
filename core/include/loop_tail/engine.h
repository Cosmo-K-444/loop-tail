#pragma once

#include <stddef.h>
#include <stdint.h>

namespace loop_tail {

enum class RecordMode { Fixed, Auto };
enum class DelayCharacter { Tape, Clean, Analog, PitchClimb, Pitch };
enum class ReverbType { Room, Hall, Plate, Spring, Cloud, Shimmer };
enum class LoopFade { Off, Decay, Build, EdgeUp, EdgeDown };
enum class TailCurve { Front, Even, Back };

// The twelve control items from the design document, with design defaults.
struct Params {
    float recordTimeSeconds = 2.0f;   // 0.5 .. 8.0
    RecordMode recordMode = RecordMode::Fixed;
    int loopCount = 4;                // 0 .. 16, zero: no second playback
    float thresholdDb = -36.0f;       // -60 .. -6
    float loopLevelPercent = 100.0f;   // 0 .. 100
    LoopFade loopFade = LoopFade::Off;
    float loopFadeAmount = 0.0f;      // 0 .. 1, strength within the type

    float delayTimeMs = 400.0f;        // 1 .. 1000
    float delayTailMs = 200.0f;       // 0 .. 10000, zero is off
    bool delayOn = true;
    DelayCharacter delayCharacter = DelayCharacter::Tape;
    float octaveSemitones = 12.0f;    // musical steps, pitch characters only

    ReverbType reverbType = ReverbType::Hall;
    float reverbTailMs = 1000.0f;     // range follows type, zero is off
    bool reverbOn = true;

    // Tuning, percent. 100 is the current voicing for each reverb
    // type level; spring and analog boosts default to their current
    // boost values. Order: room, hall, plate, spring, cloud,
    // shimmer, spring boost, analog boost.
    float tunePercent[8] = {100.0f, 100.0f, 100.0f, 100.0f,
                            100.0f, 100.0f, 115.0f, 105.0f};
    // Fade strength per type, 0..1: decay, build, edge up, edge down.
    float fadeStrength[4] = {0.55f, 0.50f, 0.50f, 0.55f};
    TailCurve tailCurve = TailCurve::Even;  // default even; old presets decode Back
};

// Reverb tail range per type, milliseconds. Returns {min, max, default}.
struct TailRange { float minMs; float maxMs; float defaultMs; };
TailRange reverbTailRange(ReverbType type);

// Loop+Tail engine. Mono. No allocation after init: the caller owns the
// recording pool buffer (16 seconds in the design) and the engine carves
// layer recordings out of it.
// Caller-owned workspace for the delay line, reverb network and
// shimmer buffer, so engine state stays small on every platform.
// Required sizes: delay 50400, reverb 24576, shimmer 4096 floats.
struct Workspace {
    float* delay = nullptr;
    int delaySamples = 0;
    float* reverb = nullptr;
    int reverbSamples = 0;
    float* shimmer = nullptr;
    int shimmerSamples = 0;
};

class Engine {
public:
    static constexpr int kMaxLayers = 32;

    // pool: caller-owned 16-bit buffer (compact storage: 16 seconds mono
    // is about 1.5 MB at 48 kHz); poolSeconds: its length in seconds at
    // sampleRate. Returns false if arguments are unusable.
    bool init(float sampleRate, int16_t* pool, float poolSeconds,
              const Workspace& workspace);

    void setParams(const Params& params);
    const Params& params() const { return params_; }

    // Process n mono samples. in and out may alias.
    void process(const float* in, float* out, int n);

    int activeLayers() const;
    // True while the limiter is rounding, held briefly for display.
    bool limiterHit() const { return limiterHold_ > 0; }
    int maxLayers() const;  // from pool size and current record time

private:
    struct Layer {
        bool active = false;
        int state = 0;  // 0 recording, 1 looping, 2 early fade
        size_t poolOffset = 0;
        size_t capacity = 0;   // samples reserved in pool
        size_t length = 0;     // recorded samples
        size_t pos = 0;        // record or playback position
        int loopsDone = 0;
        float fadeGain = 1.0f;
        float fadeStep = 0.0f;
        uint64_t bornAt = 0;
        int quietSamples = 0;       // auto mode gap tracking
    };

    struct Region { size_t offset; size_t size; bool used; };

    float sampleRate_ = 48000.0f;
    Params params_{};
    int16_t* pool_ = nullptr;
    size_t poolSamples_ = 0;
    Region regions_[kMaxLayers * 2]{};
    int regionCount_ = 0;
    Layer layers_[kMaxLayers]{};
    uint64_t sampleClock_ = 0;

    // Detector
    float envelope_ = 0.0f;
    bool armed_ = true;
    static constexpr int kPreBufferSamples = 4096;
    float preBuffer_[kPreBufferSamples]{};
    int preWrite_ = 0;

    // Shared delay
    static constexpr int kDelayMaxSamples = 50400;  // 1.05 s at 48 kHz, scaled on init
    float* delayLine_ = nullptr;
    int delayCapacity_ = 0;
    int delayWrite_ = 0;
    float delayReadPos_ = 0.0f;
    float delayFilterState_ = 0.0f;
    float delayTailRemaining_ = 0.0f;  // samples
    float delayTailTotal_ = 1.0f;
    float pitchRatio_ = 1.0f;
    float pitchSemis_ = 0.0f;
    float pitchTarget_ = 0.0f;
    float pitchDistance_ = 0.0f;
    float pitchFilterState_ = 0.0f;
    bool pitchActive_ = false;
    float wobblePhase_ = 0.0f;

    // Shared reverb: Freeverb-style comb/allpass network, retuned per type.
    static constexpr int kCombs = 8;
    static constexpr int kAllpasses = 4;
    struct Comb { float* buf; int size; int pos; float filter; };
    struct Allpass { float* buf; int size; int pos; };
    Comb combs_[kCombs]{};
    Allpass allpasses_[kAllpasses]{};
    float* reverbLine_ = nullptr;
    int reverbCapacity_ = 0;
    float reverbTailRemaining_ = 0.0f;
    float reverbTailTotal_ = 1.0f;
    float shimmerState_ = 0.0f;
    float shimmerRead_ = 0.0f;
    float* shimmerLine_ = nullptr;
    int shimmerCapacity_ = 4096;
    int shimmerWrite_ = 0;
    ReverbType reverbActiveType_ = ReverbType::Hall;
    float layerGain_ = 1.0f;   // automatic level by layer count, smoothed
    // Precomputed on settings change, never per sample.
    float combGain_[kCombs]{};
    float reverbDamp_ = 0.5f;
    float reverbWetGain_ = 0.33f;
    float delayFeedback_ = 0.0f;
    // Wet toggle fades, 50 ms.
    float delayWetGain_ = 1.0f;
    float reverbWetGainState_ = 1.0f;
    int limiterHold_ = 0;
    bool pendingStart_ = false;  // pool full: record once space frees

    bool allocRegion(size_t samples, size_t& offset, size_t& capacity);
    void freeRegion(size_t offset);
    void startLayer();
    void finishRecording(Layer& layer);
    void enterTail(Layer& layer);
    void precomputeGains();
    float processDelay(float input);
    float processReverb(float input);
    void retuneReverb();
};

}  // namespace loop_tail
