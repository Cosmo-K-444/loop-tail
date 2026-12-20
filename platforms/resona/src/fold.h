// fold.h: packing TUNE, FADE strength and related values into the
// module's twelve stored parameters, so Box preset slots save them.
//
// The module parameter limit is twelve and all twelve are in use.
// Extra knobs therefore fold into existing stored values as exact
// integer codes (float integers are exact below 2^24):
//
//   REC MODE    mode + FADE selection + strengths + TAIL CURVE
//   DELAY CHAR  character + CLOUD level + SHIMMER level (5% steps)
//   REVERB TYPE type + ROOM level + HALL level (5% steps)
//   OCTAVE      octave + PLATE level + SPRING level (5% steps)
//   DELAY TIME  delay ms + SPRING boost + ANALOG boost (5% steps)
//   DELAY / REVERB toggles stay plain 0/1: platform toggle
//   handling loses folded values above 1 (0.3.0 fault, saved 0).
//
// New codes start at 1000. Old presets hold small values (REC MODE
// 0..201, choices 0..5, octave -12..12, toggles 0..1) and decode
// with default tuning and default FADE strengths, so old presets
// keep their sound. The Box App shows real knobs on TUNE and FADE
// pages. The standalone module screen shows the base choice only;
// editing a folded control on the standalone screen writes the
// old-style small value, which resets folded tuning for that
// control group to defaults. That limit is stated in the docs.
#ifndef FOLD_H
#define FOLD_H

#include <stdint.h>

namespace fold {

constexpr int kBase = 1000;
// Tune knob order: room, hall, plate, spring, cloud, shimmer,
// spring boost, analog boost. Percent, 5 percent steps, 0..200.
constexpr int kTuneSteps = 41;  // 0,5,...,200
constexpr float kTuneDefault[8] = {100.0f, 100.0f, 100.0f, 100.0f,
                                   100.0f, 100.0f, 115.0f, 105.0f};
// Fade strength order: decay, build, edge up, edge down. 0..1 in
// 5 percent steps.
constexpr int kFadeSteps = 21;  // 0,5,...,100 percent
constexpr float kFadeDefault[4] = {0.55f, 0.50f, 0.50f, 0.55f};

inline int quantize(float percent, int steps) {
    int q = (int)(percent / 5.0f + 0.5f);
    if (q < 0) q = 0;
    if (q > steps - 1) q = steps - 1;
    return q;
}
inline float dequantize_tune(int q) { return (float)q * 5.0f; }
inline float dequantize_fade(int q) { return (float)q * 0.05f; }

// REC MODE new code = 3000000 + (((packedFade * 3 + curve) * 10)
// + fadeSel * 2 + mode), curve 0 FRONT, 1 EVEN, 2 BACK.
// Codes below 3000000 are older packing and decode curve BACK,
// so old presets keep their original tail sound.
constexpr int kRecCurveBase = 3000000;
inline float encode_rec_mode(int mode, int fadeSel,
                             const float fadeStrength[4],
                             int tailCurve = 1) {
    int packed = 0;
    for (int i = 3; i >= 0; --i)
        packed = packed * kFadeSteps + quantize(fadeStrength[i] * 100.0f,
                                                kFadeSteps);
    if (tailCurve < 0) tailCurve = 0;
    if (tailCurve > 2) tailCurve = 2;
    return (float)(kRecCurveBase + (packed * 3 + tailCurve) * 10 +
                   fadeSel * 2 + mode);
}
// Returns false for an old-style value; strengths then stay default
// and tail curve is BACK, the original sound.
inline bool decode_rec_mode(float value, int& mode, int& fadeSel,
                            float fadeStrength[4],
                            int& tailCurve) {
    const int code = (int)(value + 0.5f);
    tailCurve = 2;
    if (code < kBase) {
        mode = code & 1;
        const int knob = code / 2;
        fadeSel = knob <= 4 ? 0 : knob <= 28 ? 1 : knob <= 52 ? 2
                  : knob <= 76 ? 3 : 4;
        for (int i = 0; i < 4; ++i) fadeStrength[i] = kFadeDefault[i];
        return false;
    }
    int rest = code - kBase;
    if (code >= kRecCurveBase) {
        rest = code - kRecCurveBase;
        mode = rest & 1;
        fadeSel = (rest / 2) % 5;
        int packedCurve = rest / 10;
        tailCurve = packedCurve % 3;
        int packed = packedCurve / 3;
        for (int i = 0; i < 4; ++i) {
            fadeStrength[i] = dequantize_fade(packed % kFadeSteps);
            packed /= kFadeSteps;
        }
        return true;
    }
    mode = rest & 1;
    fadeSel = (rest / 2) % 5;
    int packed = rest / 10;
    for (int i = 0; i < 4; ++i) {
        fadeStrength[i] = dequantize_fade(packed % kFadeSteps);
        packed /= kFadeSteps;
    }
    return true;
}

// Choice + two tune knobs: code = 1000 + (packed * choices + choice)
inline float encode_choice_tune(int choice, int choices,
                                float tuneA, float tuneB) {
    const int packed = quantize(tuneB, kTuneSteps) * kTuneSteps +
                       quantize(tuneA, kTuneSteps);
    return (float)(kBase + packed * choices + choice);
}
inline bool decode_choice_tune(float value, int choices, int& choice,
                               float& tuneA, float& tuneB,
                               float defaultA, float defaultB) {
    const int code = (int)(value + 0.5f);
    if (code < kBase) {
        choice = code;
        tuneA = defaultA;
        tuneB = defaultB;
        return false;
    }
    const int rest = code - kBase;
    choice = rest % choices;
    int packed = rest / choices;
    tuneA = dequantize_tune(packed % kTuneSteps);
    packed /= kTuneSteps;
    tuneB = dequantize_tune(packed % kTuneSteps);
    return true;
}

// OCTAVE: code = 1000 + (packed * 25 + (octave + 12))
inline float encode_octave(float octave, float tuneA, float tuneB) {
    int oct = (int)(octave + (octave >= 0.0f ? 0.5f : -0.5f)) + 12;
    if (oct < 0) oct = 0;
    if (oct > 24) oct = 24;
    const int packed = quantize(tuneB, kTuneSteps) * kTuneSteps +
                       quantize(tuneA, kTuneSteps);
    return (float)(kBase + packed * 25 + oct);
}
inline bool decode_octave(float value, float& octave,
                          float& tuneA, float& tuneB) {
    const int code = (int)(value + 0.5f);
    if (code < kBase) {
        octave = value;
        tuneA = kTuneDefault[2];
        tuneB = kTuneDefault[3];
        return false;
    }
    const int rest = code - kBase;
    octave = (float)(rest % 25) - 12.0f;
    int packed = rest / 25;
    tuneA = dequantize_tune(packed % kTuneSteps);
    packed /= kTuneSteps;
    tuneB = dequantize_tune(packed % kTuneSteps);
    return true;
}

// DELAY TIME: code = 400000 + (packed * 1000 + (ms - 1)), boosts
// folded in, ms 1..1000. Codes 1000..337199 are the older
// 200 ms-maximum packing and still decode as written. Plain values
// below 1000 are old presets in milliseconds. DELAY toggle itself
// stays plain 0/1.
constexpr int kDelayBase = 400000;
inline float encode_delay_time(float delayMs, float springBoost,
                               float analogBoost) {
    int ms = (int)(delayMs + 0.5f);
    if (ms < 1) ms = 1;
    if (ms > 1000) ms = 1000;
    const int packed = quantize(analogBoost, kTuneSteps) * kTuneSteps +
                       quantize(springBoost, kTuneSteps);
    return (float)(kDelayBase + packed * 1000 + (ms - 1));
}
inline bool decode_delay_time(float value, float& delayMs,
                              float& springBoost, float& analogBoost) {
    const int code = (int)(value + 0.5f);
    if (code < kBase) {
        // Old preset: plain milliseconds, default boosts.
        delayMs = value;
        springBoost = kTuneDefault[6];
        analogBoost = kTuneDefault[7];
        return false;
    }
    const bool wide = code >= kDelayBase;
    const int rest = code - (wide ? kDelayBase : kBase);
    const int span = wide ? 1000 : 200;
    delayMs = (float)(rest % span) + 1.0f;
    int packed = rest / span;
    springBoost = dequantize_tune(packed % kTuneSteps);
    packed /= kTuneSteps;
    analogBoost = dequantize_tune(packed % kTuneSteps);
    return true;
}

}  // namespace fold

#endif
