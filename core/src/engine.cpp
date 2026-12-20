#include "../include/loop_tail/engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace loop_tail {
namespace {

float clampf(float v, float lo, float hi) { return std::min(hi, std::max(lo, v)); }

float dbToGain(float db) { return std::pow(10.0f, db / 20.0f); }

std::int16_t toPool(float v) {
    return static_cast<std::int16_t>(clampf(v, -1.0f, 1.0f) * 32767.0f);
}
float fromPool(std::int16_t v) { return static_cast<float>(v) / 32767.0f; }

// Feedback gain so a recirculating line decays about 60 dB in tailSeconds,
// given one recirculation every periodSeconds.
float decayGain(float periodSeconds, float tailSeconds) {
    if (tailSeconds <= 0.001f) return 0.0f;
    float g = std::pow(10.0f, -3.0f * periodSeconds / tailSeconds);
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

bool Engine::init(float sampleRate, std::int16_t* pool, float poolSeconds) {
    if (sampleRate < 8000.0f || pool == nullptr || poolSeconds < 0.5f) return false;
    sampleRate_ = sampleRate;
    pool_ = pool;
    poolSamples_ = static_cast<std::size_t>(poolSeconds * sampleRate);
    std::memset(pool_, 0, poolSamples_ * sizeof(std::int16_t));
    regionCount_ = 1;
    regions_[0] = {0, poolSamples_, false};
    for (auto& layer : layers_) layer = Layer{};
    envelope_ = 0.0f;
    armed_ = true;
    preWrite_ = 0;
    std::memset(preBuffer_, 0, sizeof(preBuffer_));
    sampleClock_ = 0;

    delayCapacity_ = std::min(kDelayMaxSamples,
                               static_cast<int>(sampleRate_ * 1.05f));
    delayLine_ = delayStorage_;
    std::memset(delayStorage_, 0, sizeof(delayStorage_));
    delayWrite_ = 0;
    delayReadPos_ = 0.0f;
    delayFilterState_ = 0.0f;
    delayTailRemaining_ = 0.0f;
    pitchRatio_ = 1.0f;
    wobblePhase_ = 0.0f;

    std::memset(reverbStorage_, 0, sizeof(reverbStorage_));
    std::memset(shimmerBuf_, 0, sizeof(shimmerBuf_));
    shimmerWrite_ = 0;
    shimmerRead_ = 0.0f;
    shimmerState_ = 0.0f;
    cloudRamp_ = 0.0f;
    reverbTailRemaining_ = 0.0f;
    retuneReverb();
    return true;
}

void Engine::setParams(const Params& p) {
    Params q = p;
    q.recordTimeSeconds = clampf(q.recordTimeSeconds, 0.5f, 8.0f);
    q.loopCount = std::min(16, std::max(1, q.loopCount));
    q.thresholdDb = clampf(q.thresholdDb, -60.0f, -6.0f);
    q.loopLevelPercent = clampf(q.loopLevelPercent, 0.0f, 100.0f);
    q.delayTimeMs = clampf(q.delayTimeMs, 20.0f, 1000.0f);
    q.delayTailMs = clampf(q.delayTailMs, 0.0f, 3000.0f);
    TailRange range = reverbTailRange(q.reverbType);
    q.reverbTailMs = clampf(q.reverbTailMs, range.minMs, range.maxMs);
    bool typeChanged = q.reverbType != params_.reverbType;
    params_ = q;
    if (typeChanged) retuneReverb();
}

int Engine::activeLayers() const {
    int n = 0;
    for (const auto& layer : layers_) if (layer.active) ++n;
    return n;
}

int Engine::maxLayers() const {
    float poolSeconds = static_cast<float>(poolSamples_) / sampleRate_;
    int n = static_cast<int>(poolSeconds / params_.recordTimeSeconds);
    return std::min(kMaxLayers, std::max(1, n));
}

bool Engine::allocRegion(std::size_t samples, std::size_t& offset,
                         std::size_t& capacity) {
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

void Engine::freeRegion(std::size_t offset) {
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
    std::size_t want = static_cast<std::size_t>(
        params_.recordTimeSeconds * sampleRate_);
    std::size_t offset = 0, capacity = 0;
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
            int pre = std::min<int>(kPreBufferSamples,
                                    static_cast<int>(sampleRate_ * 0.05f));
            pre = std::min(pre, static_cast<int>(capacity));
            for (int i = 0; i < pre; ++i) {
                int idx = (preWrite_ - pre + i) & (kPreBufferSamples - 1);
                pool_[offset + i] = toPool(preBuffer_[idx]);
            }
            layer.length = static_cast<std::size_t>(pre);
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
    switch (params_.reverbType) {
        case ReverbType::Room:    scale = 0.55f; break;
        case ReverbType::Hall:    scale = 1.0f;  break;
        case ReverbType::Plate:   scale = 0.85f; break;
        case ReverbType::Spring:  scale = 0.45f; break;
        case ReverbType::Cloud:   scale = 1.6f;  break;
        case ReverbType::Shimmer: scale = 1.3f;  break;
    }
    float rateScale = sampleRate_ / 44100.0f;
    std::size_t at = 0;
    for (int i = 0; i < kCombs; ++i) {
        int size = std::max(16, static_cast<int>(kCombBase[i] * scale * rateScale));
        size = std::min(size, 8192);
        combs_[i] = {reverbStorage_ + at, size, 0, 0.0f};
        at += static_cast<std::size_t>(size);
    }
    for (int i = 0; i < kAllpasses; ++i) {
        int size = std::max(8, static_cast<int>(kAllpassBase[i] * scale * rateScale));
        size = std::min(size, 4096);
        allpasses_[i] = {reverbStorage_ + at, size, 0};
        at += static_cast<std::size_t>(size);
    }
    std::memset(reverbStorage_, 0, sizeof(reverbStorage_));
    cloudRamp_ = 0.0f;
}

float Engine::processDelay(float input) {
    float delaySamples = params_.delayTimeMs * 0.001f * sampleRate_;
    delaySamples = clampf(delaySamples, 1.0f,
                          static_cast<float>(delayCapacity_ - 2));
    float readPos = static_cast<float>(delayWrite_) - delaySamples;
    if (params_.delayCharacter == DelayCharacter::Analog) {
        wobblePhase_ += 2.0f * 3.14159265f * 0.6f / sampleRate_;
        if (wobblePhase_ > 2.0f * 3.14159265f) wobblePhase_ -= 2.0f * 3.14159265f;
        readPos += std::sin(wobblePhase_) * 0.0015f * sampleRate_;
    }
    while (readPos < 0.0f) readPos += static_cast<float>(delayCapacity_);
    int i0 = static_cast<int>(readPos) % delayCapacity_;
    int i1 = (i0 + 1) % delayCapacity_;
    float frac = readPos - std::floor(readPos);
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
        case DelayCharacter::Pitch: {
            // Read the recirculating signal at a stepped rate: pitch and
            // speed move together, one step further each repeat.
            float step = params_.pitchUp ? 1.0594631f : 0.9438743f;
            float period = delaySamples;
            float phase = std::fmod(static_cast<float>(sampleClock_), period);
            if (phase < 1.0f) pitchRatio_ = clampf(pitchRatio_ * step, 0.25f, 4.0f);
            delayReadPos_ += pitchRatio_;
            while (delayReadPos_ >= static_cast<float>(delayCapacity_))
                delayReadPos_ -= static_cast<float>(delayCapacity_);
            int p0 = static_cast<int>(delayReadPos_) % delayCapacity_;
            int p1 = (p0 + 1) % delayCapacity_;
            float pf = delayReadPos_ - std::floor(delayReadPos_);
            recirc = delayLine_[p0] * (1.0f - pf) + delayLine_[p1] * pf;
            break;
        }
        case DelayCharacter::Clean:
            break;
    }
    if (params_.delayCharacter != DelayCharacter::Pitch) pitchRatio_ = 1.0f;

    float write = input + feedback * recirc;
    write = clampf(write, -2.0f, 2.0f);
    delayLine_[delayWrite_] = write;
    delayWrite_ = (delayWrite_ + 1) % delayCapacity_;

    float envelope = 1.0f;
    if (delayTailRemaining_ > 0.0f) {
        envelope = clampf(delayTailRemaining_ / delayTailTotal_, 0.0f, 1.0f);
        delayTailRemaining_ -= 1.0f;
    } else if (input == 0.0f) {
        envelope = 0.0f;
    }
    return delayed * envelope;
}

float Engine::processReverb(float input) {
    float tailSeconds = params_.reverbTailMs * 0.001f;
    float damp = 0.5f;
    float wetGain = 0.33f;
    switch (params_.reverbType) {
        case ReverbType::Room:    damp = 0.65f; wetGain = 0.28f; break;
        case ReverbType::Hall:    damp = 0.5f;  wetGain = 0.33f; break;
        case ReverbType::Plate:   damp = 0.25f; wetGain = 0.36f; break;
        case ReverbType::Spring:  damp = 0.35f; wetGain = 0.30f; break;
        case ReverbType::Cloud:   damp = 0.7f;  wetGain = 0.40f; break;
        case ReverbType::Shimmer: damp = 0.45f; wetGain = 0.38f; break;
    }

    float feed = input;
    if (params_.reverbType == ReverbType::Cloud) {
        // Slow diffuse attack: input ramps in over about half a second.
        cloudRamp_ = std::min(1.0f, cloudRamp_ + 1.0f / (0.5f * sampleRate_));
        feed *= cloudRamp_;
    } else {
        cloudRamp_ = 0.0f;
    }
    if (params_.reverbType == ReverbType::Shimmer) {
        // Octave-up glow: recirculate a pitch-doubled copy of the wash.
        shimmerBuf_[shimmerWrite_] = shimmerState_;
        shimmerWrite_ = (shimmerWrite_ + 1) & 4095;
        shimmerRead_ += 2.0f;
        while (shimmerRead_ >= 4096.0f) shimmerRead_ -= 4096.0f;
        int p0 = static_cast<int>(shimmerRead_) & 4095;
        int p1 = (p0 + 1) & 4095;
        float pf = shimmerRead_ - std::floor(shimmerRead_);
        float up = shimmerBuf_[p0] * (1.0f - pf) + shimmerBuf_[p1] * pf;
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
    if (params_.reverbType == ReverbType::Spring) {
        // Amp-tank drip: a second short allpass pass with brighter damping
        // is approximated by emphasizing the early wash.
        wet *= 1.15f;
    }
    shimmerState_ = wet;

    float envelope = 1.0f;
    if (reverbTailRemaining_ > 0.0f) {
        envelope = clampf(reverbTailRemaining_ / reverbTailTotal_, 0.0f, 1.0f);
        reverbTailRemaining_ -= 1.0f;
    } else if (input == 0.0f) {
        envelope = 0.0f;
    }
    return wet * wetGain * envelope;
}

void Engine::process(const float* in, float* out, int n) {
    const float threshold = dbToGain(params_.thresholdDb);
    const float loopGain = params_.loopLevelPercent * 0.01f;
    const float envAttack = 1.0f - std::exp(-1.0f / (0.001f * sampleRate_));
    const float envRelease = 1.0f - std::exp(-1.0f / (0.050f * sampleRate_));
    const int autoGapSamples = static_cast<int>(0.150f * sampleRate_);
    const std::size_t autoMinSamples =
        static_cast<std::size_t>(0.2f * sampleRate_);
    const float edgeFade = std::max(1.0f, 0.002f * sampleRate_);

    for (int i = 0; i < n; ++i) {
        float dry = in[i];
        preBuffer_[preWrite_] = dry;
        preWrite_ = (preWrite_ + 1) & (kPreBufferSamples - 1);

        float level = std::fabs(dry);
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
                tailFeed += fromPool(pool_[layer.poolOffset + layer.pos]) * loopGain;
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
                            longestTailMs = std::max(longestTailMs, params_.delayTailMs);
                        if (params_.reverbOn)
                            longestTailMs = std::max(longestTailMs, params_.reverbTailMs);
                        if (longestTailMs > 0.0f) {
                            layer.state = 3;
                            layer.pos = 0;
                            std::size_t tailSamples = static_cast<std::size_t>(
                                longestTailMs * 0.001f * sampleRate_);
                            layer.feedRemaining =
                                std::min(layer.length, tailSamples);
                        } else {
                            freeRegion(layer.poolOffset);
                            layer.active = false;
                        }
                        if (params_.delayOn && params_.delayTailMs > 0.0f) {
                            delayTailTotal_ =
                                params_.delayTailMs * 0.001f * sampleRate_;
                            delayTailRemaining_ =
                                std::max(delayTailRemaining_, delayTailTotal_);
                        }
                        if (params_.reverbOn && params_.reverbTailMs > 0.0f) {
                            reverbTailTotal_ =
                                params_.reverbTailMs * 0.001f * sampleRate_;
                            reverbTailRemaining_ =
                                std::max(reverbTailRemaining_, reverbTailTotal_);
                        }
                    }
                }
            }
        }

        float delayOut = 0.0f;
        float reverbOut = 0.0f;
        if (params_.delayOn && params_.delayTailMs > 0.0f)
            delayOut = processDelay(tailFeed);
        if (params_.reverbOn && params_.reverbTailMs > 0.0f)
            reverbOut = processReverb(tailFeed);

        out[i] = dry + layerSum + (delayOut + reverbOut) * loopGain;
        ++sampleClock_;
    }
}

}  // namespace loop_tail
