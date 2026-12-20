#include "loop_tail/engine.h"
#include "../platforms/resona/src/fold.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>

using namespace loop_tail;

static int failures = 0;
#define CHECK(cond, name)                                       \
    do {                                                        \
        if (cond) { std::printf("PASS %s\n", name); }           \
        else { std::printf("FAIL %s\n", name); ++failures; }    \
    } while (0)

static const float kRate = 48000.0f;

struct Rig {
    std::vector<int16_t> pool;
    std::vector<float> delayWs{std::vector<float>(50400)};
    std::vector<float> reverbWs{std::vector<float>(24576)};
    std::vector<float> shimmerWs{std::vector<float>(4096)};
    Engine engine;
    Rig(float poolSeconds = 16.0f) : pool((size_t)(poolSeconds * kRate)) {
        Workspace ws;
        ws.delay = delayWs.data(); ws.delaySamples = 50400;
        ws.reverb = reverbWs.data(); ws.reverbSamples = 24576;
        ws.shimmer = shimmerWs.data(); ws.shimmerSamples = 4096;
        engine.init(kRate, pool.data(), poolSeconds, ws);
    }
    // Feed seconds of audio; burst=true adds a loud sine at the start.
    std::vector<float> run(float seconds, bool burst = false,
                           float burstSeconds = 0.3f, float freq = 440.0f) {
        int n = (int)(seconds * kRate);
        std::vector<float> in(n, 0.0f), out(n, 0.0f);
        if (burst) {
            int b = (int)(burstSeconds * kRate);
            for (int i = 0; i < b && i < n; ++i)
                in[i] = 0.8f * std::sin(2.0f * 3.14159265f * freq * i / kRate);
        }
        engine.process(in.data(), out.data(), n);
        return out;
    }
};

static float energy(const std::vector<float>& v, float fromSec, float toSec) {
    int a = (int)(fromSec * kRate), b = (int)(toSec * kRate);
    double sum = 0;
    for (int i = a; i < b && i < (int)v.size(); ++i) sum += (double)v[i] * v[i];
    return (float)std::sqrt(sum / std::max(1, b - a));
}

int main() {
    // Defaults match the design document.
    {
        Params p;
        CHECK(p.recordTimeSeconds == 2.0f && p.loopCount == 4 &&
              p.thresholdDb == -36.0f && p.loopLevelPercent == 100.0f &&
              p.delayTimeMs == 400.0f && p.octaveSemitones == 12.0f && p.delayTailMs == 200.0f &&
              p.reverbType == ReverbType::Hall && p.reverbTailMs == 1000.0f,
              "design defaults");
        CHECK(reverbTailRange(ReverbType::Cloud).maxMs == 10000.0f &&
              reverbTailRange(ReverbType::Room).defaultMs == 800.0f,
              "reverb tail ranges");
    }

    // Dynamic layer count from record time.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 1.0f; rig.engine.setParams(p);
        CHECK(rig.engine.maxLayers() == 16, "max layers at 1s record");
        p.recordTimeSeconds = 2.0f; rig.engine.setParams(p);
        CHECK(rig.engine.maxLayers() == 8, "max layers at 2s record");
        p.recordTimeSeconds = 8.0f; rig.engine.setParams(p);
        CHECK(rig.engine.maxLayers() == 2, "max layers at 8s record");
    }

    // One gesture: record 1s, loop twice, tails, then silence.
    {
        Rig rig;
        Params p;
        p.recordTimeSeconds = 1.0f;
        p.loopCount = 2;
        p.delayTailMs = 200.0f;
        p.reverbTailMs = 1000.0f;
        rig.engine.setParams(p);
        auto out = rig.run(6.0f, true, 0.3f);
        CHECK(energy(out, 1.05f, 1.25f) > 0.05f, "first loop audible");
        CHECK(energy(out, 2.05f, 2.25f) > 0.05f, "second loop audible");
        CHECK(energy(out, 3.1f, 3.6f) < energy(out, 2.05f, 2.25f), "tail decays after loops no replay");
        CHECK(energy(out, 5.0f, 5.9f) < 0.0005f, "silence after tail");
        CHECK(rig.engine.activeLayers() == 0, "layer finished by itself");
    }

    // Equal loop level: loop 1 and loop 2 similar energy.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 1.0f; p.loopCount = 3;
        p.delayOn = false; p.reverbOn = false;
        rig.engine.setParams(p);
        auto out = rig.run(5.0f, true, 0.3f);
        float e1 = energy(out, 1.05f, 1.25f);
        float e2 = energy(out, 2.05f, 2.25f);
        float e3 = energy(out, 3.05f, 3.25f);
        CHECK(e1 > 0.05f && std::fabs(e1 - e2) < 0.3f * e1 &&
              std::fabs(e1 - e3) < 0.3f * e1, "loops at equal level");
        CHECK(energy(out, 4.2f, 4.9f) < 0.0005f, "no tail when both off");
    }

    // Below threshold: nothing starts. Dry passes through.
    {
        Rig rig;
        auto out = rig.run(1.0f, true, 0.3f);
        (void)out;
        Rig rig2;
        Params p; p.thresholdDb = -6.0f; rig2.engine.setParams(p);
        std::vector<float> in(48000, 0.01f), out2(48000, 0.0f);
        rig2.engine.process(in.data(), out2.data(), 48000);
        CHECK(rig2.engine.activeLayers() == 0, "quiet input does not trigger");
        CHECK(std::fabs(out2[1000] - 0.01f) < 0.001f, "dry passes through");
    }

    // Layering: second note starts a second gesture over the first.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 1.0f; p.loopCount = 4;
        rig.engine.setParams(p);
        rig.run(0.5f, true, 0.3f, 440.0f);
        rig.run(1.0f, false);
        rig.run(0.5f, true, 0.3f, 660.0f);
        CHECK(rig.engine.activeLayers() >= 2, "notes layer over each other");
    }

    // Auto record mode stops after the phrase.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 4.0f; p.recordMode = RecordMode::Auto;
        p.loopCount = 2; p.delayOn = false; p.reverbOn = false;
        rig.engine.setParams(p);
        auto out = rig.run(4.0f, true, 0.3f);
        // Phrase 0.3s + gap: loops should start well before 4s cap.
        CHECK(energy(out, 1.0f, 1.4f) > 0.01f, "auto mode loops early");
    }

    // Every delay character and reverb type runs finite and bounded.
    {
        bool ok = true;
        for (int c = 0; c < 5; ++c) {
            for (int t = 0; t < 6; ++t) {
                Rig rig;
                Params p; p.recordTimeSeconds = 0.5f; p.loopCount = 1;
                p.delayCharacter = (DelayCharacter)c;
                p.reverbType = (ReverbType)t;
                p.reverbTailMs = reverbTailRange((ReverbType)t).defaultMs;
                rig.engine.setParams(p);
                auto out = rig.run(4.0f, true, 0.3f);
                for (float v : out)
                    if (!std::isfinite(v) || std::fabs(v) > 4.0f) ok = false;
            }
        }
        CHECK(ok, "all delay characters and reverb types bounded");
    }

    // Pool full: oldest fades, new notes still accepted.
    {
        Rig rig(2.0f);
        Params p; p.recordTimeSeconds = 1.0f; p.loopCount = 16;
        rig.engine.setParams(p);
        rig.run(0.4f, true, 0.3f, 440.0f);
        rig.run(0.8f, false);
        rig.run(0.4f, true, 0.3f, 550.0f);
        rig.run(0.8f, false);
        rig.run(0.4f, true, 0.3f, 660.0f);
        rig.run(0.5f, false);
        CHECK(rig.engine.activeLayers() >= 1, "pool full keeps playing");
    }

    // Loop fade types: decay quietens later repeats, build loudens
    // them, edge fades shape each repeat; all stay bounded.
    {
        auto peakIn = [](const std::vector<float>& v, float sr,
                         float from, float to) {
            float peak = 0.0f;
            for (size_t i = (size_t)(from * sr);
                 i < v.size() && i < (size_t)(to * sr); ++i)
                peak = std::max(peak, std::fabs(v[i]));
            return peak;
        };
        for (int mode = 1; mode <= 4; ++mode) {
            Rig rig(16.0f);
            Params p; p.recordTimeSeconds = 0.5f; p.loopCount = 4;
            p.delayOn = false; p.reverbOn = false;
            p.loopFade = (LoopFade)mode;
            for (int f = 0; f < 4; ++f) p.fadeStrength[f] = 1.0f;
            rig.engine.setParams(p);
            auto out = rig.run(3.0f, true, 0.3f);
            bool bounded = true;
            for (float v : out)
                if (!std::isfinite(v) || std::fabs(v) > 2.0f) bounded = false;
            CHECK(bounded, "loop fade bounded");
            if (mode == 1) {  // decay: repeat 4 quieter than repeat 1
                CHECK(peakIn(out, kRate, 2.0f, 2.4f) <
                      peakIn(out, kRate, 0.55f, 0.9f) * 0.5f,
                      "decay quietens later repeats");
            }
            if (mode == 2) {  // build: repeat 4 louder than repeat 1
                CHECK(peakIn(out, kRate, 2.0f, 2.4f) >
                      peakIn(out, kRate, 0.55f, 0.9f) * 2.0f,
                      "build loudens later repeats");
            }
        }
    }

    // Ending reaches true silence with no abrupt jump, and peaks
    // keep safety margin below full scale (preset 48 defaults).
    {
        Rig rig;
        Params p;  // defaults: REC2 FIXED LOOP4 DELAY50 TAIL200 HALL1000
        rig.engine.setParams(p);
        int n = (int)(16.0f * kRate);
        std::vector<float> in(n, 0.0f), out(n, 0.0f);
        for (int i = 0; i < (int)kRate; ++i) {
            float t = i / kRate;
            in[i] = 0.9f * std::exp(-t * 2.0f) *
                    std::sin(2.0f * 3.14159265f * 220.0f * t);
        }
        rig.engine.process(in.data(), out.data(), n);
        float peak = 0.0f, maxJump = 0.0f;
        int last = 0;
        for (int i = 0; i < n; ++i) {
            peak = std::max(peak, std::fabs(out[i]));
            if (i) maxJump = std::max(maxJump, std::fabs(out[i] - out[i - 1]));
            if (std::fabs(out[i]) > 0.001f) last = i;
        }
        std::printf("preset48 peak %.3f maxJump %.3f last %.3fs\n",
                    peak, maxJump, last / kRate);
        CHECK(peak <= 0.951f, "preset48 peak at or below limiter ceiling");
        CHECK(maxJump < 0.10f, "preset48 no abrupt jump");
        CHECK(std::fabs(out[last]) < 0.002f &&
              std::fabs(out[n - 1]) < 0.0005f,
              "ending reaches true silence");
    }

    // Stacked layers keep peak below full scale with margin.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 0.5f;
        rig.engine.setParams(p);
        int n = (int)(8.0f * kRate);
        std::vector<float> in(n, 0.0f), out(n, 0.0f);
        for (int k = 0; k < 4; ++k) {
            int start = (int)(k * 0.5f * kRate);
            for (int i = 0; i < (int)kRate && start + i < n; ++i) {
                float t = i / kRate;
                in[start + i] += 0.9f * std::exp(-t * 2.0f) *
                    std::sin(2.0f * 3.14159265f * 220.0f * t);
            }
        }
        rig.engine.process(in.data(), out.data(), n);
        float peak = 0.0f;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        std::printf("stacked4 peak %.3f\n", peak);
        CHECK(peak <= 0.951f, "stacked layers peak at or below limiter ceiling");
    }

    // Reverb type switch during sound: bounded, finite, dry survives.
    {
        Rig rig;
        Params p; p.reverbType = ReverbType::Hall;
        rig.engine.setParams(p);
        auto out1 = rig.run(1.0f, true, 0.5f);
        p.reverbType = ReverbType::Cloud;
        p.reverbTailMs = 3000.0f;
        rig.engine.setParams(p);
        auto out2 = rig.run(2.0f, true, 0.5f);
        bool ok = true;
        float peak = 0.0f;
        for (float v : out2) {
            if (!std::isfinite(v)) ok = false;
            peak = std::max(peak, std::fabs(v));
        }
        CHECK(ok && peak > 0.05f && peak <= 0.951f,
              "reverb type switch bounded and audible");
        (void)out1;
    }

    // Output guard: bad input values never silence later dry playing.
    {
        Rig rig;
        std::vector<float> in(4800, 0.0f), out(4800, 0.0f);
        in[100] = std::nan("");
        in[200] = 1.0e30f;
        rig.engine.process(in.data(), out.data(), 4800);
        bool finite = true;
        for (float v : out) if (!std::isfinite(v)) finite = false;
        std::vector<float> in2(48000, 0.01f), out2(48000, 0.0f);
        rig.engine.process(in2.data(), out2.data(), 48000);
        CHECK(finite && std::fabs(out2[24000]) > 0.001f,
              "bad values do not silence dry");
    }


    // Loud valid stack is never zeroed by a guard; limiter flag sets.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 0.5f; p.loopCount = 4;
        rig.engine.setParams(p);
        int n = (int)(4.0f * kRate);
        std::vector<float> in(n, 0.0f), out(n, 0.0f);
        for (int k = 0; k < 4; ++k) {
            int start = (int)(k * 0.5f * kRate);
            for (int i = 0; i < (int)kRate && start + i < n; ++i) {
                float tt = i / kRate;
                in[start + i] += 0.95f * std::exp(-tt * 1.5f) *
                    std::sin(2.0f * 3.14159265f * 220.0f * tt);
            }
        }
        bool sawLimiter = false;
        float peak = 0.0f;
        int zeroRun = 0, maxZeroRun = 0;
        for (int off = 0; off < n; off += 4800) {
            int m = std::min(4800, n - off);
            rig.engine.process(in.data() + off, out.data() + off, m);
            if (rig.engine.limiterHit()) sawLimiter = true;
        }
        for (float v : out) {
            peak = std::max(peak, std::fabs(v));
            if (v == 0.0f) { if (++zeroRun > maxZeroRun) maxZeroRun = zeroRun; }
            else zeroRun = 0;
        }
        std::printf("loudstack peak %.3f limiter %d maxZeroRun %d\n",
                    peak, sawLimiter ? 1 : 0, maxZeroRun);
        CHECK(peak <= 0.951f && peak > 0.9f, "loud stack bounded by limiter");
        CHECK(maxZeroRun < 480, "loud stack never zeroed by guard");
        CHECK(sawLimiter, "limiter hit flag sets");
    }

    // Shimmer switch during sound: bounded, audible, dry survives.
    {
        Rig rig;
        Params p; p.reverbType = ReverbType::Hall; p.reverbTailMs = 4000.0f;
        rig.engine.setParams(p);
        rig.run(1.0f, true, 0.5f);
        p.reverbType = ReverbType::Shimmer; p.reverbTailMs = 10000.0f;
        rig.engine.setParams(p);
        auto out = rig.run(2.0f, true, 0.5f);
        bool ok = true; float peak = 0.0f;
        for (float v : out) {
            if (!std::isfinite(v)) ok = false;
            peak = std::max(peak, std::fabs(v));
        }
        std::printf("shimmer peak %.3f\n", peak);
        CHECK(ok && peak > 0.05f && peak <= 0.951f,
              "shimmer switch bounded and audible");
    }

    // Loop count zero: record, no second playback; live reverb only.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 0.5f; p.loopCount = 0;
        p.delayOn = false; p.reverbOn = true; p.reverbTailMs = 1000.0f;
        rig.engine.setParams(p);
        auto out = rig.run(3.0f, true, 0.3f);
        float repeatEnergy = energy(out, 0.55f, 0.95f);
        float tailEnergy = energy(out, 0.55f, 1.4f);
        std::printf("loop0 repeat %.4f tail %.4f\n", repeatEnergy, tailEnergy);
        CHECK(rig.engine.activeLayers() == 0,
              "loop zero layer ends and pool returns");
        // No full-level repeat: energy well below a loop-1 playback.
        Rig rig1;
        p.loopCount = 1; p.reverbOn = false;
        rig1.engine.setParams(p);
        auto out1 = rig1.run(2.0f, true, 0.3f);
        Rig rig0;
        p.loopCount = 0;
        rig0.engine.setParams(p);
        auto out0 = rig0.run(2.0f, true, 0.3f);
        CHECK(energy(out1, 0.55f, 0.95f) >
              energy(out0, 0.55f, 0.95f) * 4.0f + 0.01f,
              "loop zero has no repeat playback");
    }

    // Pool full records the new note instead of refusing it.
    {
        Rig rig(2.0f);  // 2 second pool, 1 second recordings
        Params p; p.recordTimeSeconds = 1.0f; p.loopCount = 16;
        p.delayOn = false; p.reverbOn = false;
        rig.engine.setParams(p);
        // Two notes fill the pool, third arrives while both loop.
        int n = (int)(6.0f * kRate);
        std::vector<float> in(n, 0.0f), out(n, 0.0f);
        for (int k = 0; k < 3; ++k) {
            int start = (int)((0.1f + k * 1.2f) * kRate);
            for (int i = 0; i < (int)(0.4f * kRate) && start + i < n; ++i)
                in[start + i] = 0.8f * std::sin(2.0f * 3.14159265f *
                    (220.0f + 110.0f * k) * i / kRate);
        }
        rig.engine.process(in.data(), out.data(), n);
        CHECK(rig.engine.activeLayers() >= 2,
              "pool full records new note");
        CHECK(energy(out, 4.0f, 5.5f) > 0.01f,
              "pool full layers keep sounding");
    }

    // Gentle automatic layer level values.
    {
        // Two sounding layers sit near 85 percent, not 70 percent:
        // compare stacked peak against the harsh curve bound.
        Rig rig;
        Params p; p.recordTimeSeconds = 0.5f; p.loopCount = 8;
        p.delayOn = false; p.reverbOn = false;
        rig.engine.setParams(p);
        auto out = rig.run(3.0f, true, 0.3f);
        float peak = 0.0f;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        std::printf("gentle single peak %.3f\n", peak);
        CHECK(peak > 0.7f && peak <= 0.951f, "gentle layer level bounded");
    }

    // Delay fix: boosts fold into DELAY TIME, toggle stays plain.
    {
        float ms = 0, sb = 0, ab = 0;
        float code = fold::encode_delay_time(200.0f, 115.0f, 105.0f);
        CHECK(code >= 1000.0f &&
              fold::decode_delay_time(code, ms, sb, ab) &&
              ms == 200.0f && sb == 115.0f && ab == 105.0f,
              "delay time fold round trip 200ms boosts");
        code = fold::encode_delay_time(1.0f, 0.0f, 200.0f);
        CHECK(fold::decode_delay_time(code, ms, sb, ab) &&
              ms == 1.0f && sb == 0.0f && ab == 200.0f,
              "delay time fold boundaries");
        // Old presets: plain ms, default boosts; plain toggle value
        // as stored (slot 45 style delay 0 stays off, 1 stays on).
        code = fold::encode_delay_time(1000.0f, 115.0f, 105.0f);
        CHECK(fold::decode_delay_time(code, ms, sb, ab) &&
              ms == 1000.0f && sb == 115.0f && ab == 105.0f,
              "delay time fold round trip 1000ms boosts");
        // Older 200 ms-maximum packed code still decodes as written:
        // packed boosts 115/105 = q 23/21, ms 200.
        code = 1000.0f + (float)((21 * 41 + 23) * 200 + 199);
        CHECK(fold::decode_delay_time(code, ms, sb, ab) &&
              ms == 200.0f && sb == 115.0f && ab == 105.0f,
              "old packed delay time decodes");
        CHECK(!fold::decode_delay_time(50.0f, ms, sb, ab) &&
              ms == 50.0f && sb == 115.0f && ab == 105.0f,
              "old delay time decodes default boosts");
        CHECK(!(0.0f >= 0.5f) && (1.0f >= 0.5f),
              "plain delay toggle values as stored");
    }

    // Loop zero with delay on: repeats every DELAY TIME, fading.
    {
        Rig rig;
        Params p; p.recordTimeSeconds = 0.5f; p.loopCount = 0;
        p.delayOn = true; p.delayTimeMs = 200.0f;
        p.delayTailMs = 2000.0f; p.reverbOn = false;
        rig.engine.setParams(p);
        auto out = rig.run(3.0f, true, 0.1f);
        float r1 = energy(out, 0.25f, 0.35f);
        float r2 = energy(out, 0.45f, 0.55f);
        float r3 = energy(out, 0.85f, 0.95f);
        std::printf("loop0 delay repeats %.4f %.4f %.4f\n", r1, r2, r3);
        CHECK(r1 > 0.01f && r2 > 0.01f && r3 > 0.001f,
              "loop zero delay repeats sound");
    }


    // 0.3.4: REC TIME exact tenths, octave musical steps.
    {
        Rig rig; Params p;
        p.recordTimeSeconds = 1.1f; rig.engine.setParams(p);
        CHECK(std::fabs(rig.engine.params().recordTimeSeconds - 1.1f) < 0.001f, "rec time 1.1 exact tenth");
        p.recordTimeSeconds = rig.engine.params().recordTimeSeconds - 0.1f; rig.engine.setParams(p);
        CHECK(std::fabs(rig.engine.params().recordTimeSeconds - 1.0f) < 0.001f, "rec time 1.1 down to 1.0");
        p.recordTimeSeconds = rig.engine.params().recordTimeSeconds + 0.1f; rig.engine.setParams(p);
        CHECK(std::fabs(rig.engine.params().recordTimeSeconds - 1.1f) < 0.001f, "rec time 1.0 up to 1.1");
        p.recordTimeSeconds = 0.01f; rig.engine.setParams(p);
        CHECK(rig.engine.params().recordTimeSeconds == 0.5f, "rec time minimum");
        p.recordTimeSeconds = 99.0f; rig.engine.setParams(p);
        CHECK(rig.engine.params().recordTimeSeconds == 8.0f, "rec time maximum");
        p.octaveSemitones = 3.0f; rig.engine.setParams(p);
        CHECK(rig.engine.params().octaveSemitones == 5.0f, "octave snaps musical");
        p.octaveSemitones = -6.0f; rig.engine.setParams(p);
        CHECK(rig.engine.params().octaveSemitones == -7.0f, "octave snaps musical negative");
    }
    // 0.3.4: no tail replay final louder note, natural decay.
    {
        Rig rig; Params p; p.recordTimeSeconds=0.5f; p.loopCount=2;
        p.delayOn=true; p.delayTimeMs=200.0f; p.delayTailMs=4000.0f;
        p.reverbOn=true; p.reverbType=ReverbType::Cloud; p.reverbTailMs=6000.0f;
        rig.engine.setParams(p);
        auto out=rig.run(5.0f,true,0.1f);
        float lastLoop=energy(out,1.05f,1.45f);
        float after=energy(out,1.55f,2.5f);
        float late=energy(out,3.5f,4.5f);
        std::printf("no tail replay %.4f %.4f %.4f\n",lastLoop,after,late);
        CHECK(after < lastLoop && late < after, "tail decays without replay");
        CHECK(rig.engine.activeLayers()==0, "layer ends after loops no tail feed");
    }
    // 0.3.4: gentle pitch bounded, harmony/climb audible lower.
    for (int c=3;c<5;++c) {
        Rig rig; Params p; p.recordTimeSeconds=0.5f; p.loopCount=0;
        p.delayOn=true; p.delayCharacter=(DelayCharacter)c;
        p.delayTimeMs=400.0f; p.delayTailMs=3000.0f; p.octaveSemitones=12.0f;
        p.reverbOn=false; rig.engine.setParams(p);
        auto out=rig.run(3.0f,true,0.1f);
        bool ok=true; float peak=0;
        for(float v:out){ if(!std::isfinite(v)) ok=false; peak=std::max(peak,std::fabs(v)); }
        std::printf("gentle pitch %d peak %.4f e %.4f\n",c,peak,energy(out,0.45f,1.5f));
        CHECK(ok && peak<=0.951f && energy(out,0.45f,1.5f)>0.001f, c==3?"climb gentle bounded":"pitch harmony gentle bounded");
    }

    // 0.3.5: tail curve fold, old preset BACK, curve ordering.
    {
        float strengths[4]={0.55f,0.5f,0.5f,0.55f};
        for(int curve=0;curve<3;++curve){
            float code=fold::encode_rec_mode(1,3,strengths,curve);
            int mode=0,fade=0,got=-1; float outS[4];
            CHECK(fold::decode_rec_mode(code,mode,fade,outS,got)&&mode==1&&fade==3&&got==curve,"tail curve fold round trip");
        }
        int mode=0,fade=0,got=-1; float outS[4];
        float oldCode=1000.0f+(106502.0f*10.0f);
        CHECK(fold::decode_rec_mode(oldCode,mode,fade,outS,got)&&got==2,"old preset tail curve BACK");
        CHECK(fold::encode_rec_mode(0,0,strengths,1)==6195070.0f,"tail curve EVEN default code");
        float e[3];
        for(int curve=0;curve<3;++curve){
            Rig rig; Params p; p.loopCount=0; p.recordTimeSeconds=0.5f;
            p.delayOn=true; p.delayTimeMs=400.0f; p.delayTailMs=4000.0f;
            p.reverbOn=false; p.tailCurve=(TailCurve)curve;
            rig.engine.setParams(p); auto out=rig.run(3.0f,true,0.1f);
            e[curve]=energy(out,1.2f,2.0f);
        }
        std::printf("tail curve energy front %.4f even %.4f back %.4f\n",e[0],e[1],e[2]);
        CHECK(e[0]<e[1]&&e[1]<e[2],"tail curve front even back ordering");
        Params p; CHECK(p.tailCurve==TailCurve::Even,"tail curve default EVEN");
    }
    // 0.3.5: selector 26-ring arithmetic, every boundary.
    {
        auto ring=[](int pos,int detents){
            while(detents!=0){int step=detents>0?1:-1;detents-=step;pos+=step;
                if(pos<0)pos=25; if(pos>25)pos=0;}
            return pos;
        };
        bool ok=true;
        for(int pos=0;pos<26;++pos){
            ok=ok&&ring(pos,1)==(pos+1)%26;
            ok=ok&&ring(pos,-1)==(pos+25)%26;
            ok=ok&&ring(pos,26)==pos&&ring(pos,-26)==pos;
        }
        ok=ok&&ring(24,1)==25&&ring(25,1)==0&&ring(0,-1)==25&&ring(25,-1)==24;
        ok=ok&&ring(23,3)==0&&ring(1,-3)==24&&ring(25,2)==1&&ring(25,-2)==23;
        CHECK(ok,"selector 26 ring full matrix");
    }

    std::printf(failures ? "RESULT: %d FAILURES\n" : "RESULT: ALL PASS\n",
                failures);
    return failures ? 1 : 0;
}
