// app.cpp: Loop+Tail Box App v0.2.6 (org.looptail.resona-box).
//
// Companion Box App for the Loop+Tail Sound Module
// (org.looptail.resona). Four pages:
//   page 0 LOOP:   REC TIME, REC MODE, LOOP COUNT / THRESHOLD, LOOP LEVEL
//   page 1 DELAY:  DELAY TIME, DELAY TAIL, DELAY / DELAY CHAR
//   page 2 REVERB: REVERB TYPE, REVERB TAIL, REVERB
//   page 3 PRESET: 8 internal preset slots, save and load
// SELECTOR turn: move selection (pages follow); on PRESET, pick a slot
//          click: next page
// CUSTOMIZE turn: change value; click: default / toggle flip;
//          on PRESET, click loads the slot, long saves into it
//
// The App drives the installed module through the effects graph and is
// the single writer while it owns audio. Raw MIDI arrives here:
// fixed CC map CC20..CC31 in parameter order, program change 0..7
// loads internal presets. Settings and presets persist in app_store.
// TLMan preset manager talks SysEx: F0 7D 54 4C 01 cmd seq payload
// checksum F7. Commands 01 current, 02 list, 03 read slot, 04 write
// slot, 05 load slot, 06 save current into slot, 07 set current.
// Replies use cmd|0x40, then a status byte (0 ok, 1 bad slot,
// 2 empty slot, 3 bad payload). Values are scaled integers, each
// sent as two 7-bit bytes, high first: (value - min) * scale, with
// scale 1000 for REC TIME, 100 for THRESHOLD, 10 for DELAY TIME,
// 1 for every other control. Checksum is the sum of every byte
// after F0 and before the checksum, modulo 128.
#include <resona/effects.hpp>
#include <resona/libc.h>
#include <resona/math.h>
#include <resona/platform.h>
#include <resona/rgb.h>
#include <resona/ui.h>

namespace {

static constexpr uint32_t kStoreMagic = 0x4C543031u;  // 'LT01'
static constexpr uint16_t kStoreVersion = 4u;
static constexpr const char *kPackId = "org.looptail.resona";
static constexpr const char *kPackVersion = "0.2.5";
// Pinned full-package CRC: the Box may hold more than one stored copy
// of the module (preset imports), and an unpinned lookup then fails
// with ERR_PACK_AMBIGUOUS (-13). Update when the module is rebuilt.
static constexpr uint32_t kPackCrc = 2136380891u;
static constexpr uint32_t kPresetCount = 8u;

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
    uint8_t preset_slot;   // highlighted slot on PRESET page
    uint8_t preset_used;   // bitmask of saved slots
    uint8_t current_preset;  // last loaded slot, 0xFF = none
    float values[P_COUNT];
    float presets[kPresetCount][P_COUNT];
};

struct AppState {
    const resona_platform *p;
    resona::Effects fx;
    uint32_t handle;
    bool dsp_ready;
    int dsp_error;
    LtStore store;
    uint8_t page;  // 0 LOOP, 1 DELAY, 2 REVERB, 3 PRESET
    bool editing;
    bool dirty;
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
    st.preset_used = 0u;
    st.current_preset = 0xFFu;
    for (uint32_t i = 0; i < P_COUNT; ++i) st.values[i] = kDef[i];
    for (uint32_t s = 0; s < kPresetCount; ++s)
        for (uint32_t i = 0; i < P_COUNT; ++i) st.presets[s][i] = kDef[i];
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
        for (uint32_t sl = 0; sl < kPresetCount; ++sl)
            for (uint32_t i = 0; i < P_COUNT; ++i)
                loaded.presets[sl][i] = clampf(loaded.presets[sl][i], kMin[i], kMax[i]);
        s.store = loaded;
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
// into REC MODE (value = mode + fade * 2), later controls shift down.
static void sync_all_dsp(AppState &s)
{
    if (!s.dsp_ready) return;
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        if (i == P_FADE) continue;
        if (i == P_RECORD_MODE) {
            static const float kFadeKnob[5] = {0.0f, 16.0f, 40.0f, 64.0f, 88.0f};
            const int fadeSel = (int)(s.store.values[P_FADE] + 0.5f);
            s.fx.param(s.handle, 1u,
                       kFadeKnob[fadeSel < 0 ? 0 : fadeSel > 4 ? 4 : fadeSel] * 2.0f +
                           s.store.values[P_RECORD_MODE]);
        } else {
            s.fx.param(s.handle, i < P_FADE ? i : i - 1u, s.store.values[i]);
        }
    }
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

static void load_preset(AppState &s, uint32_t slot)
{
    if (slot >= kPresetCount) return;
    if (!(s.store.preset_used & (1u << slot))) return;
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        s.store.values[i] = s.store.presets[slot][i];
    }
    s.store.current_preset = (uint8_t)slot;
    sync_all_dsp(s);
    store_save(s);
    s.dirty = true;
}

static void save_preset(AppState &s, uint32_t slot)
{
    if (slot >= kPresetCount) return;
    for (uint32_t i = 0; i < P_COUNT; ++i)
        s.store.presets[slot][i] = s.store.values[i];
    s.store.preset_used |= (uint8_t)(1u << slot);
    s.store.current_preset = (uint8_t)slot;
    store_save(s);
    s.dirty = true;
}

static void connect_dsp(AppState &s)
{
    if (s.handle) {
        s.fx.clear_routes();
        (void)s.fx.commit();
        (void)s.fx.destroy(s.handle);
        s.handle = 0u;
    } else {
        s.dsp_error = s.fx.begin(s.p);
        if (s.dsp_error != RESONA_OK) {
            s.dsp_ready = false;
            return;
        }
    }
    s.dsp_ready = false;
    s.fx.clear_error();
    s.handle = s.fx.pack(kPackId, kPackVersion, kPackCrc);
    if (!s.handle) {
        s.fx.clear_error();
        s.handle = s.fx.pack(kPackId, kPackVersion);
    }
    if (!s.handle && (s.fx.error() == RESONA_ERR_PACK_ID ||
                      s.fx.error() == RESONA_ERR_PACK_VERSION)) {
        s.fx.clear_error();
        s.handle = s.fx.pack(kPackId);
    }
    if (!s.handle) {
        s.dsp_error = s.fx.error();
        if (s.p->log) s.p->log("Loop+Tail: DSP pack not found");
        return;
    }
    s.fx.clear_routes();
    s.fx.connect(s.fx.Guitar, s.handle, 1.0f, 0u, 0u);
    s.fx.output(s.handle, 1.0f);
    s.fx.capture(s.handle, 1.0f);
    s.fx.connect(s.fx.Usb, s.fx.Output, 1.0f, 0u, 0u);
    s.fx.connect(s.fx.Usb, s.fx.Output, 1.0f, 1u, 1u);
    s.dsp_error = s.fx.commit();
    if (s.dsp_error == RESONA_OK) {
        (void)s.fx.enable(s.handle, true);
        s.dsp_ready = true;
        sync_all_dsp(s);
    }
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


// TLMan SysEx protocol v1 (see header comment). Scaling table must
// match tools/tlman/tlman.py.
static constexpr float kScale[P_COUNT] = {
    1000.0f, 1.0f, 1.0f, 100.0f, 1.0f, 10.0f, 1.0f,
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
static constexpr uint8_t kSysexVersion = 1u;

static uint32_t encode_value(uint32_t param, float v)
{
    const float scaled = (clampf(v, kMin[param], kMax[param]) - kMin[param]) *
                         kScale[param];
    return (uint32_t)(scaled + 0.5f);
}

static float decode_value(uint32_t param, uint32_t code)
{
    return clampf(kMin[param] + (float)code / kScale[param], kMin[param],
                  kMax[param]);
}

static uint32_t put_values(uint8_t *out, const float *values)
{
    uint32_t n = 0u;
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        const uint32_t code = encode_value(i, values[i]);
        out[n++] = (uint8_t)((code >> 7) & 0x7Fu);
        out[n++] = (uint8_t)(code & 0x7Fu);
    }
    return n;
}

static bool get_values(const uint8_t *in, float *values)
{
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        const uint32_t code =
            ((uint32_t)(in[i * 2u] & 0x7Fu) << 7) | (uint32_t)(in[i * 2u + 1u] & 0x7Fu);
        const uint32_t maxCode = encode_value(i, kMax[i]);
        if (code > maxCode) return false;
        values[i] = decode_value(i, code);
    }
    return true;
}

static void sysex_reply(AppState &s, uint32_t port, uint8_t cmd, uint8_t seq,
                        uint8_t status, const uint8_t *payload, uint32_t payloadLen)
{
    uint8_t out[64];
    uint32_t n = 0u;
    out[n++] = 0xF0u;
    out[n++] = 0x7Du;
    out[n++] = 0x54u;  // 'T'
    out[n++] = 0x4Cu;  // 'L'
    out[n++] = kSysexVersion;
    out[n++] = (uint8_t)(cmd | 0x40u);
    out[n++] = (uint8_t)(seq & 0x7Fu);
    out[n++] = status;
    for (uint32_t i = 0; i < payloadLen && n < sizeof(out) - 2u; ++i)
        out[n++] = (uint8_t)(payload[i] & 0x7Fu);
    uint32_t sum = 0u;
    for (uint32_t i = 1u; i < n; ++i) sum += out[i];
    out[n++] = (uint8_t)(sum & 0x7Fu);
    out[n++] = 0xF7u;
    if (s.p->midi_send) s.p->midi_send(port, out, n);
}

// Returns true when the message was a TLMan SysEx frame.
static bool apply_sysex(AppState &s, uint32_t port, const uint8_t *data,
                        uint32_t len)
{
    if (len < 9u || data[0] != 0xF0u || data[1] != 0x7Du || data[2] != 0x54u ||
        data[3] != 0x4Cu || data[len - 1u] != 0xF7u)
        return false;
    const uint8_t cmd = data[5];
    const uint8_t seq = data[6];
    if (data[4] != kSysexVersion) {
        sysex_reply(s, port, cmd, seq, 3u, nullptr, 0u);
        return true;
    }
    uint32_t sum = 0u;
    for (uint32_t i = 1u; i + 2u < len; ++i) sum += data[i];
    if ((uint8_t)(sum & 0x7Fu) != data[len - 2u]) {
        sysex_reply(s, port, cmd, seq, 3u, nullptr, 0u);
        return true;
    }
    const uint8_t *payload = data + 7u;
    const uint32_t payloadLen = len - 9u;
    uint8_t body[40];
    switch (cmd) {
        case 1u: {  // current settings
            if (payloadLen != 0u) break;
            body[0] = s.store.current_preset == 0xFFu
                          ? 0x7Fu
                          : s.store.current_preset;
            const uint32_t n = put_values(body + 1u, s.store.values);
            sysex_reply(s, port, cmd, seq, 0u, body, n + 1u);
            return true;
        }
        case 2u: {  // list slots
            if (payloadLen != 0u) break;
            body[0] = s.store.preset_used;
            body[1] = s.store.current_preset == 0xFFu
                          ? 0x7Fu
                          : s.store.current_preset;
            body[2] = (uint8_t)kPresetCount;
            sysex_reply(s, port, cmd, seq, 0u, body, 3u);
            return true;
        }
        case 3u: {  // read slot
            if (payloadLen != 1u) break;
            const uint32_t slot = payload[0];
            if (slot >= kPresetCount) {
                sysex_reply(s, port, cmd, seq, 1u, nullptr, 0u);
                return true;
            }
            body[0] = (uint8_t)slot;
            body[1] = (s.store.preset_used & (1u << slot)) ? 1u : 0u;
            const uint32_t n = put_values(body + 2u, s.store.presets[slot]);
            sysex_reply(s, port, cmd, seq, 0u, body, n + 2u);
            return true;
        }
        case 4u: {  // write slot
            if (payloadLen != 1u + P_COUNT * 2u) break;
            const uint32_t slot = payload[0];
            if (slot >= kPresetCount) {
                sysex_reply(s, port, cmd, seq, 1u, nullptr, 0u);
                return true;
            }
            float values[P_COUNT];
            if (!get_values(payload + 1u, values)) break;
            for (uint32_t i = 0; i < P_COUNT; ++i)
                s.store.presets[slot][i] = values[i];
            s.store.preset_used |= (uint8_t)(1u << slot);
            store_save(s);
            s.dirty = true;
            body[0] = (uint8_t)slot;
            body[1] = s.store.preset_used;
            sysex_reply(s, port, cmd, seq, 0u, body, 2u);
            return true;
        }
        case 5u: {  // load slot
            if (payloadLen != 1u) break;
            const uint32_t slot = payload[0];
            if (slot >= kPresetCount) {
                sysex_reply(s, port, cmd, seq, 1u, nullptr, 0u);
                return true;
            }
            if (!(s.store.preset_used & (1u << slot))) {
                sysex_reply(s, port, cmd, seq, 2u, nullptr, 0u);
                return true;
            }
            load_preset(s, slot);
            body[0] = (uint8_t)slot;
            sysex_reply(s, port, cmd, seq, 0u, body, 1u);
            return true;
        }
        case 6u: {  // save current into slot
            if (payloadLen != 1u) break;
            const uint32_t slot = payload[0];
            if (slot >= kPresetCount) {
                sysex_reply(s, port, cmd, seq, 1u, nullptr, 0u);
                return true;
            }
            save_preset(s, slot);
            body[0] = (uint8_t)slot;
            body[1] = s.store.preset_used;
            sysex_reply(s, port, cmd, seq, 0u, body, 2u);
            return true;
        }
        case 7u: {  // set current settings
            if (payloadLen != P_COUNT * 2u) break;
            float values[P_COUNT];
            if (!get_values(payload, values)) break;
            for (uint32_t i = 0; i < P_COUNT; ++i)
                s.store.values[i] = values[i];
            s.store.current_preset = 0xFFu;
            sync_all_dsp(s);
            store_save(s);
            s.dirty = true;
            sysex_reply(s, port, cmd, seq, 0u, nullptr, 0u);
            return true;
        }
        default:
            break;
    }
    sysex_reply(s, port, cmd, seq, 3u, nullptr, 0u);
    return true;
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
    for (uint32_t slot = 0; slot < kPresetCount; ++slot) {
        const int32_t col = (int32_t)(slot % 4u);
        const int32_t row = (int32_t)(slot / 4u);
        const int32_t x = 40 + col * 80;
        const int32_t y = 52 + row * 62;
        const bool used = (s.store.preset_used & (1u << slot)) != 0;
        const bool highlighted = slot == s.store.preset_slot;
        const bool current = slot == s.store.current_preset;
        const uint16_t line = highlighted ? COL_CYAN : used ? COL_INK : COL_GRID;
        resona_ui_frame(ui, x - 30, y - 18, 60, 36, highlighted ? 2 : 1, line);
        if (current) ui->rect(ui->ctx, x - 29, y - 17, 58, 34, COL_CYAN_DIM);
        char num[4];
        s.p->format(num, sizeof(num), "%u", (unsigned)(slot + 1u));
        text_c(ui, x, y - 8, 2, used ? COL_INK : COL_MUTED, num);
        text_c(ui, x, y + 22, 1, used ? COL_MUTED : COL_GRID,
               used ? "SAVED" : "EMPTY");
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
        char warn[48];
        s.p->format(warn, sizeof(warn), "DSP NOT RUNNING - ERROR %d", s.dsp_error);
        ui->text(ui->ctx, 14, 160, 1u, COL_INK, warn);
    } else if (s.page == 3) {
        text_c(ui, 160, 162, 1, COL_MUTED, "SEL pick - CUST load - long save");
    } else {
        text_c(ui, 160, 162, 1, COL_MUTED, "SEL select - CUST change");
    }
    s.p->screen_present(0, 0, 320, 172);
    s.dirty = false;
}

static int init(void *state, const resona_platform *platform)
{
    AppState *s = static_cast<AppState *>(state);
    s->p = platform;
    s->handle = 0u;
    s->dsp_ready = false;
    s->dsp_error = RESONA_OK;
    s->editing = false;
    s->dirty = true;
    store_load(*s);
    s->page = page_of(s->store.selected);
    connect_dsp(*s);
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
                    if (in.kind == RESONA_EVENT_CLICK) {
                        load_preset(*s, s->store.preset_slot);
                    } else if (in.kind == RESONA_EVENT_LONG) {
                        save_preset(*s, s->store.preset_slot);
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
            if (ev->u.midi.data && ev->u.midi.len >= 1u &&
                ev->u.midi.data[0] == 0xF0u) {
                (void)apply_sysex(*s, ev->u.midi.port, ev->u.midi.data,
                                  ev->u.midi.len);
            } else if (ev->u.midi.len >= 3u && ev->u.midi.data) {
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
            if (ev->u.changed.what == RESONA_CHANGED_MODELS) {
                connect_dsp(*s);
                s->dirty = true;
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
