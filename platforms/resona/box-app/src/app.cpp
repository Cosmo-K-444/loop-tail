// app.cpp: Loop+Tail Box App v0.3.5 (org.looptail.resona-box).
//
// Companion Box App for the Loop+Tail Sound Module
// (org.looptail.resona). Six pages:
//   page 0 LOOP:   REC TIME, REC MODE, LOOP COUNT / THRESHOLD, FADE
//   page 1 DELAY:  DELAY TIME, TAIL, DELAY / DELAY CHAR, OCTAVE
//   page 2 REVERB: REVERB TYPE, REVERB TAIL, REVERB
//   page 3 TUNE:   reverb type levels, SPRING boost, ANALOG boost
//   page 4 FADE:   DECAY, BUILD, EDGE UP, EDGE DOWN, TAIL CURVE
//   page 5 PRESET: Box preset slots 1 to 50, save and load
// SELECTOR turn: move selection (pages follow); on PRESET, no slot change
//          click: next page
// CUSTOMIZE turn: change value; on PRESET, pick slot; click: next control;
//          long: reset control (toggle off); on PRESET, click loads
//          the slot, long saves into it
//
// The App drives the Box preset chain: knobs write to the playing
// preset effect, and the PRESET page loads and saves Box slots.
// TUNE and FADE strength knobs fold into module stored values (see
// ../../src/fold.h), so Box presets save them and old presets decode
// with default tuning. Raw MIDI arrives here: fixed CC map CC20
// upward in parameter order, existing numbers unchanged, program
// change 0..49 loads Box slots 1..50. Current values persist in
// app_store across updates; presets live in the Box slots. If the
// playing preset is not Loop+Tail the screen warns in plain words
// and knobs keep working; refusals are shown in plain words and a
// failed load leaves the current preset playing.
#include <resona/libc.h>
#include <resona/math.h>
#include <resona/platform.h>
#include <resona/program.h>
#include <resona/rgb.h>
#include <resona/ui.h>

#include "../../src/fold.h"

namespace {

static constexpr uint32_t kStoreMagic = 0x4C543031u;  // 'LT01'
static constexpr uint16_t kStoreVersion = 6u;
static constexpr uint32_t kOldCount = 13u;  // controls before TUNE/FADE pages
static constexpr uint32_t kPresetCount = RESONA_PROGRAM_PRESETS;  // 50 Box slots

enum Param : uint32_t {
    P_RECORD_TIME = 0,
    P_RECORD_MODE,
    P_LOOP_COUNT,
    P_THRESHOLD,
    P_FADE,
    P_DELAY_TIME,
    P_DELAY_TAIL,
    P_DELAY_ON,
    P_DELAY_CHAR,
    P_OCTAVE,
    P_REVERB_TYPE,
    P_REVERB_TAIL,
    P_REVERB_ON,
    // Appended after the original thirteen so existing MIDI CC
    // numbers do not shift. New knobs take CC33 upward.
    P_TUNE_ROOM,
    P_TUNE_HALL,
    P_TUNE_PLATE,
    P_TUNE_SPRING,
    P_TUNE_CLOUD,
    P_TUNE_SHIMMER,
    P_TUNE_SPRING_BOOST,
    P_TUNE_ANALOG_BOOST,
    P_FADE_DECAY,
    P_FADE_BUILD,
    P_FADE_EDGE_UP,
    P_FADE_EDGE_DN,
    P_TAIL_CURVE,
    P_COUNT,
};

static constexpr float kDef[P_COUNT] = {
    2.0f, 0.0f, 4.0f, -36.0f, 0.0f, 400.0f, 200.0f, 1.0f, 0.0f, 12.0f,
    1.0f, 1000.0f, 1.0f,
    100.0f, 100.0f, 100.0f, 100.0f, 100.0f, 100.0f, 115.0f, 105.0f,
    55.0f, 50.0f, 50.0f, 55.0f, 1.0f};  // TAIL CURVE default EVEN
static constexpr float kMin[P_COUNT] = {
    0.5f, 0.0f, 0.0f, -60.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, -12.0f,
    0.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
static constexpr float kMax[P_COUNT] = {
    8.0f, 1.0f, 16.0f, -6.0f, 4.0f, 1000.0f, 10000.0f, 1.0f, 4.0f, 12.0f,
    5.0f, 10000.0f, 1.0f,
    200.0f, 200.0f, 200.0f, 200.0f, 200.0f, 200.0f, 200.0f, 200.0f,
    100.0f, 100.0f, 100.0f, 100.0f, 2.0f};
static const char *const kNames[P_COUNT] = {
    "REC TIME", "REC MODE", "LOOP COUNT", "THRESHOLD", "FADE",
    "DELAY TIME", "TAIL", "DELAY", "DELAY CHAR", "OCTAVE",
    "REVERB TYPE", "REVERB TAIL", "REVERB",
    "ROOM", "HALL", "PLATE", "SPRING", "CLOUD", "SHIMMER",
    "SPRING BST", "ANALOG BST",
    "DECAY", "BUILD", "EDGE UP", "EDGE DN", "TAIL CURVE",
};
static const char *const kUnits[P_COUNT] = {
    "s", "", "", "dB", "", "ms", "ms", "", "", "", "", "ms", "",
    "%", "%", "%", "%", "%", "%", "%", "%",
    "%", "%", "%", "%", "",
};
static const char *const kModeChoices[2] = {"FIXED", "AUTO"};
static const char *const kFadeChoices[5] = {"OFF", "DECAY", "BUILD", "EDGE UP", "EDGE DN"};
static const char *const kCharChoices[5] = {"TAPE", "CLEAN", "ANALOG", "CLIMB/DROP", "PITCH"};
static const char *const kTypeChoices[6] = {"ROOM", "HALL", "PLATE", "SPRING", "CLOUD", "SHIMMER"};
static const char *const kCurveChoices[3] = {"FRONT", "EVEN", "BACK"};

struct Cell {
    uint8_t param;
    uint8_t page;
    uint8_t row;
    uint8_t col;
};
static constexpr Cell kCells[P_COUNT] = {
    {P_RECORD_TIME, 0, 0, 0}, {P_RECORD_MODE, 0, 0, 1}, {P_LOOP_COUNT, 0, 0, 2},
    {P_THRESHOLD, 0, 1, 0},   {P_FADE, 0, 1, 1},
    {P_DELAY_TIME, 1, 0, 0},  {P_DELAY_TAIL, 1, 0, 1},  {P_DELAY_ON, 1, 0, 2},
    {P_DELAY_CHAR, 1, 1, 0},  {P_OCTAVE, 1, 1, 1},
    {P_REVERB_TYPE, 2, 0, 0}, {P_REVERB_TAIL, 2, 0, 1}, {P_REVERB_ON, 2, 0, 2},
    {P_TUNE_ROOM, 3, 0, 0},   {P_TUNE_HALL, 3, 0, 1},
    {P_TUNE_PLATE, 3, 0, 2},  {P_TUNE_SPRING, 3, 0, 3},
    {P_TUNE_CLOUD, 3, 1, 0},  {P_TUNE_SHIMMER, 3, 1, 1},
    {P_TUNE_SPRING_BOOST, 3, 1, 2}, {P_TUNE_ANALOG_BOOST, 3, 1, 3},
    {P_FADE_DECAY, 4, 0, 0},  {P_FADE_BUILD, 4, 0, 1},
    {P_FADE_EDGE_UP, 4, 0, 2}, {P_FADE_EDGE_DN, 4, 0, 3},
    {P_TAIL_CURVE, 4, 1, 0},
};
static constexpr int32_t kRowY[2] = {52, 114};
static constexpr uint8_t kFirstParam[5] = {
    P_RECORD_TIME, P_DELAY_TIME, P_REVERB_TYPE, P_TUNE_ROOM, P_FADE_DECAY};

static uint8_t row_count(uint8_t page, uint8_t row)
{
    if (page == 0) return row == 0 ? 3 : 2;
    if (page == 1) return row == 0 ? 3 : 2;
    if (page == 3) return 4;
    if (page == 4) return row == 0 ? 4 : 1;
    return row == 0 ? 3 : 0;
}

static int32_t cell_x(uint8_t page, uint8_t row, uint8_t col)
{
    const int32_t n = row_count(page, row);
    if (n >= 4) return 48 + 75 * (int32_t)col;
    return 160 - 40 * (n - 1) + 80 * (int32_t)col;
}

static uint8_t page_of(uint32_t param)
{
    if (param <= P_FADE) return 0u;
    if (param <= P_OCTAVE) return 1u;
    if (param <= P_REVERB_ON) return 2u;
    if (param <= P_TUNE_ANALOG_BOOST) return 3u;
    return 4u;
}

static constexpr uint16_t COL_BG = RESONA_RGB(7, 9, 12);
static constexpr uint16_t COL_INK = RESONA_RGB(232, 227, 211);
static constexpr uint16_t COL_MUTED = RESONA_RGB(178, 172, 160);
static constexpr uint16_t COL_GRID = RESONA_RGB(64, 62, 58);
static constexpr uint16_t COL_CYAN = RESONA_RGB(0, 170, 255);  // bright blue
static constexpr uint16_t COL_CYAN_DIM = RESONA_RGB(0, 50, 90);  // dim bright blue
static constexpr uint16_t COL_YELLOW = RESONA_RGB(0, 170, 255);  // bright blue
static constexpr uint16_t COL_YELLOW_DIM = RESONA_RGB(0, 50, 90);
static constexpr uint16_t COL_RED = RESONA_RGB(218, 54, 68);

enum Mode : uint8_t { Rest = 0, Selected = 1, Editing = 2 };

static uint16_t ink(Mode m, uint16_t rest)
{
    return m == Selected ? COL_CYAN : (m == Editing ? COL_YELLOW : rest);
}

static uint16_t dim(Mode m)
{
    return m == Editing ? COL_YELLOW_DIM : COL_CYAN_DIM;
}

static const int16_t kSin[360] = {
#include "sin_table.inc"
};

static int32_t sin_deg(int32_t deg)
{
    deg %= 360;
    if (deg < 0) deg += 360;
    return kSin[deg];
}

static int32_t cos_deg(int32_t deg) { return sin_deg(deg + 90); }

static int32_t scale_q14(int32_t a, int32_t q14)
{
    const int32_t p = a * q14;
    return (p >= 0 ? p + 8192 : p - 8192) / 16384;
}

static int32_t text_w(uint32_t scale_, const char *s)
{
    return resona_ui_text_width(scale_, s);
}

static void text_c(const resona_ui *ui, int32_t cx, int32_t y, uint32_t scale_,
                   uint16_t c, const char *s)
{
    ui->text(ui->ctx, cx - text_w(scale_, s) / 2, y, scale_, c, s);
}

struct LtStore {
    uint32_t magic;
    uint16_t version;
    uint8_t selected;
    uint8_t preset_slot;   // highlighted Box slot 0..49 on PRESET page
    float values[P_COUNT];
};

// Older layouts, read once to carry current values forward across
// updates. Settings reset only if the store is corrupt, with a
// plain-words message on screen.
struct LtStoreV5 {
    uint32_t magic;
    uint16_t version;
    uint8_t selected;
    uint8_t preset_slot;
    float values[kOldCount];
};
struct LtStoreV4 {
    uint32_t magic;
    uint16_t version;
    uint8_t selected;
    uint8_t preset_slot;
    uint8_t preset_used;
    uint8_t current_preset;
    float values[kOldCount];
    float presets[8][kOldCount];
};

struct AppState {
    const resona_platform *p;
    bool dsp_ready;        // playing preset is the Loop+Tail module
    int dsp_error;
    int32_t active_preset; // Box slot playing now, -1 if none
    char playing_name[24];
    bool confirm_save;     // overwrite warning is on screen
    uint32_t job_id;       // pending preset job, 0 = none
    uint32_t job_action;
    uint32_t job_slot;
    int job_error;         // last preset job result, 0 = ok/none
    LtStore store;
    uint8_t page;  // 0 LOOP, 1 DELAY, 2 REVERB, 3 TUNE, 4 FADE, 5 PRESET
    bool editing;
    bool dirty;
    uint8_t meter_in;   // platform meter levels 0..9
    uint8_t meter_out;
    uint32_t frame_count;
    char message[64];      // plain-words message line
    uint32_t message_frames;
    bool limiter_hit;      // exact flag read back from the module
    uint32_t limiter_frames;
    bool sync_failed;      // last knob write refused by platform
    int store_source;      // 0 defaults/corrupt, 1 valid, 2 migrated
    bool store_corrupt;
};

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float snap_record_time(float v)
{
    if (!(v >= -1.0e30f && v <= 1.0e30f)) return 2.0f;
    const int32_t tenths = (int32_t)(clampf(v, 0.5f, 8.0f) * 10.0f + 0.5f);
    return clampf((float)tenths * 0.1f, 0.5f, 8.0f);
}
static float snap_octave(float v)
{
    static constexpr float steps[7] = {-12.0f,-7.0f,-5.0f,0.0f,5.0f,7.0f,12.0f};
    if (!(v >= -1.0e30f && v <= 1.0e30f)) return 12.0f;
    float best = steps[0];
    float dist = v > best ? v - best : best - v;
    for (int i = 1; i < 7; ++i) {
        const float d = v > steps[i] ? v - steps[i] : steps[i] - v;
        if (d < dist) { dist = d; best = steps[i]; }
    }
    return best;
}
static int32_t permille(uint32_t param, float v)
{
    const float span = kMax[param] - kMin[param];
    const float t = span > 0.0f ? (v - kMin[param]) * 1000.0f / span : 0.0f;
    if (!(t > 0.0f)) return 0;
    return t >= 1000.0f ? 1000 : (int32_t)t;
}

static void store_defaults(LtStore &st)
{
    st.magic = kStoreMagic;
    st.version = kStoreVersion;
    st.selected = 0u;
    st.preset_slot = 0u;
    for (uint32_t i = 0; i < P_COUNT; ++i) st.values[i] = kDef[i];
}

static float sanitize_value(uint32_t i, float v)
{
    if (!(v >= -1.0e30f && v <= 1.0e30f)) return kDef[i];
    v = clampf(v, kMin[i], kMax[i]);
    if (i == P_RECORD_TIME) v = snap_record_time(v);
    if (i == P_OCTAVE) v = snap_octave(v);
    if (i >= P_TUNE_ROOM && i < P_TAIL_CURVE)
        v = (float)fold::quantize(v, fold::kTuneSteps) * 5.0f;
    if (i == P_TAIL_CURVE) v = (float)(int)(v + 0.5f);
    return clampf(v, kMin[i], kMax[i]);
}
static void sanitize_store(LtStore &st)
{
    st.selected = st.selected >= P_COUNT ? 0u : st.selected;
    st.preset_slot = st.preset_slot >= kPresetCount ? 0u : st.preset_slot;
    for (uint32_t i = 0; i < P_COUNT; ++i)
        st.values[i] = sanitize_value(i, st.values[i]);
}
static void store_load(AppState &s)
{
    s.store_source = 0;
    s.store_corrupt = false;
    LtStore loaded{};
    if (s.p->app_store_read(0u, &loaded, sizeof(loaded)) == RESONA_OK &&
        loaded.magic == kStoreMagic && loaded.version == kStoreVersion) {
        sanitize_store(loaded);
        s.store = loaded;
        s.store_source = 1;
        return;
    }
    LtStoreV5 v5{};
    if (s.p->app_store_read(0u, &v5, sizeof(v5)) == RESONA_OK &&
        v5.magic == kStoreMagic && v5.version == 5u) {
        store_defaults(s.store);
        s.store.selected = v5.selected;
        s.store.preset_slot = v5.preset_slot;
        for (uint32_t i = 0; i < kOldCount; ++i)
            s.store.values[i] = v5.values[i];
        sanitize_store(s.store);
        s.store_source = 2;
        return;
    }
    LtStoreV4 old{};
    if (s.p->app_store_read(0u, &old, sizeof(old)) == RESONA_OK &&
        old.magic == kStoreMagic && old.version == 4u) {
        store_defaults(s.store);
        s.store.selected = old.selected;
        s.store.preset_slot = old.preset_slot;
        for (uint32_t i = 0; i < kOldCount; ++i)
            s.store.values[i] = old.values[i];
        sanitize_store(s.store);
        s.store_source = 2;
        return;
    }
    // Distinguish corrupt data from a first empty store where the
    // platform returns readable bytes with our magic or a version.
    uint32_t magic = 0;
    if (s.p->app_store_read(0u, &magic, sizeof(magic)) == RESONA_OK &&
        magic == kStoreMagic)
        s.store_corrupt = true;
    store_defaults(s.store);
}

static void store_save(AppState &s)
{
    s.store.magic = kStoreMagic;
    s.store.version = kStoreVersion;
    (void)s.p->app_store_write(0u, &s.store, sizeof(s.store));
}

static void set_message(AppState &s, const char *text)
{
    int i = 0;
    for (; text[i] && i < 63; ++i) s.message[i] = text[i];
    s.message[i] = '\0';
    s.message_frames = 240u;  // about eight seconds at 30 fps
    s.dirty = true;
}

// App controls map onto the module's twelve parameters. FADE
// selection and strengths fold into REC MODE, TUNE knobs fold into
// DELAY CHAR, REVERB TYPE, OCTAVE and DELAY TIME (see fold.h), so Box
// presets save them. Knobs write to the playing preset effect and
// keep working with a warning if it is not Loop+Tail.
static float module_value(const AppState &s, uint32_t module_index)
{
    const float *v = s.store.values;
    switch (module_index) {
        case 1u: {  // REC MODE + FADE selection + strengths
            float strengths[4] = {v[P_FADE_DECAY] * 0.01f,
                                  v[P_FADE_BUILD] * 0.01f,
                                  v[P_FADE_EDGE_UP] * 0.01f,
                                  v[P_FADE_EDGE_DN] * 0.01f};
            return fold::encode_rec_mode(
                (int)(v[P_RECORD_MODE] + 0.5f),
                (int)(v[P_FADE] + 0.5f), strengths,
                (int)(v[P_TAIL_CURVE] + 0.5f));
        }
        case 4u:  // DELAY TIME + boosts (toggle stays plain 0/1)
            return fold::encode_delay_time(v[P_DELAY_TIME],
                                           v[P_TUNE_SPRING_BOOST],
                                           v[P_TUNE_ANALOG_BOOST]);
        case 7u:  // DELAY CHAR + cloud/shimmer levels
            return fold::encode_choice_tune(
                (int)(v[P_DELAY_CHAR] + 0.5f), 5,
                v[P_TUNE_CLOUD], v[P_TUNE_SHIMMER]);
        case 8u:  // OCTAVE + plate/spring levels
            return fold::encode_octave(v[P_OCTAVE], v[P_TUNE_PLATE],
                                       v[P_TUNE_SPRING]);
        case 9u:  // REVERB TYPE + room/hall levels
            return fold::encode_choice_tune(
                (int)(v[P_REVERB_TYPE] + 0.5f), 6,
                v[P_TUNE_ROOM], v[P_TUNE_HALL]);
        default:
            return v[module_index < P_FADE ? module_index
                                           : module_index + 1u];
    }
}

static void sync_all_dsp(AppState &s)
{
    bool failed = false;
    for (uint32_t i = 0; i < 12u; ++i) {
        if (s.p->program_effect_param_set(0u, i, module_value(s, i)) !=
            RESONA_OK)
            failed = true;
    }
    if (failed && !s.sync_failed)
        set_message(s, "KNOB NOT APPLIED - SOUND UNCHANGED");
    s.sync_failed = failed;
}

static float reverb_tail_max(float type)
{
    static constexpr float kMaxTail[6] = {2000.0f, 4000.0f, 4000.0f,
                                          3000.0f, 10000.0f, 10000.0f};
    int t = (int)(type + 0.5f);
    if (t < 0) t = 0;
    if (t > 5) t = 5;
    return kMaxTail[t];
}

static void set_param(AppState &s, uint32_t index, float value)
{
    if (index >= P_COUNT) return;
    value = clampf(value, kMin[index], kMax[index]);
    if (index == P_RECORD_TIME) value = snap_record_time(value);
    if (index == P_OCTAVE) value = snap_octave(value);
    // TUNE and FADE strength knobs move in 5 percent steps, the
    // folded storage step. The screen shows the true stored value.
    if (!(value >= -1.0e30f && value <= 1.0e30f)) value = kDef[index];
    if (index >= P_TUNE_ROOM && index < P_TAIL_CURVE)
        value = (float)fold::quantize(value, fold::kTuneSteps) * 5.0f;
    if (index == P_TAIL_CURVE) value = (float)(int)(value + 0.5f);
    if (value == s.store.values[index]) return;
    s.store.values[index] = value;
    if (index == P_REVERB_TYPE) {
        // Clamp tail to the new type range; screen shows the
        // clamped true value, nothing changes silently.
        s.store.values[P_REVERB_TAIL] =
            clampf(s.store.values[P_REVERB_TAIL], 0.0f,
                   reverb_tail_max(value));
    }
    sync_all_dsp(s);
    store_save(s);
    s.dirty = true;
}

static void vals_clamp_tail(AppState &s)
{
    s.store.values[P_REVERB_TAIL] =
        clampf(s.store.values[P_REVERB_TAIL], 0.0f,
               reverb_tail_max(s.store.values[P_REVERB_TYPE]));
}

// Read the playing preset back into the controls, unfolding TUNE
// and FADE strengths. Old presets decode with default tuning. The
// playing preset is the truth after a load. A failed read shows a
// plain-words message; sound keeps playing either way.
static void readback_values(AppState &s)
{
    float temp[P_COUNT];
    for (uint32_t i = 0; i < P_COUNT; ++i) temp[i] = s.store.values[i];
    bool failed = false;
    for (uint32_t i = 0; i < 12u; ++i) {
        float v = 0.0f;
        if (s.p->program_effect_param_get(0u, i, &v) != RESONA_OK) {
            failed = true;
            continue;
        }
        float *vals = temp;
        if (i == 1u) {
            int mode = 0, fadeSel = 0, tailCurve = 2;
            float strengths[4];
            fold::decode_rec_mode(v, mode, fadeSel, strengths, tailCurve);
            vals[P_TAIL_CURVE] = (float)tailCurve;
            vals[P_RECORD_MODE] = (float)mode;
            vals[P_FADE] = (float)fadeSel;
            for (int f = 0; f < 4; ++f)
                vals[P_FADE_DECAY + f] = strengths[f] * 100.0f;
        } else if (i == 4u) {
            fold::decode_delay_time(v, vals[P_DELAY_TIME],
                                    vals[P_TUNE_SPRING_BOOST],
                                    vals[P_TUNE_ANALOG_BOOST]);
            vals[P_DELAY_TIME] = clampf(vals[P_DELAY_TIME], 1.0f, 1000.0f);
        } else if (i == 7u) {
            int choice = 0;
            fold::decode_choice_tune(v, 5, choice, vals[P_TUNE_CLOUD],
                                     vals[P_TUNE_SHIMMER],
                                     fold::kTuneDefault[4],
                                     fold::kTuneDefault[5]);
            vals[P_DELAY_CHAR] = clampf((float)choice, 0.0f, 4.0f);
        } else if (i == 8u) {
            fold::decode_octave(v, vals[P_OCTAVE], vals[P_TUNE_PLATE],
                                vals[P_TUNE_SPRING]);
            vals[P_OCTAVE] = clampf(vals[P_OCTAVE], -12.0f, 12.0f);
        } else if (i == 9u) {
            int choice = 0;
            fold::decode_choice_tune(v, 6, choice, vals[P_TUNE_ROOM],
                                     vals[P_TUNE_HALL],
                                     fold::kTuneDefault[0],
                                     fold::kTuneDefault[1]);
            vals[P_REVERB_TYPE] = clampf((float)choice, 0.0f, 5.0f);
        } else if (i == 10u) {
            // Strip the limiter-hit quarter millisecond if present.
            vals[P_REVERB_TAIL] = clampf((float)(int)v, 0.0f, 10000.0f);
        } else {
            const uint32_t idx = i < P_FADE ? i : i + 1u;
            vals[idx] = clampf(v, kMin[idx], kMax[idx]);
        }
    }
    if (failed) {
        // Atomic: partial readback never persists mixed values.
        set_message(s, "READBACK FAILED - SETTINGS KEPT");
        s.dirty = true;
        return;
    }
    for (uint32_t i = 0; i < P_COUNT; ++i)
        s.store.values[i] = sanitize_value(i, temp[i]);
    vals_clamp_tail(s);
    store_save(s);
    s.dirty = true;
}

static bool name_is_loop_tail(const char *name)
{
    const char *want = "Loop+Tail";
    for (int i = 0; want[i]; ++i)
        if (name[i] != want[i]) return false;
    return name[9] == '\0';
}

// The App drives the Box preset chain. It never switches slots on
// its own. If the playing preset is not the Loop+Tail module, the
// screen warns in plain words and knobs keep working; nothing
// fails closed.
static void refresh_chain(AppState &s)
{
    resona_chain_view view{};
    view.version = 1u;
    view.size = sizeof(view);
    s.dsp_ready = false;
    s.active_preset = -1;
    s.playing_name[0] = '\0';
    if (s.p->program_chain(&view) == RESONA_OK) {
        s.active_preset = view.active_preset;
        if (view.count == 1u && view.effects[0].source == RESONA_CHAIN_RPK &&
            view.effects[0].parameter_count == 12u &&
            name_is_loop_tail(view.effects[0].name)) {
            s.dsp_ready = true;
            s.dsp_error = RESONA_OK;
        }
        if (view.count >= 1u) {
            for (int i = 0; i < 23 && view.effects[0].name[i]; ++i) {
                s.playing_name[i] = view.effects[0].name[i];
                s.playing_name[i + 1] = '\0';
            }
        }
    }
    s.dirty = true;
}

static bool slot_used(AppState &s, uint32_t slot, resona_preset_info *info)
{
    resona_preset_info local{};
    if (s.p->preset_info(slot, &local) != RESONA_OK) return false;
    if (info) *info = local;
    return local.used != 0u;
}

static void submit_job(AppState &s, uint32_t action, uint32_t slot,
                       const char *name)
{
    const int id = s.p->program_submit(action, slot, name, 0u);
    if (id <= 0) {
        s.job_error = id;
        set_message(s, id == -3
            ? "NOT ENOUGH MEMORY - PRESET NOT LOADED"
            : "PRESET REFUSED - CURRENT PRESET KEEPS PLAYING");
        s.dirty = true;
        return;
    }
    s.job_id = (uint32_t)id;
    s.job_action = action;
    s.job_slot = slot;
    s.job_error = 0;
    s.dirty = true;
}

static void load_preset(AppState &s, uint32_t slot)
{
    if (slot >= kPresetCount) {
        set_message(s, "SLOT OUT OF RANGE - NOT LOADED");
        return;
    }
    if (!slot_used(s, slot, nullptr)) {
        s.job_error = 0;
        set_message(s, "SLOT EMPTY - NOT LOADED");
        s.dirty = true;
        return;
    }
    submit_job(s, RESONA_PROGRAM_LOAD, slot, nullptr);
}

static void save_preset(AppState &s, uint32_t slot)
{
    if (slot >= kPresetCount) {
        set_message(s, "SLOT OUT OF RANGE - NOT SAVED");
        return;
    }
    if (!s.dsp_ready)
        set_message(s, "SAVING - NOT LOOP+TAIL PLAYING");
    resona_preset_info info{};
    const bool used = slot_used(s, slot, &info);
    // Keep the slot name when overwriting; name new saves Loop+Tail.
    submit_job(s, RESONA_PROGRAM_SAVE, slot,
               used && info.name[0] ? info.name : "Loop+Tail");
}

// Poll the pending preset job. On completion the playing preset is
// re-read, so controls show the loaded values.
static void poll_job(AppState &s)
{
    if (!s.job_id) return;
    resona_program_job job{};
    job.version = 1u;
    job.size = sizeof(job);
    if (s.p->program_job(&job) != RESONA_OK) return;
    if (job.id != s.job_id) return;
    if (job.state == RESONA_PROGRAM_COMPLETE) {
        s.job_id = 0u;
        s.job_error = job.result;
        if (job.result != 0)
            set_message(s, job.result == -3
                ? "NOT ENOUGH MEMORY - PRESET NOT LOADED"
                : "PRESET REFUSED - CURRENT PRESET KEEPS PLAYING");
        const bool successful_load =
            job.result == 0 && s.job_action == RESONA_PROGRAM_LOAD;
        refresh_chain(s);
        if (successful_load) readback_values(s);
    } else if (job.state == RESONA_PROGRAM_FAILED ||
               job.state == RESONA_PROGRAM_CANCELLED) {
        s.job_id = 0u;
        s.job_error = job.result ? job.result : -1;
        // A failed load never fails closed: the current preset
        // keeps playing and knobs keep working.
        set_message(s, s.job_error == -3
            ? "NOT ENOUGH MEMORY - PRESET NOT LOADED"
            : "LOAD FAILED - CURRENT PRESET KEEPS PLAYING");
        refresh_chain(s);
    }
    s.dirty = true;
}

static bool is_toggle(uint32_t param)
{
    return param == P_DELAY_ON || param == P_REVERB_ON;
}

static bool is_choice(uint32_t param)
{
    return param == P_RECORD_MODE || param == P_FADE || param == P_DELAY_CHAR || param == P_REVERB_TYPE || param == P_TAIL_CURVE;
}

static void apply_turn(AppState &s, uint32_t param, int32_t detents)
{
    if (param == P_OCTAVE && s.store.values[P_DELAY_CHAR] < 3.0f) return;
    if (is_toggle(param)) {
        if (detents != 0) set_param(s, param, detents > 0 ? 1.0f : 0.0f);
        return;
    }
    // One click, one step: ignore the raw detent count.
    static constexpr float kStep[P_COUNT] = {
        0.1f, 1.0f, 1.0f, 1.0f, 1.0f, 5.0f,
        100.0f, 1.0f, 1.0f, 1.0f, 1.0f, 100.0f, 1.0f,
        5.0f, 5.0f, 5.0f, 5.0f, 5.0f, 5.0f, 5.0f, 5.0f,
        5.0f, 5.0f, 5.0f, 5.0f, 1.0f};
    const float dir = detents > 0 ? 1.0f : -1.0f;
    if (param == P_OCTAVE) {
        static constexpr float steps[7] = {-12.0f,-7.0f,-5.0f,0.0f,5.0f,7.0f,12.0f};
        int at = 6;
        for (int i = 0; i < 7; ++i) if (s.store.values[param] == steps[i]) at = i;
        at += detents > 0 ? 1 : -1;
        if (at < 0) at = 0;
        if (at > 6) at = 6;
        set_param(s, param, steps[at]);
        return;
    }
    set_param(s, param, s.store.values[param] + kStep[param] * dir);
}

// CUSTOMIZE click jumps to the next control. It never resets a
// value; long-press reset is the separate approved gesture.
static void apply_press(AppState &s, uint32_t param)
{
    (void)param;
    s.store.selected = (uint8_t)((s.store.selected + 1u) % P_COUNT);
    s.page = page_of(s.store.selected);
    store_save(s);
    s.dirty = true;
}

// Navigation is one 26-position ring: controls 0..24, then
// PRESET as position 25. SELECTOR turn never changes preset slot;
// CUSTOMIZE turn picks the slot on PRESET.
static void move_selection(AppState &s, int32_t detents)
{
    while (detents != 0) {
        const int32_t step = detents > 0 ? 1 : -1;
        detents -= step;
        int32_t pos = s.page == 5 ? (int32_t)P_COUNT
                                  : (int32_t)s.store.selected;
        pos += step;
        if (pos < 0) pos = (int32_t)P_COUNT;
        if (pos > (int32_t)P_COUNT) pos = 0;
        if (pos == (int32_t)P_COUNT) {
            s.page = 5;
        } else {
            s.store.selected = (uint8_t)pos;
            s.page = page_of((uint32_t)pos);
        }
    }
    store_save(s);
    s.dirty = true;
}

// Fixed CC map CC20 upward in parameter order, existing numbers
// unchanged, TUNE/FADE CC33..CC44, TAIL CURVE CC45. Knobs scale 0..127 over
// their range; choices divide the range; toggles switch at 64.
static void apply_cc(AppState &s, uint8_t cc, uint8_t value)
{
    if (cc < 20u || cc >= 20u + P_COUNT) return;
    const uint32_t i = cc - 20u;
    if (is_toggle(i)) {
        set_param(s, i, value >= 64u ? 1.0f : 0.0f);
    } else if (is_choice(i) || i == P_LOOP_COUNT) {
        const float span = kMax[i] - kMin[i];
        float v = kMin[i] + (float)value * (span + 1.0f) / 128.0f;
        if (v > kMax[i]) v = kMax[i];
        set_param(s, i, (float)(int32_t)(v + 0.5f));
    } else {
        set_param(s, i, kMin[i] + (float)value * (kMax[i] - kMin[i]) / 127.0f);
    }
}

static Mode cell_mode(const AppState &s, uint32_t param)
{
    if (param != s.store.selected) return Rest;
    return s.editing ? Editing : Selected;
}

static void draw_arc_knob(AppState &s, const resona_ui *ui, int32_t cx, int32_t cy,
                          uint32_t param, Mode m)
{
    const bool dimmed = param == P_OCTAVE && s.store.values[P_DELAY_CHAR] < 3.0f;
    const uint16_t line = dimmed ? COL_GRID : ink(m, COL_INK);
    const int32_t shown = permille(param, s.store.values[param]);
    const int32_t lit = shown > 0 ? (shown * 10 + 500) / 1000 + 1 : 0;
    resona_ui_dots(ui, cx, cy, 14, 14, 225, 270, 11, 11, 2, COL_GRID);
    resona_ui_dots(ui, cx, cy, 14, 14, 225, 270, 11, (uint32_t)lit, 2, dimmed ? COL_GRID : ink(m, COL_CYAN));
    resona_ui_ellipse(ui, cx, cy, 11, 11, line);
    const int32_t a = 225 + 270 * shown / 1000;
    resona_ui_line(ui, cx, cy, cx + scale_q14(9, sin_deg(a)),
                   cy - scale_q14(9, cos_deg(a)), dimmed ? COL_GRID : ink(m, COL_CYAN));
    char num[16];
    const float v = s.store.values[param];
    if (param == P_RECORD_TIME) {
        const int32_t tenths = (int32_t)(snap_record_time(v) * 10.0f + 0.5f);
        const int32_t whole = tenths / 10;
        const int32_t tenth = tenths % 10;
        s.p->format(num, sizeof(num), "%u.%u", (unsigned)whole, (unsigned)tenth);
    } else if (param == P_OCTAVE) {
        const int32_t iv = (int32_t)(v + (v >= 0.0f ? 0.5f : -0.5f));
        if (iv > 0) s.p->format(num, sizeof(num), "+%u", (unsigned)iv);
        else if (iv < 0) s.p->format(num, sizeof(num), "-%u", (unsigned)(-iv));
        else s.p->format(num, sizeof(num), "0");
    } else if (param == P_THRESHOLD) {
        s.p->format(num, sizeof(num), "-%u", (unsigned)(-v + 0.5f));
    } else {
        s.p->format(num, sizeof(num), "%u", (unsigned)(v + 0.5f));
    }
    const char *unit = kUnits[param];
    const int32_t uw = unit[0] ? text_w(1, unit) + 3 : 0;
    const bool fits = text_w(2, num) + uw <= 72;
    const uint32_t sc = fits ? 2 : 1;
    const int32_t nw = text_w(sc, num);
    const int32_t left = cx - (nw + uw) / 2;
    const uint16_t c = dimmed ? COL_GRID : (m == Rest ? COL_INK : line);
    text_c(ui, cx, cy - 22, 1, dimmed ? COL_GRID : (m == Rest ? COL_MUTED : line), kNames[param]);
    ui->text(ui->ctx, left, cy + 18, sc, c, num);
    if (uw) {
        ui->text(ui->ctx, left + nw + 3, cy + 18 + (sc == 2 ? 7 : 0), 1, COL_MUTED, unit);
    }
}

static void draw_switch(const resona_ui *ui, int32_t cx, int32_t cy, bool on,
                        uint32_t param, Mode m)
{
    const uint16_t line = m == Rest ? (on ? COL_INK : COL_MUTED) : ink(m, COL_INK);
    resona_ui_frame(ui, cx - 18, cy - 6, 36, 12, 1, line);
    if (on) ui->rect(ui->ctx, cx - 17, cy - 5, 34, 10, dim(m));
    ui->rect(ui->ctx, on ? cx + 6 : cx - 18, cy - 6, 12, 12, line);
    text_c(ui, cx, cy - 22, 1, m == Rest ? COL_MUTED : line, kNames[param]);
    text_c(ui, cx, cy + 18, 1, on ? COL_CYAN : COL_MUTED, on ? "ON" : "OFF");
}

static void draw_choice(const resona_ui *ui, int32_t cx, int32_t cy,
                        int32_t choice, uint32_t param, Mode m)
{
    const char *const *choices = param == P_RECORD_MODE ? kModeChoices
                                 : param == P_FADE ? kFadeChoices
                                 : param == P_DELAY_CHAR ? kCharChoices
                                 : param == P_TAIL_CURVE ? kCurveChoices
                                                         : kTypeChoices;
    const int32_t count = param == P_RECORD_MODE ? 2
                          : param == P_FADE ? 5
                          : param == P_DELAY_CHAR ? 5
                          : param == P_TAIL_CURVE ? 3 : 6;
    const uint16_t line = ink(m, COL_INK);
    const int32_t top = cy - 12;
    if (choice < 0) choice = 0;
    if (choice > count - 1) choice = count - 1;
    const int32_t segW = count <= 3 ? 12 : 8;
    const int32_t gap = 4;
    const int32_t total = count * segW + (count - 1) * gap;
    for (int32_t i = 0; i < count; ++i) {
        const int32_t x = cx - total / 2 + i * (segW + gap);
        if (i == choice) {
            ui->rect(ui->ctx, x, top, segW, 10, ink(m, COL_CYAN));
        } else {
            resona_ui_frame(ui, x, top, segW, 10, 1, COL_GRID);
        }
    }
    text_c(ui, cx, cy - 22, 1, m == Rest ? COL_MUTED : line, kNames[param]);
    const char *txt = choices[choice];
    const uint32_t sc = 1;
    text_c(ui, cx, cy + 18, sc, m == Rest ? COL_INK : line, txt);
}

static void draw_preset_page(AppState &s, const resona_ui *ui)
{
    // Preset selector knob: CUSTOMIZE turn picks slot 1..50,
    // CUSTOMIZE click loads, long-press saves. Slot name and
    // used/empty state show under the knob; the playing slot is
    // named when it differs from the picked slot.
    const uint32_t slot = s.store.preset_slot;
    resona_preset_info info{};
    const bool used = slot_used(s, slot, &info);
    const int32_t cx = 160;
    const int32_t cy = 82;
    const int32_t shown = (int32_t)(slot * 1000u / (kPresetCount - 1u));
    const int32_t lit = shown > 0 ? (shown * 10 + 500) / 1000 + 1 : 1;
    resona_ui_dots(ui, cx, cy, 34, 34, 225, 270, 11, 11, 3, COL_GRID);
    resona_ui_dots(ui, cx, cy, 34, 34, 225, 270, 11, (uint32_t)lit, 3,
                   COL_CYAN);
    resona_ui_ellipse(ui, cx, cy, 27, 27, COL_CYAN);
    const int32_t a = 225 + 270 * shown / 1000;
    resona_ui_line(ui, cx, cy, cx + scale_q14(22, sin_deg(a)),
                   cy - scale_q14(22, cos_deg(a)), COL_CYAN);
    char num[4];
    s.p->format(num, sizeof(num), "%u", (unsigned)(slot + 1u));
    text_c(ui, cx, cy - 8, 3, COL_INK, num);
    text_c(ui, cx, cy - 52, 1, COL_CYAN, "PRESET");
    char line[64];
    if (s.confirm_save) {
        s.p->format(line, sizeof(line), "OVERWRITE SLOT %u? CUST YES - SEL NO",
                    (unsigned)(slot + 1u));
        text_c(ui, 160, 140, 1, COL_YELLOW, line);
    } else if (used && info.name[0]) {
        s.p->format(line, sizeof(line), "SLOT %u - %s",
                    (unsigned)(slot + 1u), info.name);
        text_c(ui, 160, 140, 1, COL_MUTED, line);
    } else {
        s.p->format(line, sizeof(line), "SLOT %u - %s",
                    (unsigned)(slot + 1u), used ? "USED" : "EMPTY");
        text_c(ui, 160, 140, 1, COL_MUTED, line);
    }
    if (s.active_preset >= 0 && (uint32_t)s.active_preset != slot) {
        s.p->format(line, sizeof(line), "PLAYING SLOT %u",
                    (unsigned)(s.active_preset + 1));
        text_c(ui, 160, 150, 1, COL_MUTED, line);
    } else if ((int32_t)slot == s.active_preset) {
        text_c(ui, 160, 150, 1, COL_CYAN, "PLAYING");
    }
}

// Meter bars on every page: output level vertical on the left edge,
// input level vertical on the right edge. Simple bars, no peak hold,
// red near the top. Levels come from the platform meters() call,
// which reports 0..9 for input and output.
static void draw_meter_bar(const resona_ui *ui, int32_t x, uint8_t level,
                           bool limiter_red = false)
{
    const int32_t top = 34;
    const int32_t seg_h = 11;
    const int32_t gap = 2;
    for (int32_t i = 0; i < 9; ++i) {
        const int32_t y = top + (8 - i) * (seg_h + gap);
        const bool lit = (int32_t)level > i;
        // Top output segment is red only on the exact limiter-hit
        // flag from the module, held briefly so it can be seen.
        const bool red = limiter_red && i == 8;
        const uint16_t c = red ? COL_RED
                           : !lit ? COL_GRID
                           : i >= 7 ? COL_YELLOW : COL_CYAN;
        ui->rect(ui->ctx, x, y, 4, seg_h, c);
    }
}

static void draw_screen(AppState &s)
{
    uint16_t *px = nullptr;
    uint32_t stride = 0u;
    resona_ui *ui = s.p->screen_begin(&px, &stride);
    if (!ui || !px) return;
    (void)px;
    (void)stride;
    static const char *const kTitles[6] = {
        "LOOP+TAIL - LOOP", "LOOP+TAIL - DELAY",
        "LOOP+TAIL - REVERB", "LOOP+TAIL - TUNE",
        "LOOP+TAIL - FADE", "LOOP+TAIL - PRESET",
    };
    static const char *const kCounters[6] = {
        "1/6", "2/6", "3/6", "4/6", "5/6", "6/6"};
    ui->clear(ui->ctx, COL_BG);
    ui->text(ui->ctx, 8, 6, 2, COL_INK, kTitles[s.page]);
    ui->text(ui->ctx, 312 - text_w(1, kCounters[s.page]), 8, 1, COL_MUTED,
             kCounters[s.page]);
    resona_ui_dotline(ui, 8, 28, 311, 28, 3, COL_GRID);
    if (s.page == 5) {
        draw_preset_page(s, ui);
    } else {
        for (uint32_t i = 0; i < P_COUNT; ++i) {
            const Cell &c = kCells[i];
            if (c.page != s.page) continue;
            const int32_t x = cell_x(c.page, c.row, c.col);
            const int32_t y = kRowY[c.row];
            const Mode m = cell_mode(s, c.param);
            if (is_toggle(c.param)) {
                draw_switch(ui, x, y, s.store.values[c.param] >= 0.5f, c.param, m);
            } else if (is_choice(c.param)) {
                draw_choice(ui, x, y, (int32_t)(s.store.values[c.param] + 0.5f),
                            c.param, m);
            } else {
                draw_arc_knob(s, ui, x, y, c.param, m);
            }
        }
    }
    if (s.message_frames > 0 && s.message[0]) {
        text_c(ui, 160, 162, 1, COL_YELLOW, s.message);
    } else if (!s.dsp_ready) {
        ui->rect(ui->ctx, 8, 158, 304, 12, COL_RED);
        char warn[64];
        if (s.playing_name[0])
            s.p->format(warn, sizeof(warn), "PLAYING %s - NOT LOOP+TAIL",
                        s.playing_name);
        else
            s.p->format(warn, sizeof(warn), "NO LOOP+TAIL PRESET PLAYING");
        ui->text(ui->ctx, 14, 160, 1u, COL_INK, warn);
    } else if (s.job_id) {
        text_c(ui, 160, 162, 1, COL_YELLOW,
               s.job_action == RESONA_PROGRAM_SAVE ? "SAVING..." : "LOADING...");
    } else if (s.job_error) {
        text_c(ui, 160, 162, 1, COL_RED,
               s.job_error == -3
                   ? "NOT ENOUGH MEMORY - PRESET NOT LOADED"
                   : "LOAD FAILED - CURRENT PRESET KEEPS PLAYING");
    } else if (s.page == 5) {
        text_c(ui, 160, 162, 1, COL_MUTED, "CUST pick/load - long save - SEL page");
    } else {
        text_c(ui, 160, 162, 1, COL_MUTED, "SEL select - CUST change");
    }
    draw_meter_bar(ui, 0, s.meter_out, s.limiter_frames > 0);
    draw_meter_bar(ui, 316, s.meter_in);
    s.p->screen_present(0, 0, 320, 172);
    s.dirty = false;
}

static int init(void *state, const resona_platform *platform)
{
    AppState *s = static_cast<AppState *>(state);
    s->p = platform;
    s->dsp_ready = false;
    s->dsp_error = RESONA_OK;
    s->active_preset = -1;
    s->playing_name[0] = '\0';
    s->confirm_save = false;
    s->job_id = 0u;
    s->job_action = 0u;
    s->job_slot = 0u;
    s->job_error = 0;
    s->editing = false;
    s->dirty = true;
    s->meter_in = 0u;
    s->meter_out = 0u;
    s->frame_count = 0u;
    s->message[0] = '\0';
    s->message_frames = 0u;
    s->limiter_hit = false;
    s->limiter_frames = 0u;
    s->sync_failed = false;
    s->store_source = 0;
    s->store_corrupt = false;
    store_load(*s);
    s->page = page_of(s->store.selected);
    refresh_chain(*s);
    if (s->store_corrupt)
        set_message(*s, "SETTINGS RESET - STORE CORRUPT");
    if (s->store_source != 0) {
        // Live settings survive boot/install. Sync only to
        // Loop+Tail; another preset keeps warning, no auto write.
        if (s->dsp_ready) sync_all_dsp(*s);
    } else if (s->dsp_ready) {
        // First/corrupt store: preset is truth, defaults must not
        // overwrite a good preset.
        readback_values(*s);
        if (s->store_corrupt)
            set_message(*s, "SETTINGS RESET - STORE CORRUPT");
    }
    draw_screen(*s);
    return 0;
}

static void event(void *state, const resona_app_event *ev)
{
    AppState *s = static_cast<AppState *>(state);
    if (!ev) return;
    switch (ev->kind) {
        case RESONA_APP_EV_INPUT: {
            const resona_event &in = ev->u.input;
            if (in.input == RESONA_INPUT_SELECTOR) {
                s->editing = false;
                s->confirm_save = false;  // any SELECTOR move cancels warning
                s->job_error = 0;         // and clears a stuck preset error
                s->message_frames = 0;
                s->message[0] = '\0';
                if (in.kind == RESONA_EVENT_TURN) {
                    move_selection(*s, in.value);
                } else if (in.kind == RESONA_EVENT_CLICK) {
                    s->page = (uint8_t)((s->page + 1u) % 6u);
                    if (s->page < 5u) s->store.selected = kFirstParam[s->page];
                    store_save(*s);
                    s->dirty = true;
                }
            } else if (in.input == RESONA_INPUT_CUSTOMIZE) {
                if (s->page == 5) {
                    s->editing = false;
                    if (in.kind == RESONA_EVENT_TURN) {
                        s->confirm_save = false;
                        int32_t slot = (int32_t)s->store.preset_slot + (in.value > 0 ? 1 : -1);
                        if (slot < 0) slot = 0;
                        if (slot >= (int32_t)kPresetCount) slot = (int32_t)kPresetCount - 1;
                        s->store.preset_slot = (uint8_t)slot;
                        store_save(*s);
                        s->dirty = true;
                    } else 
                    if (s->confirm_save) {
                        // Approved guard: warn before overwriting a used
                        // slot. CUSTOMIZE click confirms, SELECTOR cancels.
                        if (in.kind == RESONA_EVENT_CLICK) {
                            s->confirm_save = false;
                            save_preset(*s, s->store.preset_slot);
                        }
                    } else if (in.kind == RESONA_EVENT_CLICK) {
                        load_preset(*s, s->store.preset_slot);
                    } else if (in.kind == RESONA_EVENT_LONG) {
                        if (slot_used(*s, s->store.preset_slot, nullptr)) {
                            s->confirm_save = true;
                            s->dirty = true;
                        } else {
                            save_preset(*s, s->store.preset_slot);
                        }
                    }
                } else if (in.kind == RESONA_EVENT_TURN) {
                    s->editing = true;
                    apply_turn(*s, s->store.selected, in.value);
                } else if (in.kind == RESONA_EVENT_CLICK) {
                    s->editing = false;
                    apply_press(*s, s->store.selected);
                } else if (in.kind == RESONA_EVENT_LONG) {
                    s->editing = false;
                    if (is_toggle(s->store.selected)) {
                        set_param(*s, s->store.selected, 0.0f);
                    } else {
                        set_param(*s, s->store.selected, kDef[s->store.selected]);
                    }
                }
            }
            break;
        }
        case RESONA_APP_EV_MIDI: {
            if (ev->u.midi.len >= 3u && ev->u.midi.data) {
                const uint8_t status = ev->u.midi.data[0] & 0xF0u;
                if (status == 0xB0u) {
                    apply_cc(*s, (uint8_t)(ev->u.midi.data[1] & 0x7Fu),
                             (uint8_t)(ev->u.midi.data[2] & 0x7Fu));
                }
            } else if (ev->u.midi.len >= 2u && ev->u.midi.data) {
                const uint8_t status = ev->u.midi.data[0] & 0xF0u;
                if (status == 0xC0u) {
                    load_preset(*s, (uint32_t)(ev->u.midi.data[1] & 0x7Fu));
                }
            }
            break;
        }
        case RESONA_APP_EV_CHANGED: {
            const uint32_t what = ev->u.changed.what;
            if (what == RESONA_CHANGED_PROGRAM_JOB) {
                poll_job(*s);
            } else if (what == RESONA_CHANGED_PRESET) {
                // External recall only; own load job owns readback.
                if (!s->job_id) {
                    refresh_chain(*s);
                    readback_values(*s);
                }
            } else if (what == RESONA_CHANGED_CHAIN ||
                       what == RESONA_CHANGED_EFFECT ||
                       what == RESONA_CHANGED_MODELS) {
                refresh_chain(*s);
            }
            break;
        }
        case RESONA_APP_EV_AUDIO: {
            refresh_chain(*s);
            if (s->dsp_ready) sync_all_dsp(*s);
            break;
        }
        default:
            break;
    }
}

static void frame(void *state, uint32_t ms)
{
    AppState *s = static_cast<AppState *>(state);
    (void)ms;
    poll_job(*s);
    if (s->message_frames > 0 && --s->message_frames == 0) {
        s->job_error = 0;  // error line clears with its message
        s->dirty = true;
    }
    if (s->limiter_frames > 0 && --s->limiter_frames == 0) s->dirty = true;
    // Exact limiter-hit flag: module adds a quarter millisecond
    // to the REVERB TAIL readback while the limiter is rounding.
    // Toggles stay plain 0/1.
    if ((s->frame_count % 3u) == 0u) {
        float v = 0.0f;
        if (s->p->program_effect_param_get(0u, 10u, &v) == RESONA_OK) {
            const int whole = (int)v;
            const bool hit = (v - (float)whole) >= 0.2f;
            if (hit) {
                if (s->limiter_frames == 0) s->dirty = true;
                s->limiter_frames = 15u;  // brief hold, about 0.5 s
            }
            s->limiter_hit = hit;
        }
    }
    // Meters refresh about ten times a second (frame runs about
    // thirty times a second), redrawn only when a level changed.
    if ((++s->frame_count % 3u) == 0u && s->p->meters) {
        uint8_t in_m = 0u, out_m = 0u, cpu_m = 0u;
        s->p->meters(&in_m, &out_m, &cpu_m);
        if (in_m != s->meter_in || out_m != s->meter_out) {
            s->meter_in = in_m;
            s->meter_out = out_m;
            s->dirty = true;
        }
    }
    if (s->dirty) draw_screen(*s);
}

static const resona_app kApp = {
    RESONA_PLATFORM_VERSION, sizeof(resona_app),
    RESONA_APP_ID, RESONA_APP_NAME, RESONA_APP_VERSION,
    sizeof(AppState), 32768u,
    init, event, frame,
};

}  // namespace

extern "C" RESONA_EXPORT const resona_app *resona_app_get(void)
{
    return &kApp;
}
