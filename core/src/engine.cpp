#include "../include/loop_tail/engine.h"


namespace loop_tail {
namespace {

// Own math helpers: the core stays platform-free and some device
// toolchains ship no C library headers. Accuracy is ample for gains,
// envelopes and a wobble oscillator.
float ltFabs(float v) { return v < 0.0f ? -v : v; }
float ltFloor(float v) {
    long i = (long)v;
    return (float)i > v ? (float)(i - 1) : (float)i;
}
float ltFmod(float a, float b) { return a - b * ltFloor(a / b); }
float ltExp(float x) {
    if (x < -30.0f) return 0.0f;
    if (x > 30.0f) x = 30.0f;
    float k = ltFloor(x * 1.44269504f + 0.5f);
    float r = x - k * 0.69314718f;
    float poly = 1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f +
                 r * (0.04166667f + r * 0.00833333f))));
    float scale = 1.0f;
    long n = (long)k;
    while (n > 0) { scale *= 2.0f; --n; }
    while (n < 0) { scale *= 0.5f; ++n; }
    return poly * scale;
}
float ltPow10(float x) { return ltExp(x * 2.30258509f); }
float ltSin(float x) {
    x = ltFmod(x, 6.28318531f);
    if (x > 3.14159265f) x -= 6.28318531f;
    if (x < -3.14159265f) x += 6.28318531f;
    float x2 = x * x;
    return x * (1.0f - x2 * (0.16666667f - x2 * (0.00833333f - x2 * 0.00019841f)));
}
void ltClear(void* dst, size_t bytes) {
    unsigned char* p = (unsigned char*)dst;
    for (size_t i = 0; i < bytes; ++i) p[i] = 0;
}

template <typename T> T ltMin(T a, T b) { return a < b ? a : b; }
template <typename T> T ltMax(T a, T b) { return a > b ? a : b; }
float clampf(float v, float lo, float hi) { return ltMin(hi, ltMax(lo, v)); }

float dbToGain(float db) { return ltPow10(db / 20.0f); }

// Approved output guard: a bad value (not-a-number or huge) must never
// silence the dry playing. Anything outside a sane range becomes zero
// for that wet path; the dry path is checked the same way.
float sanitize(float v) {
    return (v >= -4.0f && v <= 4.0f) ? v : 0.0f;
}

int16_t toPool(float v) {
    return static_cast<int16_t>(clampf(v, -1.0f, 1.0f) * 32767.0f);
}
float fromPool(int16_t v) { return static_cast<float>(v) / 32767.0f; }

// Feedback gain so a recirculating line decays about 60 dB in tailSeconds,
// given one recirculation every periodSeconds.
float decayGain(float periodSeconds, float tailSeconds) {
    if (tailSeconds <= 0.001f) return 0.0f;
    float g = ltPow10(-3.0f * periodSeconds / tailSeconds);
    return clampf(g, 0.0f, 0.98f);
}

}  // namespace

TailRange reverbTailRange(ReverbType type) {
    switch (type) {
        case ReverbType::Room:    return {0.0f, 2000.0f, 800.0f};
        case ReverbType::Hall:    return {0.0f, 4000.0f, 1000.0f};
        case ReverbType::Plate:   return {0.0f, 4000.0f, 1000.0f};
        case ReverbType::Spring:  return {0.0f, 3000.0f, 800.0f};
        case ReverbType::Cloud:   return {0.0f, 10000.0f, 3000.0f};
        case ReverbType::Shimmer: return {0.0f, 10000.0f, 3000.0f};
    }
    return {0.0f, 4000.0f, 1000.0f};
}

bool Engine::init(float sampleRate, int16_t* pool, float poolSeconds,
                  const Workspace& workspace) {
    if (sampleRate < 8000.0f || pool == nullptr || poolSeconds < 0.5f) return false;
    sampleRate_ = sampleRate;
    pool_ = pool;
    poolSamples_ = static_cast<size_t>(poolSeconds * sampleRate);
    ltClear(pool_, poolSamples_ * sizeof(int16_t));
    regionCount_ = 1;
    regions_[0] = {0, poolSamples_, false};
    for (auto& layer : layers_) layer = Layer{};
    envelope_ = 0.0f;
    armed_ = true;
    preWrite_ = 0;
    ltClear(preBuffer_, sizeof(preBuffer_));
    sampleClock_ = 0;

    delayCapacity_ = ltMin(kDelayMaxSamples,
                               static_cast<int>(sampleRate_ * 1.05f));
    if (workspace.delay == nullptr || workspace.delaySamples < delayCapacity_)
        return false;
    delayLine_ = workspace.delay;
    ltClear(delayLine_, (size_t)delayCapacity_ * sizeof(float));
    delayWrite_ = 0;
    delayReadPos_ = 0.0f;
    delayFilterState_ = 0.0f;
    delayTailRemaining_ = 0.0f;
    pitchRatio_ = 1.0f;
    wobblePhase_ = 0.0f;

    if (workspace.reverb == nullptr || workspace.reverbSamples < 24576)
        return false;
    reverbLine_ = workspace.reverb;
    reverbCapacity_ = workspace.reverbSamples;
    if (workspace.shimmer == nullptr || workspace.shimmerSamples < 4096)
        return false;
    shimmerLine_ = workspace.shimmer;
    shimmerCapacity_ = 4096;
    ltClear(reverbLine_, (size_t)reverbCapacity_ * sizeof(float));
    ltClear(shimmerLine_, (size_t)shimmerCapacity_ * sizeof(float));
    shimmerWrite_ = 0;
    shimmerRead_ = 0.0f;
    shimmerState_ = 0.0f;
    cloudRamp_ = 0.0f;
    reverbTailRemaining_ = 0.0f;
    reverbActiveType_ = params_.reverbType;
    reverbPendingType_ = params_.reverbType;
    reverbFade_ = 1.0f;
    reverbFadeState_ = 0;
    layerGain_ = 1.0f;
    retuneReverb();
    return true;
}

void Engine::setParams(const Params& p) {
    Params q = p;
    q.recordTimeSeconds = clampf(q.recordTimeSeconds, 0.5f, 8.0f);
    q.loopCount = ltMin(16, ltMax(1, q.loopCount));
    q.thresholdDb = clampf(q.thresholdDb, -60.0f, -6.0f);
    q.loopLevelPercent = clampf(q.loopLevelPercent, 0.0f, 100.0f);
    q.delayTimeMs = clampf(q.delayTimeMs, 1.0f, 200.0f);
    q.delayTailMs = clampf(q.delayTailMs, 0.0f, 10000.0f);
    TailRange range = reverbTailRange(q.reverbType);
    q.reverbTailMs = clampf(q.reverbTailMs, range.minMs, range.maxMs);
    params_ = q;
    if (q.reverbType != reverbActiveType_) {
        // Fade out, retune, fade in inside processReverb. Clearing the
        // whole reverb memory here silenced the pedal on type change.
        reverbPendingType_ = q.reverbType;
        if (reverbFadeState_ == 0) reverbFadeState_ = 1;
    }
}

int Engine::activeLayers() const {
    int n = 0;
    for (const auto& layer : layers_) if (layer.active) ++n;
    return n;
}

int Engine::maxLayers() const {
    float poolSeconds = static_cast<float>(poolSamples_) / sampleRate_;
    int n = static_cast<int>(poolSeconds / params_.recordTimeSeconds);
    return ltMin(kMaxLayers, ltMax(1, n));
}

bool Engine::allocRegion(size_t samples, size_t& offset,
                         size_t& capacity) {
    for (int i = 0; i < regionCount_; ++i) {
        if (!regions_[i].used && regions_[i].size >= samples) {
            offset = regions_[i].offset;
            capacity = samples;
            if (regions_[i].size > samples &&
                regionCount_ < kMaxLayers * 2) {
                // Split: used part first, remainder stays free.
                for (int j = regionCount_; j > i + 1; --j)
                    regions_[j] = regions_[j - 1];
                regions_[i + 1] = {offset + samples,
                                   regions_[i].size - samples, false};
                ++regionCount_;
            }
            regions_[i].size = samples;
            regions_[i].used = true;
            return true;
        }
    }
    return false;
}

void Engine::freeRegion(size_t offset) {
    for (int i = 0; i < regionCount_; ++i) {
        if (regions_[i].used && regions_[i].offset == offset) {
            regions_[i].used = false;
            // Merge with free neighbours.
            if (i + 1 < regionCount_ && !regions_[i + 1].used) {
                regions_[i].size += regions_[i + 1].size;
                for (int j = i + 1; j + 1 < regionCount_; ++j)
                    regions_[j] = regions_[j + 1];
                --regionCount_;
            }
            if (i > 0 && !regions_[i - 1].used) {
                regions_[i - 1].size += regions_[i].size;
                for (int j = i; j + 1 < regionCount_; ++j)
                    regions_[j] = regions_[j + 1];
                --regionCount_;
            }
            return;
        }
    }
}

void Engine::startLayer() {
    size_t want = static_cast<size_t>(
        params_.recordTimeSeconds * sampleRate_);
    size_t offset = 0, capacity = 0;
    if (!allocRegion(want, offset, capacity)) {
        // Pool full: oldest cycle fades out early to make room.
        Layer* oldest = nullptr;
        for (auto& layer : layers_) {
            if (layer.active && layer.state != 2 &&
                (oldest == nullptr || layer.bornAt < oldest->bornAt))
                oldest = &layer;
        }
        if (oldest == nullptr) return;
        oldest->state = 2;
        oldest->fadeStep = 1.0f / (0.05f * sampleRate_);
        return;  // space frees within 50 ms; next note takes it
    }
    for (auto& layer : layers_) {
        if (!layer.active) {
            layer = Layer{};
            layer.active = true;
            layer.state = 0;
            layer.poolOffset = offset;
            layer.capacity = capacity;
            layer.bornAt = sampleClock_;
            // Seed with the rolling pre-buffer so the attack is whole.
            int pre = ltMin<int>(kPreBufferSamples,
                                    static_cast<int>(sampleRate_ * 0.05f));
            pre = ltMin(pre, static_cast<int>(capacity));
            for (int i = 0; i < pre; ++i) {
                int idx = (preWrite_ - pre + i) & (kPreBufferSamples - 1);
                pool_[offset + i] = toPool(preBuffer_[idx]);
            }
            layer.length = static_cast<size_t>(pre);
            layer.pos = layer.length;
            return;
        }
    }
    freeRegion(offset);
}

void Engine::finishRecording(Layer& layer) {
    layer.length = layer.pos;
    layer.pos = 0;
    layer.loopsDone = 0;
    layer.state = 1;
}

void Engine::retuneReverb() {
    // Freeverb comb/allpass tunings at 44.1 kHz, scaled by type and rate.
    static const int kCombBase[kCombs] = {1116, 1188, 1277, 1356,
                                          1422, 1491, 1557, 1617};
    static const int kAllpassBase[kAllpasses] = {556, 441, 341, 225};
    float scale = 1.0f;
    switch (reverbActiveType_) {
        case ReverbType::Room:    scale = 0.55f; break;
        case ReverbType::Hall:    scale = 1.0f;  break;
        case ReverbType::Plate:   scale = 0.85f; break;
        case ReverbType::Spring:  scale = 0.45f; break;
        case ReverbType::Cloud:   scale = 1.6f;  break;
        case ReverbType::Shimmer: scale = 1.3f;  break;
    }
    float rateScale = sampleRate_ / 44100.0f;
    size_t at = 0;
    for (int i = 0; i < kCombs; ++i) {
        int size = ltMax(16, static_cast<int>(kCombBase[i] * scale * rateScale));
        size = ltMin(size, 8192);
        combs_[i] = {reverbLine_ + at, size, 0, 0.0f};
        at += static_cast<size_t>(size);
    }
    for (int i = 0; i < kAllpasses; ++i) {
        int size = ltMax(8, static_cast<int>(kAllpassBase[i] * scale * rateScale));
        size = ltMin(size, 4096);
        allpasses_[i] = {reverbLine_ + at, size, 0};
        at += static_cast<size_t>(size);
    }
    // No whole-memory clear: old samples fade in under the new tuning
    // while reverbFade_ ramps back up. Filter states restart clean.
    cloudRamp_ = 0.0f;
    shimmerState_ = 0.0f;
}

float Engine::processDelay(float input) {
    float delaySamples = params_.delayTimeMs * 0.001f * sampleRate_;
    delaySamples = clampf(delaySamples, 1.0f,
                          static_cast<float>(delayCapacity_ - 2));
    float readPos = static_cast<float>(delayWrite_) - delaySamples;
    if (params_.delayCharacter == DelayCharacter::Analog) {
        wobblePhase_ += 2.0f * 3.14159265f * 0.6f / sampleRate_;
        if (wobblePhase_ > 2.0f * 3.14159265f) wobblePhase_ -= 2.0f * 3.14159265f;
        readPos += ltSin(wobblePhase_) * 0.0015f * sampleRate_;
    }
    while (readPos < 0.0f) readPos += static_cast<float>(delayCapacity_);
    int i0 = static_cast<int>(readPos) % delayCapacity_;
    int i1 = (i0 + 1) % delayCapacity_;
    float frac = readPos - ltFloor(readPos);
    float delayed = delayLine_[i0] * (1.0f - frac) + delayLine_[i1] * frac;

    float tailSeconds = params_.delayTailMs * 0.001f;
    float feedback = decayGain(params_.delayTimeMs * 0.001f, tailSeconds);

    float recirc = delayed;
    switch (params_.delayCharacter) {
        case DelayCharacter::Tape:
            delayFilterState_ += 0.35f * (recirc - delayFilterState_);
            recirc = delayFilterState_;
            break;
        case DelayCharacter::Analog:
            delayFilterState_ += 0.18f * (recirc - delayFilterState_);
            recirc = delayFilterState_ * 1.05f;
            break;
        case DelayCharacter::PitchClimb:
        case DelayCharacter::Pitch: {
            // Glide is always on: pitch moves smoothly toward its
            // target. Climb/Drop target is the octave setting; Pitch
            // adds the octave setting once per repeat.
            const float octave = clampf(params_.octaveSemitones, -12.0f, 12.0f);
            if (!pitchActive_) {
                pitchActive_ = true;
                pitchSemis_ = 0.0f;
                pitchTarget_ = octave;
                pitchPrevPhase_ = 0.0f;
                delayReadPos_ = static_cast<float>(delayWrite_) - delaySamples;
                while (delayReadPos_ < 0.0f)
                    delayReadPos_ += static_cast<float>(delayCapacity_);
            }
            if (params_.delayCharacter == DelayCharacter::PitchClimb) {
                pitchTarget_ = octave;
            } else {
                float phase = ltFmod(static_cast<float>(sampleClock_), delaySamples);
                if (phase < pitchPrevPhase_)
                    pitchTarget_ = clampf(pitchTarget_ + octave, -24.0f, 24.0f);
                pitchPrevPhase_ = phase;
            }
            float coeff = clampf(2.0f / delaySamples, 0.0001f, 0.05f);
            pitchSemis_ += (pitchTarget_ - pitchSemis_) * coeff;
            pitchRatio_ = ltExp(pitchSemis_ * 0.057762265f);
            delayReadPos_ += pitchRatio_;
            while (delayReadPos_ >= static_cast<float>(delayCapacity_))
                delayReadPos_ -= static_cast<float>(delayCapacity_);
            int p0 = static_cast<int>(delayReadPos_) % delayCapacity_;
            int p1 = (p0 + 1) % delayCapacity_;
            float pf = delayReadPos_ - ltFloor(delayReadPos_);
            recirc = delayLine_[p0] * (1.0f - pf) + delayLine_[p1] * pf;
            delayed = recirc;
            break;
        }
        case DelayCharacter::Clean:
            break;
    }
    if (params_.delayCharacter != DelayCharacter::Pitch &&
        params_.delayCharacter != DelayCharacter::PitchClimb) {
        pitchRatio_ = 1.0f;
        pitchActive_ = false;
        pitchSemis_ = 0.0f;
        pitchTarget_ = 0.0f;
    }

    float write = input + feedback * recirc;
    write = clampf(write, -2.0f, 2.0f);
    delayLine_[delayWrite_] = write;
    delayWrite_ = (delayWrite_ + 1) % delayCapacity_;

    // No output envelope: the old timer envelope snapped to zero on
    // exact-zero input samples and back to full after expiry, which
    // clicked. The ending fades through the tail-feed gain and the
    // feedback decay, both smooth, reaching true silence.
    if (delayTailRemaining_ > 0.0f) delayTailRemaining_ -= 1.0f;
    return sanitize(delayed);
}

float Engine::processReverb(float input) {
    // Type change: fade wet out over about 20 ms, retune, fade in.
    if (reverbFadeState_ == 1) {
        reverbFade_ -= 1.0f / (0.020f * sampleRate_);
        if (reverbFade_ <= 0.0f) {
            reverbFade_ = 0.0f;
            reverbActiveType_ = reverbPendingType_;
            retuneReverb();
            reverbFadeState_ = 2;
        }
    } else if (reverbFadeState_ == 2) {
        reverbFade_ += 1.0f / (0.020f * sampleRate_);
        if (reverbFade_ >= 1.0f) {
            reverbFade_ = 1.0f;
            reverbFadeState_ = 0;
            if (params_.reverbType != reverbActiveType_) {
                reverbPendingType_ = params_.reverbType;
                reverbFadeState_ = 1;
            }
        }
    }
    float tailSeconds = params_.reverbTailMs * 0.001f;
    float damp = 0.5f;
    float wetGain = 0.33f;
    switch (reverbActiveType_) {
        case ReverbType::Room:    damp = 0.65f; wetGain = 0.28f; break;
        case ReverbType::Hall:    damp = 0.5f;  wetGain = 0.33f; break;
        case ReverbType::Plate:   damp = 0.25f; wetGain = 0.36f; break;
        case ReverbType::Spring:  damp = 0.35f; wetGain = 0.30f; break;
        case ReverbType::Cloud:   damp = 0.7f;  wetGain = 0.40f; break;
        case ReverbType::Shimmer: damp = 0.45f; wetGain = 0.38f; break;
    }

    float feed = input;
    if (reverbActiveType_ == ReverbType::Cloud) {
        // Slow diffuse attack: input ramps in over about half a second.
        cloudRamp_ = ltMin(1.0f, cloudRamp_ + 1.0f / (0.5f * sampleRate_));
        feed *= cloudRamp_;
    } else {
        cloudRamp_ = 0.0f;
    }
    if (reverbActiveType_ == ReverbType::Shimmer) {
        // Octave-up glow: recirculate a pitch-doubled copy of the wash.
        shimmerLine_[shimmerWrite_] = shimmerState_;
        shimmerWrite_ = (shimmerWrite_ + 1) & 4095;
        shimmerRead_ += 2.0f;
        while (shimmerRead_ >= 4096.0f) shimmerRead_ -= 4096.0f;
        int p0 = static_cast<int>(shimmerRead_) & 4095;
        int p1 = (p0 + 1) & 4095;
        float pf = shimmerRead_ - ltFloor(shimmerRead_);
        float up = shimmerLine_[p0] * (1.0f - pf) + shimmerLine_[p1] * pf;
        feed = clampf(feed + up * 0.15f, -1.5f, 1.5f);
    }

    float sum = 0.0f;
    for (auto& comb : combs_) {
        float out = comb.buf[comb.pos];
        comb.filter = out * (1.0f - damp) + comb.filter * damp;
        float period = static_cast<float>(comb.size) / sampleRate_;
        float g = decayGain(period, tailSeconds);
        comb.buf[comb.pos] = feed + comb.filter * g;
        comb.pos = (comb.pos + 1) % comb.size;
        sum += out;
    }
    float wet = sum * (1.0f / kCombs);
    for (auto& ap : allpasses_) {
        float buffered = ap.buf[ap.pos];
        float out = -wet + buffered;
        ap.buf[ap.pos] = wet + buffered * 0.5f;
        ap.pos = (ap.pos + 1) % ap.size;
        wet = out;
    }
    if (reverbActiveType_ == ReverbType::Spring) {
        // Amp-tank drip: a second short allpass pass with brighter damping
        // is approximated by emphasizing the early wash.
        wet *= 1.15f;
    }
    shimmerState_ = wet;

    // No output envelope, same reason as the delay: the timer
    // envelope cut audible reverb to silence and clicked on
    // exact-zero input samples. Ending fades via tail-feed gain and
    // feedback decay to true silence.
    if (reverbTailRemaining_ > 0.0f) reverbTailRemaining_ -= 1.0f;
    return sanitize(wet * wetGain * reverbFade_);
}

void Engine::process(const float* in, float* out, int n) {
    const float threshold = dbToGain(params_.thresholdDb);
    const float loopGain = 1.0f;
    const float envAttack = 1.0f - ltExp(-1.0f / (0.001f * sampleRate_));
    const float envRelease = 1.0f - ltExp(-1.0f / (0.050f * sampleRate_));
    const int autoGapSamples = static_cast<int>(0.150f * sampleRate_);
    const size_t autoMinSamples =
        static_cast<size_t>(0.2f * sampleRate_);
    const float edgeFade = ltMax(1.0f, 0.002f * sampleRate_);

    for (int i = 0; i < n; ++i) {
        float dry = sanitize(in[i]);
        preBuffer_[preWrite_] = dry;
        preWrite_ = (preWrite_ + 1) & (kPreBufferSamples - 1);

        float level = ltFabs(dry);
        float coeff = level > envelope_ ? envAttack : envRelease;
        envelope_ += coeff * (level - envelope_);
        if (envelope_ < threshold * 0.5f) armed_ = true;
        if (armed_ && envelope_ >= threshold) {
            armed_ = false;
            startLayer();
        }

        float layerSum = 0.0f;
        float tailFeed = 0.0f;
        for (auto& layer : layers_) {
            if (!layer.active) continue;
            if (layer.state == 0) {
                if (layer.pos < layer.capacity)
                    pool_[layer.poolOffset + layer.pos++] = toPool(dry);
                bool done = layer.pos >= layer.capacity;
                if (!done && params_.recordMode == RecordMode::Auto &&
                    layer.pos > autoMinSamples) {
                    if (envelope_ < threshold) {
                        if (++layer.quietSamples >= autoGapSamples) done = true;
                    } else {
                        layer.quietSamples = 0;
                    }
                }
                if (done) finishRecording(layer);
            } else if (layer.state == 3) {
                // Tail feed: play the recording once more into the shared
                // delay and reverb only, while their tails fade.
                if (layer.feedRemaining == 0 || layer.pos >= layer.length) {
                    freeRegion(layer.poolOffset);
                    layer.active = false;
                    continue;
                }
                {
                    // Ending fade: the recording feeds delay and reverb
                    // while fading smoothly to zero over the whole
                    // feed, so the ending reaches true silence with
                    // no cut. The last 10 ms ramp is inside this curve.
                    const float t = clampf(
                        static_cast<float>(layer.feedRemaining) /
                            static_cast<float>(layer.feedTotal),
                        0.0f, 1.0f);
                    const float sv = ltSin(1.57079633f * t);
                    const float feedGain = sv * sv;
                    tailFeed += fromPool(pool_[layer.poolOffset + layer.pos]) *
                                loopGain * feedGain;
                }
                ++layer.pos;
                --layer.feedRemaining;
            } else {
                if (layer.length == 0) {
                    freeRegion(layer.poolOffset);
                    layer.active = false;
                    continue;
                }
                float sample = fromPool(pool_[layer.poolOffset + layer.pos]);
                float edge = 1.0f;
                if (layer.pos < edgeFade)
                    edge = static_cast<float>(layer.pos) / edgeFade;
                else if (layer.length - layer.pos < edgeFade)
                    edge = static_cast<float>(layer.length - layer.pos) / edgeFade;
                float gain = loopGain * edge;
                if (params_.loopFade != LoopFade::Off &&
                    params_.loopFadeAmount > 0.0f) {
                    const float amount = clampf(params_.loopFadeAmount, 0.0f, 1.0f);
                    const float repeatT = params_.loopCount > 1
                        ? static_cast<float>(layer.loopsDone) /
                              static_cast<float>(params_.loopCount - 1)
                        : 0.0f;
                    const float posT = layer.length > 0
                        ? static_cast<float>(layer.pos) /
                              static_cast<float>(layer.length)
                        : 0.0f;
                    float fadeGain = 1.0f;
                    switch (params_.loopFade) {
                        case LoopFade::Decay:
                            fadeGain = 1.0f - amount * 0.9f * repeatT;
                            break;
                        case LoopFade::Build:
                            fadeGain = 1.0f - amount * 0.9f * (1.0f - repeatT);
                            break;
                        case LoopFade::EdgeUp: {
                            const float frac = 0.1f + amount * 0.5f;
                            fadeGain = clampf(posT / frac, 0.0f, 1.0f);
                            break;
                        }
                        case LoopFade::EdgeDown: {
                            const float frac = 0.1f + amount * 0.5f;
                            fadeGain = clampf((1.0f - posT) / frac, 0.0f, 1.0f);
                            break;
                        }
                        case LoopFade::Off:
                            break;
                    }
                    gain *= fadeGain;
                }
                if (layer.state == 2) {
                    layer.fadeGain -= layer.fadeStep;
                    if (layer.fadeGain <= 0.0f) {
                        freeRegion(layer.poolOffset);
                        layer.active = false;
                        continue;
                    }
                    gain *= layer.fadeGain;
                }
                layerSum += sample * gain;

                if (++layer.pos >= layer.length) {
                    layer.pos = 0;
                    if (layer.state == 1 &&
                        ++layer.loopsDone >= params_.loopCount) {
                        float longestTailMs = 0.0f;
                        if (params_.delayOn)
                            longestTailMs = ltMax(longestTailMs, params_.delayTailMs);
                        if (params_.reverbOn)
                            longestTailMs = ltMax(longestTailMs, params_.reverbTailMs);
                        if (longestTailMs > 0.0f) {
                            layer.state = 3;
                            layer.pos = 0;
                            size_t tailSamples = static_cast<size_t>(
                                longestTailMs * 0.001f * sampleRate_);
                            layer.feedRemaining =
                                ltMin(layer.length, tailSamples);
                            layer.feedTotal =
                                ltMax<size_t>(1, layer.feedRemaining);
                        } else {
                            freeRegion(layer.poolOffset);
                            layer.active = false;
                        }
                        if (params_.delayOn && params_.delayTailMs > 0.0f) {
                            delayTailTotal_ =
                                params_.delayTailMs * 0.001f * sampleRate_;
                            delayTailRemaining_ =
                                ltMax(delayTailRemaining_, delayTailTotal_);
                        }
                        if (params_.reverbOn && params_.reverbTailMs > 0.0f) {
                            reverbTailTotal_ =
                                params_.reverbTailMs * 0.001f * sampleRate_;
                            reverbTailRemaining_ =
                                ltMax(reverbTailRemaining_, reverbTailTotal_);
                        }
                    }
                }
            }
        }

        // Automatic level by layer count: one layer full, two about
        // 70 percent each, four about 50 percent each. Smoothed over
        // about 20 ms so level changes do not click. Live dry playing
        // stays full level; loops, tail feed and wet take the gain.
        {
            int sounding = 0;
            for (const auto& layer : layers_)
                if (layer.active && layer.state != 0) ++sounding;
            const float target = sounding <= 1
                ? 1.0f
                : 1.0f / ltExp(0.5f * (sounding == 2 ? 0.69314718f
                                        : sounding == 3 ? 1.09861229f
                                        : sounding == 4 ? 1.38629436f
                                        : sounding <= 6 ? 1.79175947f
                                        : sounding <= 8 ? 2.07944154f
                                                        : 2.77258872f));
            layerGain_ += (target - layerGain_) *
                          (1.0f / (0.020f * sampleRate_));
        }
        const float wetFeed = dry + (layerSum + tailFeed) * layerGain_;
        float delayOut = 0.0f;
        float reverbOut = 0.0f;
        if (params_.delayOn && params_.delayTailMs > 0.0f)
            delayOut = processDelay(wetFeed);
        if (params_.reverbOn && params_.reverbTailMs > 0.0f)
            reverbOut = processReverb(wetFeed);

        {
            // Fixed safety margin before the limiter: loops and wet
            // sit at 80 percent and wet at 45 percent, live dry
            // stays full, so stacked
            // peaks keep headroom instead of hitting full scale.
            float mixed = dry + 0.80f * layerSum * layerGain_ +
                          0.45f * (delayOut + reverbOut) * loopGain;
            mixed = sanitize(mixed);
            // Soft limiter with safety margin: below 0.7 unchanged,
            // peaks rounded toward a 0.92 ceiling, never full scale,
            // so stacked layers keep headroom instead of clipping.
            const float ax = ltFabs(mixed);
            if (ax > 0.7f) {
                const float z = (ax - 0.7f) / 0.22f;
                const float e = ltExp(2.0f * ltMin(z, 4.0f));
                const float th = (e - 1.0f) / (e + 1.0f);
                mixed = (mixed < 0.0f ? -1.0f : 1.0f) * (0.7f + 0.22f * th);
            }
            out[i] = mixed;
        }
        ++sampleClock_;
    }
}

}  // namespace loop_tail
