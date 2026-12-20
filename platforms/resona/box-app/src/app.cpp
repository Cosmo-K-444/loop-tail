// app.cpp: Loop+Tail Box App v0.2.9 (org.looptail.resona-box).
//
// Companion Box App for the Loop+Tail Sound Module
// (org.looptail.resona). Four pages:
//   page 0 LOOP:   REC TIME, REC MODE, LOOP COUNT / THRESHOLD, LOOP LEVEL
//   page 1 DELAY:  DELAY TIME, DELAY TAIL, DELAY / DELAY CHAR
//   page 2 REVERB: REVERB TYPE, REVERB TAIL, REVERB
//   page 3 PRESET: Box preset slots 1 to 50, save and load
// SELECTOR turn: move selection (pages follow); on PRESET, pick a slot
//          click: next page
// CUSTOMIZE turn: change value; click: default / toggle flip;
//          on PRESET, click loads the slot, long saves into it
//
// The App drives the Box preset chain: knobs write to the playing
// preset effect, and the PRESET page loads and saves Box slots.
// Raw MIDI arrives here: fixed CC map CC20..CC32 in parameter order,
// program change 0..49 loads Box slots 1..50. Current values persist
// in app_store; presets themselves live in the Box slots.
#include <resona/libc.h>
#include <resona/math.h>
#include <resona/platform.h>
#include <resona/program.h>
#include <resona/rgb.h>
#include <resona/ui.h>

namespace {

static constexpr uint32_t kStoreMagic = 0x4C543031u;  // 'LT01'
static constexpr uint16_t kStoreVersion = 5u;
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
    P_COUNT,
};

static constexpr float kDef[P_COUNT] = {2.0f, 0.0f, 4.0f, -36.0f, 0.0f, 50.0f,
                                        200.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1000.0f, 1.0f};
static constexpr float kMin[P_COUNT] = {0.5f, 0.0f, 1.0f, -60.0f, 0.0f, 1.0f,
                                        0.0f, 0.0f, 0.0f, -12.0f, 0.0f, 0.0f, 0.0f};
static constexpr float kMax[P_COUNT] = {8.0f, 1.0f, 16.0f, -6.0f, 4.0f, 200.0f,
                                        10000.0f, 1.0f, 4.0f, 12.0f, 5.0f, 10000.0f, 1.0f};
static const char *const kNames[P_COUNT] = {
    "REC TIME", "REC MODE", "LOOP COUNT", "THRESHOLD", "FADE",
    "DELAY TIME", "TAIL", "DELAY", "DELAY CHAR", "OCTAVE",
    "REVERB TYPE", "REVERB TAIL", "REVERB",
};
static const char *const kUnits[P_COUNT] = {
    "s", "", "", "dB", "", "ms", "ms", "", "", "", "", "ms", "",
};
static const char *const kModeChoices[2] = {"FIXED", "AUTO"};
static const char *const kFadeChoices[5] = {"OFF", "DECAY", "BUILD", "EDGE UP", "EDGE DN"};
static const char *const kCharChoices[5] = {"TAPE", "CLEAN", "ANALOG", "CLIMB/DROP", "PITCH"};
static const char *const kTypeChoices[6] = {"ROOM", "HALL", "PLATE", "SPRING", "CLOUD", "SHIMMER"};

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
};
static constexpr int32_t kRowY[2] = {52, 114};
static constexpr uint8_t kFirstParam[3] = {P_RECORD_TIME, P_DELAY_TIME, P_REVERB_TYPE};

static uint8_t row_count(uint8_t page, uint8_t row)
{
    if (page == 0) return row == 0 ? 3 : 2;
    if (page == 1) return row == 0 ? 3 : 2;
    return row == 0 ? 3 : 0;
}

static int32_t cell_x(uint8_t page, uint8_t row, uint8_t col)
{
    const int32_t n = row_count(page, row);
    return 160 - 40 * (n - 1) + 80 * (int32_t)col;
}

static uint8_t page_of(uint32_t param)
{
    return param <= P_FADE ? 0u : param <= P_OCTAVE ? 1u : 2u;
}

static constexpr uint16_t COL_BG = RESONA_RGB(7, 9, 12);
static constexpr uint16_t COL_INK = RESONA_RGB(232, 227, 211);
static constexpr uint16_t COL_MUTED = RESONA_RGB(178, 172, 160);
static constexpr uint16_t COL_GRID = RESONA_RGB(64, 62, 58);
static constexpr uint16_t COL_CYAN = RESONA_RGB(39, 206, 212);
static constexpr uint16_t COL_CYAN_DIM = RESONA_RGB(18, 59, 63);
static constexpr uint16_t COL_YELLOW = RESONA_RGB(224, 190, 59);
static constexpr uint16_t COL_YELLOW_DIM = RESONA_RGB(58, 48, 12);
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

// Version 4 layout, read once to carry current values forward. The
// internal presets in it are dropped: presets live in Box slots now.
struct LtStoreV4 {
    uint32_t magic;
    uint16_t version;
    uint8_t selected;
    uint8_t preset_slot;
    uint8_t preset_used;
    uint8_t current_preset;
    float values[P_COUNT];
    float presets[8][P_COUNT];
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
    uint8_t page;  // 0 LOOP, 1 DELAY, 2 REVERB, 3 PRESET
    bool editing;
    bool dirty;
    uint8_t meter_in;   // platform meter levels 0..9
    uint8_t meter_out;
    uint32_t frame_count;
};

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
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

static void store_load(AppState &s)
{
    LtStore loaded{};
    if (s.p->app_store_read(0u, &loaded, sizeof(loaded)) == RESONA_OK &&
        loaded.magic == kStoreMagic && loaded.version == kStoreVersion) {
        loaded.selected = loaded.selected >= P_COUNT ? 0u : loaded.selected;
        loaded.preset_slot = loaded.preset_slot >= kPresetCount ? 0u : loaded.preset_slot;
        for (uint32_t i = 0; i < P_COUNT; ++i)
            loaded.values[i] = clampf(loaded.values[i], kMin[i], kMax[i]);
        s.store = loaded;
        return;
    }
    // Carry current values forward from the version 4 store. Its
    // internal presets are dropped; presets live in Box slots now.
    LtStoreV4 old{};
    if (s.p->app_store_read(0u, &old, sizeof(old)) == RESONA_OK &&
        old.magic == kStoreMagic && old.version == 4u) {
        store_defaults(s.store);
        s.store.selected = old.selected >= P_COUNT ? 0u : old.selected;
        for (uint32_t i = 0; i < P_COUNT; ++i)
            s.store.values[i] = clampf(old.values[i], kMin[i], kMax[i]);
        return;
    }
    store_defaults(s.store);
}

static void store_save(AppState &s)
{
    s.store.magic = kStoreMagic;
    s.store.version = kStoreVersion;
    (void)s.p->app_store_write(0u, &s.store, sizeof(s.store));
}

// App controls map onto the module's twelve parameters: FADE folds
// into REC MODE (value = mode + fadeKnob * 2), later controls shift
// down. Knobs write to the playing Box preset effect.
static const float kFadeKnob[5] = {0.0f, 16.0f, 40.0f, 64.0f, 88.0f};

static float module_value(const AppState &s, uint32_t module_index)
{
    if (module_index == 1u) {  // REC MODE with FADE folded in
        const int fadeSel = (int)(s.store.values[P_FADE] + 0.5f);
        return kFadeKnob[fadeSel < 0 ? 0 : fadeSel > 4 ? 4 : fadeSel] * 2.0f +
               s.store.values[P_RECORD_MODE];
    }
    return s.store.values[module_index < P_FADE ? module_index : module_index + 1u];
}

static void sync_all_dsp(AppState &s)
{
    if (!s.dsp_ready) return;
    for (uint32_t i = 0; i < 12u; ++i)
        (void)s.p->program_effect_param_set(0u, i, module_value(s, i));
}

static void set_param(AppState &s, uint32_t index, float value)
{
    if (index >= P_COUNT) return;
    value = clampf(value, kMin[index], kMax[index]);
    if (value == s.store.values[index]) return;
    s.store.values[index] = value;
    if (s.dsp_ready) sync_all_dsp(s);
    store_save(s);
    s.dirty = true;
}

// Read the playing preset back into the thirteen controls, unfolding
// FADE from REC MODE. The playing preset is the truth after a load.
static void readback_values(AppState &s)
{
    if (!s.dsp_ready) return;
    for (uint32_t i = 0; i < 12u; ++i) {
        float v = 0.0f;
        if (s.p->program_effect_param_get(0u, i, &v) != RESONA_OK) continue;
        if (i == 1u) {
            const int combined = (int)(v + 0.5f);
            s.store.values[P_RECORD_MODE] = (combined & 1) ? 1.0f : 0.0f;
            const int knob = combined / 2;
            int best = 0;
            for (int f = 1; f < 5; ++f) {
                const float d = knob - kFadeKnob[f];
                const float bd = knob - kFadeKnob[best];
                if ((d < 0 ? -d : d) < (bd < 0 ? -bd : bd)) best = f;
            }
            s.store.values[P_FADE] = (float)best;
        } else {
            const uint32_t idx = i < P_FADE ? i : i + 1u;
            s.store.values[idx] = clampf(v, kMin[idx], kMax[idx]);
        }
    }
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

// The App drives the Box preset chain. It never switches slots on its
// own: if the playing preset is not the Loop+Tail module, the screen
// says so plainly and knobs do not write into another effect.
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
    if (slot >= kPresetCount) return;
    if (!slot_used(s, slot, nullptr)) {
        s.job_error = 0;
        s.dirty = true;
        return;
    }
    submit_job(s, RESONA_PROGRAM_LOAD, slot, nullptr);
}

static void save_preset(AppState &s, uint32_t slot)
{
    if (slot >= kPresetCount || !s.dsp_ready) return;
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
        refresh_chain(s);
        readback_values(s);
    } else if (job.state == RESONA_PROGRAM_FAILED ||
               job.state == RESONA_PROGRAM_CANCELLED) {
        s.job_id = 0u;
        s.job_error = job.result ? job.result : -1;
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
    return param == P_RECORD_MODE || param == P_FADE || param == P_DELAY_CHAR || param == P_REVERB_TYPE;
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
        100.0f, 1.0f, 1.0f, 1.0f, 1.0f, 100.0f, 1.0f};
    const float dir = detents > 0 ? 1.0f : -1.0f;
    set_param(s, param, s.store.values[param] + kStep[param] * dir);
}

static void apply_press(AppState &s, uint32_t param)
{
    if (is_toggle(param)) {
        set_param(s, param, s.store.values[param] >= 0.5f ? 0.0f : 1.0f);
        return;
    }
    set_param(s, param, kDef[param]);
}

// Turning walks the controls, then the PRESET page, then wraps:
// past the last control enters PRESET at slot 1, past slot 8 returns
// to the first control, and the reverse at the other end.
static void move_selection(AppState &s, int32_t detents)
{
    while (detents != 0) {
        const int32_t step = detents > 0 ? 1 : -1;
        detents -= step;
        if (s.page == 3) {
            const int32_t slot = (int32_t)s.store.preset_slot + step;
            if (slot < 0) {
                s.page = 2;
                s.store.selected = (uint8_t)(P_COUNT - 1);
            } else if (slot >= (int32_t)kPresetCount) {
                s.page = 0;
                s.store.selected = 0;
            } else {
                s.store.preset_slot = (uint8_t)slot;
            }
        } else {
            const int32_t sel = (int32_t)s.store.selected + step;
            if (sel < 0) {
                s.page = 3;
                s.store.preset_slot = (uint8_t)(kPresetCount - 1);
            } else if (sel >= (int32_t)P_COUNT) {
                s.page = 3;
                s.store.preset_slot = 0;
            } else {
                s.store.selected = (uint8_t)sel;
                s.page = page_of((uint32_t)sel);
            }
        }
    }
    store_save(s);
    s.dirty = true;
}

// Fixed CC map CC20..CC31 in parameter order. Knobs scale 0..127 over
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
        const int32_t whole = (int32_t)v;
        const int32_t tenth = (int32_t)((v - (float)whole) * 10.0f + 0.5f);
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
                                                         : kTypeChoices;
    const int32_t count = param == P_RECORD_MODE ? 2
                          : param == P_FADE ? 5
                          : param == P_DELAY_CHAR ? 5 : 6;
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
    // Box slots 1..50 as a 10 by 5 grid. Used slots in ink, empty in
    // grey, the playing slot filled, the picked slot framed.
    for (uint32_t slot = 0; slot < kPresetCount; ++slot) {
        const int32_t col = (int32_t)(slot % 10u);
        const int32_t row = (int32_t)(slot / 10u);
        const int32_t x = 20 + col * 31;
        const int32_t y = 44 + row * 20;
        const bool used = slot_used(s, slot, nullptr);
        const bool highlighted = slot == s.store.preset_slot;
        const bool current = (int32_t)slot == s.active_preset;
        if (current) ui->rect(ui->ctx, x - 14, y - 8, 28, 16, COL_CYAN_DIM);
        if (highlighted)
            resona_ui_frame(ui, x - 14, y - 8, 28, 16, 2, COL_CYAN);
        char num[4];
        s.p->format(num, sizeof(num), "%u", (unsigned)(slot + 1u));
        text_c(ui, x, y - 3, 1, used ? COL_INK : COL_GRID, num);
    }
    resona_preset_info info{};
    const bool used = slot_used(s, s.store.preset_slot, &info);
    char line[64];
    if (s.confirm_save) {
        s.p->format(line, sizeof(line), "OVERWRITE SLOT %u? CUST YES - SEL NO",
                    (unsigned)(s.store.preset_slot + 1u));
        text_c(ui, 160, 148, 1, COL_YELLOW, line);
    } else if (used && info.name[0]) {
        s.p->format(line, sizeof(line), "SLOT %u - %s",
                    (unsigned)(s.store.preset_slot + 1u), info.name);
        text_c(ui, 160, 148, 1, COL_MUTED, line);
    } else {
        s.p->format(line, sizeof(line), "SLOT %u - %s",
                    (unsigned)(s.store.preset_slot + 1u),
                    used ? "USED" : "EMPTY");
        text_c(ui, 160, 148, 1, COL_MUTED, line);
    }
}

// Meter bars on every page: output level vertical on the left edge,
// input level vertical on the right edge. Simple bars, no peak hold,
// red near the top. Levels come from the platform meters() call,
// which reports 0..9 for input and output.
static void draw_meter_bar(const resona_ui *ui, int32_t x, uint8_t level)
{
    const int32_t top = 34;
    const int32_t seg_h = 11;
    const int32_t gap = 2;
    for (int32_t i = 0; i < 9; ++i) {
        const int32_t y = top + (8 - i) * (seg_h + gap);
        const bool lit = (int32_t)level > i;
        const uint16_t c = !lit ? COL_GRID
                           : i >= 7 ? COL_RED : COL_CYAN;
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
    static const char *const kTitles[4] = {
        "LOOP+TAIL - LOOP", "LOOP+TAIL - DELAY",
        "LOOP+TAIL - REVERB", "LOOP+TAIL - PRESET",
    };
    static const char *const kCounters[4] = {"1/4", "2/4", "3/4", "4/4"};
    ui->clear(ui->ctx, COL_BG);
    ui->text(ui->ctx, 8, 6, 2, COL_INK, kTitles[s.page]);
    ui->text(ui->ctx, 312 - text_w(1, kCounters[s.page]), 8, 1, COL_MUTED,
             kCounters[s.page]);
    resona_ui_dotline(ui, 8, 28, 311, 28, 3, COL_GRID);
    if (s.page == 3) {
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
    if (!s.dsp_ready) {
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
        char warn[64];
        s.p->format(warn, sizeof(warn), "PRESET JOB ERROR %d", s.job_error);
        text_c(ui, 160, 162, 1, COL_RED, warn);
    } else if (s.page == 3) {
        text_c(ui, 160, 162, 1, COL_MUTED, "SEL pick - CUST load - long save");
    } else {
        text_c(ui, 160, 162, 1, COL_MUTED, "SEL select - CUST change");
    }
    draw_meter_bar(ui, 0, s.meter_out);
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
    store_load(*s);
    s->page = page_of(s->store.selected);
    refresh_chain(*s);
    readback_values(*s);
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
                if (in.kind == RESONA_EVENT_TURN) {
                    move_selection(*s, in.value);
                } else if (in.kind == RESONA_EVENT_CLICK) {
                    s->page = (uint8_t)((s->page + 1u) % 4u);
                    if (s->page < 3u) s->store.selected = kFirstParam[s->page];
                    store_save(*s);
                    s->dirty = true;
                }
            } else if (in.input == RESONA_INPUT_CUSTOMIZE) {
                if (s->page == 3) {
                    s->editing = false;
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
            } else if (what == RESONA_CHANGED_PRESET ||
                       what == RESONA_CHANGED_CHAIN ||
                       what == RESONA_CHANGED_EFFECT ||
                       what == RESONA_CHANGED_MODELS) {
                refresh_chain(*s);
                readback_values(*s);
            }
            break;
        }
        case RESONA_APP_EV_AUDIO: {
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
