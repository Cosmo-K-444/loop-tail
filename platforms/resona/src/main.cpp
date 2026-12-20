// main.cpp: glue between the module interface and the shared core.
// Sound module only, inside the factory app. The recording pool is one
// PSRAM buffer, 16 seconds mono at 48 kHz in 16-bit compact storage
// (about 1.5 MB). If the host provides no buffer, the module passes dry.
#include <resona/memory.h>
#include <resona/module.h>
#include <resona/parameters.h>
#include <resona/ui.h>

#include <stddef.h>
#include <stdint.h>

#include "../../../core/include/loop_tail/engine.h"
#include "fold.h"
#include "params.h"
#include "ui.h"

namespace {

using namespace loop_tail;

constexpr uint32_t kPoolSamples = 16 * 48000;

struct State {
    Engine engine;
    Params params;
    resona_parameter_inbox changes;
    Screen screen;
    bool poolBound;
    float raw[P_COUNT];  // stored values, folded codes included
};

// Pool plus delay/reverb/shimmer workspace in PSRAM, so module state
// in fast SRAM stays small.
const resona_buffer_request kBufferRequests[] = {
    {1, RESONA_MEMORY_PSRAM, kPoolSamples * sizeof(int16_t), 128},
    {2, RESONA_MEMORY_PSRAM, 50400 * sizeof(float), 128},
    {3, RESONA_MEMORY_PSRAM, 24576 * sizeof(float), 128},
    {4, RESONA_MEMORY_PSRAM, 4096 * sizeof(float), 128},
};
const resona_memory_profile kMemory = {
    RESONA_MEMORY_VERSION, sizeof(resona_memory_profile), 4, kBufferRequests,
};

void apply_param(State *st, uint32_t index, float value)
{
    Params &p = st->params;
    switch (index) {
        case P_RECORD_TIME: p.recordTimeSeconds = value; break;
        case P_RECORD_MODE: {
            int mode = 0, fadeSel = 0, tailCurve = 2;
            fold::decode_rec_mode(value, mode, fadeSel, p.fadeStrength,
                                  tailCurve);
            p.tailCurve = tailCurve == 0 ? TailCurve::Front
                          : tailCurve == 1 ? TailCurve::Even
                                           : TailCurve::Back;
            p.recordMode = mode ? RecordMode::Auto : RecordMode::Fixed;
            p.loopFade = (LoopFade)fadeSel;
            p.loopFadeAmount = fadeSel > 0 ? p.fadeStrength[fadeSel - 1] : 0.0f;
            break;
        }
        case P_LOOP_COUNT: p.loopCount = (int)(value + 0.5f); break;
        case P_THRESHOLD: p.thresholdDb = value; break;
        case P_DELAY_TIME:
            fold::decode_delay_time(value, p.delayTimeMs,
                                    p.tunePercent[6], p.tunePercent[7]);
            break;
        case P_DELAY_TAIL: p.delayTailMs = value; break;
        case P_DELAY_ON: p.delayOn = value >= 0.5f; break;
        case P_DELAY_CHAR: {
            int c = 0;
            fold::decode_choice_tune(value, 5, c, p.tunePercent[4],
                                     p.tunePercent[5],
                                     fold::kTuneDefault[4],
                                     fold::kTuneDefault[5]);
            if (c < 0) c = 0;
            if (c > 4) c = 4;
            p.delayCharacter = c == 0 ? DelayCharacter::Tape
                               : c == 1 ? DelayCharacter::Clean
                               : c == 2 ? DelayCharacter::Analog
                               : c == 3 ? DelayCharacter::PitchClimb
                                        : DelayCharacter::Pitch;
            break;
        }
        case P_OCTAVE: {
            float oct = 0.0f;
            fold::decode_octave(value, oct, p.tunePercent[2],
                                p.tunePercent[3]);
            p.octaveSemitones = oct;
            break;
        }
        case P_REVERB_TYPE: {
            int t = 0;
            fold::decode_choice_tune(value, 6, t, p.tunePercent[0],
                                     p.tunePercent[1],
                                     fold::kTuneDefault[0],
                                     fold::kTuneDefault[1]);
            if (t < 0) t = 0;
            if (t > 5) t = 5;
            p.reverbType = (ReverbType)t;
            break;
        }
        case P_REVERB_TAIL: p.reverbTailMs = value; break;
        case P_REVERB_ON: p.reverbOn = value >= 0.5f; break;
        default: break;
    }
    st->engine.setParams(p);
}

void init(void *s, const resona_host *host)
{
    State *st = static_cast<State *>(s);
    st->changes = {};
    st->params = Params{};
    st->poolBound = false;
    if (host && host->struct_size >= (uint32_t)offsetof(resona_host, memory) + sizeof(host->memory) &&
        host->memory) {
        const resona_buffer *b = resona_buffer_find(host->memory, 1);
        if (b && b->data) {
            Workspace ws;
            const resona_buffer *d = resona_buffer_find(host->memory, 2);
            if (d && d->data) {
                ws.delay = static_cast<float *>(d->data);
                ws.delaySamples = (int)(d->bytes / sizeof(float));
            }
            const resona_buffer *r = resona_buffer_find(host->memory, 3);
            if (r && r->data) {
                ws.reverb = static_cast<float *>(r->data);
                ws.reverbSamples = (int)(r->bytes / sizeof(float));
            }
            const resona_buffer *h = resona_buffer_find(host->memory, 4);
            if (h && h->data) {
                ws.shimmer = static_cast<float *>(h->data);
                ws.shimmerSamples = (int)(h->bytes / sizeof(float));
            }
            float seconds = (float)(b->bytes / sizeof(int16_t)) / 48000.0f;
            st->poolBound = st->engine.init(
                48000.0f, static_cast<int16_t *>(b->data), seconds, ws);
        }
    }
    screen_init(st->screen, "LOOP+TAIL");
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        st->raw[i] = kParams[i].def;
        apply_param(st, i, kParams[i].def);
    }
    screen_set_status(st->screen, 0, st->engine.maxLayers());
}

void reset(void *s)
{
    State *st = static_cast<State *>(s);
    st->engine.setParams(st->params);
}

void set_param(void *s, uint32_t index, float value)
{
    State *st = static_cast<State *>(s);
    if (index < P_COUNT) {
        st->raw[index] = value;
        resona_parameter_publish(&st->changes, index, value);
        screen_set(st->screen, index, value);
    }
}

void process(void *s, const float *const *inputs, float *const *outputs, uint32_t frames)
{
    const float *in = inputs[0];
    float *out = outputs[0];
    State *st = static_cast<State *>(s);
    float values[P_COUNT];
    const uint32_t pending = resona_parameter_consume(&st->changes, values);
    for (uint32_t i = 0; i < P_COUNT; ++i)
        if (pending & (1u << i)) apply_param(st, i, values[i]);
    if (st->poolBound) {
        st->engine.process(in, out, (int)frames);
    } else {
        for (uint32_t i = 0; i < frames; ++i) out[i] = in[i];
    }
    screen_set_status(st->screen, st->engine.activeLayers(),
                      st->engine.maxLayers());
    screen_tick(st->screen);
}

void ui_draw(void *s, const resona_ui *ui)
{
    screen_draw(static_cast<const State *>(s)->screen, ui);
}

void on_event(void *s, const resona_event *e)
{
    State *st = static_cast<State *>(s);
    const int changed = screen_event(st->screen, *e);
    if (changed >= 0 && changed < (int)P_COUNT) {
        // Standalone screen edits write the base value; folded
        // tuning for that group returns to defaults (see fold.h).
        st->raw[changed] = screen_value(st->screen, (uint32_t)changed);
        resona_parameter_publish(&st->changes, (uint32_t)changed,
                                 st->raw[changed]);
    }
}

float get_param(const void *s, uint32_t index)
{
    const State *st = static_cast<const State *>(s);
    if (index >= (uint32_t)P_COUNT) return 0.0f;
    float v = st->raw[index];
    // Exact limiter-hit flag for the Box App meter: a quarter
    // millisecond added to the REVERB TAIL readback while the
    // limiter is rounding. Toggles stay plain 0/1 so platform
    // toggle handling cannot lose them; if the quarter is ever
    // captured into a preset it is a harmless 0.25 ms of tail.
    if (index == P_REVERB_TAIL && st->engine.limiterHit()) v += 0.25f;
    return v;
}

const resona_module kModule = {
    RESONA_MODULE_ABI, sizeof(resona_module),
    "org.looptail.resona", "Loop+Tail", "0.3.5",
    RESONA_LAYOUT_MONO, RESONA_RATE_48000,
    sizeof(State), P_COUNT, kParams, kParamExt,
    init, reset, set_param, process, ui_draw, on_event, get_param,
    nullptr, &kMemory, RESONA_MEMORY_FAST, nullptr,
};

}  // namespace

extern "C" RESONA_EXPORT const resona_module *resona_module_get(void)
{
    return &kModule;
}
