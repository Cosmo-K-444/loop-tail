// ui.cpp: three pages, table-driven layout, hand-drawn cells in the
// arc-knob style: circle, dotted arc lit to the value, pointer line;
// toggles as small switches; choices as segments with the choice text.
// The Form owns selection and encoder routing; widgets are never drawn
// by it. Widgets are added in parameter order, so the Form widget id
// is the parameter index.
#include "fold.h"
#include "ui.h"


namespace {

struct Cell {
    uint8_t param;
    uint8_t page;
    uint8_t row;
    uint8_t col;
};
constexpr Cell kCells[P_COUNT] = {
    {P_RECORD_TIME, 0, 0, 0}, {P_RECORD_MODE, 0, 0, 1}, {P_LOOP_COUNT, 0, 0, 2},
    {P_THRESHOLD, 0, 1, 0},
    {P_DELAY_TIME, 1, 0, 0},  {P_DELAY_TAIL, 1, 0, 1},  {P_DELAY_ON, 1, 0, 2},
    {P_DELAY_CHAR, 1, 1, 0},  {P_OCTAVE, 1, 1, 1},
    {P_REVERB_TYPE, 2, 0, 0}, {P_REVERB_TAIL, 2, 0, 1}, {P_REVERB_ON, 2, 0, 2},
};

constexpr int32_t kRowY[2] = {52, 114};
constexpr uint8_t kFirstParam[3] = {P_RECORD_TIME, P_DELAY_TIME, P_REVERB_TYPE};

uint8_t row_count(uint8_t page, uint8_t row)
{
    if (page == 0) return row == 0 ? 3 : 1;
    if (page == 1) return row == 0 ? 3 : 2;
    return row == 0 ? 3 : 0;
}

int32_t cell_x(uint8_t page, uint8_t row, uint8_t col)
{
    const int32_t n = row_count(page, row);
    return 160 - 40 * (n - 1) + 80 * (int32_t)col;
}

const Cell *cell_for(uint32_t param)
{
    for (uint32_t i = 0; i < P_COUNT; ++i)
        if (kCells[i].param == param) return &kCells[i];
    return nullptr;
}

int knob_slot(uint32_t param)
{
    switch (param) {
        case P_RECORD_TIME: return 0;
        case P_LOOP_COUNT: return 1;
        case P_THRESHOLD: return 2;
        case P_DELAY_TIME: return 4;
        case P_DELAY_TAIL: return 5;
        case P_REVERB_TAIL: return 6;
        default: return -1;
    }
}

int toggle_slot(uint32_t param)
{
    switch (param) {
        case P_DELAY_ON: return 0;
        case P_REVERB_ON: return 1;
        default: return -1;
    }
}

int choice_slot(uint32_t param)
{
    switch (param) {
        case P_RECORD_MODE: return 0;
        case P_DELAY_CHAR: return 1;
        case P_REVERB_TYPE: return 2;
        default: return -1;
    }
}

const char *const *choices_for(uint32_t param, int32_t &count)
{
    switch (param) {
        case P_RECORD_MODE: count = 2; return kRecordModeChoices;
        case P_DELAY_CHAR: count = 5; return kDelayCharChoices;
        default: count = 6; return kReverbTypeChoices;
    }
}

constexpr uint16_t kBrightBlue = 0x055Fu;  // RGB565 bright blue
constexpr uint16_t kBrightBlueDim = 0x014Du;
uint16_t ink_mode(resona::ui::Mode m, uint16_t rest)
{
    return m == resona::ui::Rest ? rest : kBrightBlue;
}

resona::ui::Mode cell_mode(const Screen &s, uint32_t param)
{
    if ((int)param != s.form.selected()) return resona::ui::Rest;
    return s.editing_ ? resona::ui::Editing : resona::ui::Selected;
}

void draw_arc_knob(const resona_ui *ui, int32_t cx, int32_t cy,
                   const resona::ui::Knob &k, resona::ui::Mode m)
{
    using namespace resona::ui;
    const uint16_t line = ink_mode(m, col::INK);
    const int32_t shown = k.shown;
    const int32_t lit = shown > 0 ? (shown * 10 + 500) / 1000 + 1 : 0;
    resona_ui_dots(ui, cx, cy, 14, 14, 225, 270, 11, 11, 2, col::GRID);
    resona_ui_dots(ui, cx, cy, 14, 14, 225, 270, 11, (uint32_t)lit, 2,
                   ink_mode(m, kBrightBlue));
    resona_ui_ellipse(ui, cx, cy, 11, 11, line);
    const int32_t a = 225 + 270 * shown / 1000;
    const int32_t px = cx + detail::scale(9, detail::sin_deg(a));
    const int32_t py = cy - detail::scale(9, detail::cos_deg(a));
    resona_ui_line(ui, cx, cy, px, py, ink_mode(m, kBrightBlue));

    char num[20];
    char name[24];
    int32_t n = 0;
    int32_t digits = 0;
    const char *label = k.label();
    k.format(num, sizeof(num));
    for (; label[n] && n < 16; ++n) name[n] = label[n];
    name[n] = 0;
    while (num[digits] && num[digits] != ' ') ++digits;
    num[digits] = 0;
    const int32_t uw = k.unit_[0] ? detail::text_w(1, k.unit_) + 3 : 0;
    const bool fits = detail::text_w(2, num) + uw <= 72;
    const uint32_t sc = fits ? 2 : 1;
    const int32_t nw = detail::text_w(sc, num);
    const int32_t left = cx - (nw + uw) / 2;
    const uint16_t c = m == Rest ? col::INK : line;
    detail::text_c(ui, cx, cy - 22, 1, m == Rest ? col::MUTED : line, name);
    ui->text(ui->ctx, left, cy + 18, sc, c, num);
    if (uw) {
        ui->text(ui->ctx, left + nw + 3, cy + 18 + (sc == 2 ? 7 : 0), 1,
                 col::MUTED, k.unit_);
    }
}

void draw_switch(const resona_ui *ui, int32_t cx, int32_t cy, bool on,
                 const char *name, resona::ui::Mode m)
{
    using namespace resona::ui;
    const uint16_t line = ink_mode(m, on ? col::INK : col::MUTED);
    resona_ui_frame(ui, cx - 18, cy - 6, 36, 12, 1, line);
    if (on) ui->rect(ui->ctx, cx - 17, cy - 5, 34, 10, kBrightBlueDim);
    ui->rect(ui->ctx, on ? cx + 6 : cx - 18, cy - 6, 12, 12, line);
    detail::text_c(ui, cx, cy - 22, 1, m == Rest ? col::MUTED : line, name);
    detail::text_c(ui, cx, cy + 18, 1, on ? kBrightBlue : col::MUTED,
                   on ? "ON" : "OFF");
}

void draw_choice(const resona_ui *ui, int32_t cx, int32_t cy, int32_t choice,
                 const char *name, const char *const *choices, int32_t count,
                 resona::ui::Mode m)
{
    using namespace resona::ui;
    const uint16_t line = ink_mode(m, col::INK);
    const int32_t top = cy - 12;
    if (choice < 0) choice = 0;
    if (choice > count - 1) choice = count - 1;
    const int32_t segW = count <= 3 ? 12 : 8;
    const int32_t gap = 4;
    const int32_t total = count * segW + (count - 1) * gap;
    for (int32_t i = 0; i < count; ++i) {
        const int32_t x = cx - total / 2 + i * (segW + gap);
        if (i == choice) {
            ui->rect(ui->ctx, x, top, segW, 10, ink_mode(m, kBrightBlue));
        } else {
            resona_ui_frame(ui, x, top, segW, 10, 1, col::GRID);
        }
    }
    detail::text_c(ui, cx, cy + 18, 1, m == Rest ? col::MUTED : line, name);
    const char *txt = choices[choice];
    const int32_t w2 = resona_ui_text_width(2, txt);
    const uint32_t sc = w2 <= 72 ? 2 : 1;
    detail::text_c(ui, cx, cy + 30, sc, m == Rest ? col::INK : line, txt);
}

int write_int(char *dst, int v)
{
    char tmp[12];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; ++i) dst[i] = tmp[n - 1 - i];
    return n;
}

}  // namespace

void screen_init(Screen &s, const char *title)
{
    s.form.init(title);
    s.editing_ = 0;
    s.activeLayers = 0;
    s.maxLayers = 0;
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        const Cell *c = cell_for(i);
        if (!c) continue;
        const int32_t x = cell_x(c->page, c->row, c->col);
        const int32_t y = kRowY[c->row];
        const int ks = knob_slot(i);
        const int ts = toggle_slot(i);
        const int cs = choice_slot(i);
        if (ks >= 0) {
            // DELAY TIME stored value folds boosts; the standalone
            // knob itself stays 1..1000 ms.
            const float kmax = i == P_DELAY_TIME ? 1000.0f : kParams[i].max;
            s.knob[ks].init(x, y, kParams[i].name, kParams[i].min, kmax,
                            kParams[i].def, kParams[i].unit);
            if (kParams[i].min > 0.0f && kParams[i].max >= 20.0f * kParams[i].min)
                s.knob[ks].log_scale();
            if (i == P_LOOP_COUNT) s.knob[ks].step(1.0f);
            if (i == P_RECORD_TIME) s.knob[ks].step(0.1f);
            s.form.add(&s.knob[ks], c->page);
        } else if (ts >= 0) {
            s.toggle[ts].init(x - 6, y, kParams[i].name, kParams[i].def >= 0.5f);
            s.form.add(&s.toggle[ts], c->page);
        } else if (cs >= 0) {
            int32_t choiceCount = 0;
            choices_for(i, choiceCount);
            float choiceDef = kParams[i].def;
            if (i == P_RECORD_MODE) {
                int mode = 0, fadeSel = 0, tailCurve = 2;
                float strengths[4];
                fold::decode_rec_mode(choiceDef, mode, fadeSel, strengths,
                                      tailCurve);
                choiceDef = (float)mode;
            }
            s.choice[cs].init(x, y, kParams[i].name, 0.0f,
                              (float)(choiceCount - 1),
                              choiceDef, kParams[i].unit);
            s.choice[cs].step(1.0f);
            s.form.add(&s.choice[cs], c->page);
        }
    }
    s.form.settle();
}

void screen_set(Screen &s, uint32_t index, float value)
{
    if (index >= P_COUNT) return;
    // Folded codes display as their base choice or toggle.
    if (index == P_RECORD_MODE) {
        int mode = 0, fadeSel = 0, tailCurve = 2;
        float strengths[4];
        fold::decode_rec_mode(value, mode, fadeSel, strengths, tailCurve);
        value = (float)mode;
    } else if (index == P_DELAY_CHAR || index == P_REVERB_TYPE) {
        int choice = 0;
        float a = 0.0f, b = 0.0f;
        fold::decode_choice_tune(value, index == P_DELAY_CHAR ? 5 : 6,
                                 choice, a, b, 100.0f, 100.0f);
        value = (float)choice;
    } else if (index == P_DELAY_TIME) {
        float a = 0.0f, b = 0.0f;
        fold::decode_delay_time(value, value, a, b);
    } else if (index == P_OCTAVE) {
        float oct = 0.0f, a = 0.0f, b = 0.0f;
        fold::decode_octave(value, oct, a, b);
        value = oct;
    }
    if (index == P_RECORD_TIME) {
        if (!(value >= -1.0e30f && value <= 1.0e30f)) value = 2.0f;
        int tenths = (int)((value < 0.5f ? 0.5f : value > 8.0f ? 8.0f : value) * 10.0f + 0.5f);
        value = (float)tenths * 0.1f;
    } else if (index == P_OCTAVE) {
        static const float steps[7] = {-12.0f,-7.0f,-5.0f,0.0f,5.0f,7.0f,12.0f};
        float best = steps[0], dist = value > best ? value - best : best - value;
        for (int i = 1; i < 7; ++i) { float d = value > steps[i] ? value - steps[i] : steps[i] - value; if (d < dist) { dist = d; best = steps[i]; } }
        value = best;
    }
    const int ks = knob_slot(index);
    const int ts = toggle_slot(index);
    const int cs = choice_slot(index);
    if (ks >= 0) s.knob[ks].set(value);
    else if (ts >= 0) s.toggle[ts].set(value >= 0.5f);
    else if (cs >= 0) s.choice[cs].set(value);
}

void screen_set_status(Screen &s, int activeLayers, int maxLayers)
{
    s.activeLayers = activeLayers;
    s.maxLayers = maxLayers;
}

void screen_tick(Screen &s)
{
    s.form.tick();
}

void screen_draw(const Screen &s, const resona_ui *ui)
{
    using namespace resona::ui;
    const uint8_t page = (uint8_t)s.form.page();
    const char *title = page == 0 ? "LOOP+TAIL - LOOP"
                        : page == 1 ? "LOOP+TAIL - DELAY"
                                    : "LOOP+TAIL - REVERB";
    ui->clear(ui->ctx, col::BG);
    ui->text(ui->ctx, 8, 6, 2, col::INK, title);
    detail::text_r(ui, 312, 8, 1, col::MUTED,
                   page == 0 ? "1/3" : page == 1 ? "2/3" : "3/3");
    detail::dotted_rule(ui, 28, col::GRID);
    for (uint32_t i = 0; i < P_COUNT; ++i) {
        const Cell *c = cell_for(i);
        if (!c || c->page != page) continue;
        const int32_t x = cell_x(c->page, c->row, c->col);
        const int32_t y = kRowY[c->row];
        const Mode m = cell_mode(s, i);
        const int ks = knob_slot(i);
        const int ts = toggle_slot(i);
        const int cs = choice_slot(i);
        if (ks >= 0) {
            draw_arc_knob(ui, x, y, s.knob[ks], m);
        } else if (ts >= 0) {
            draw_switch(ui, x, y, s.toggle[ts].value() >= 0.5f, kParams[i].name, m);
        } else if (cs >= 0) {
            int32_t count = 0;
            const char *const *choices = choices_for(i, count);
            draw_choice(ui, x, y, (int32_t)(s.choice[cs].value() + 0.5f),
                        kParams[i].name, choices, count, m);
        }
    }
    char status[48];
    {
        const char *head = "LAYERS ";
        const char *tail = " - SEL select - CUST change";
        int at = 0;
        for (const char *c = head; *c; ++c) status[at++] = *c;
        at += write_int(status + at, s.activeLayers);
        status[at++] = '/';
        at += write_int(status + at, s.maxLayers);
        for (const char *c = tail; *c; ++c) status[at++] = *c;
        status[at] = 0;
    }
    detail::text_c(ui, 160, 162, 1, col::MUTED, status);
}

int screen_event(Screen &s, const resona_event &e)
{
    if (e.input == RESONA_INPUT_SELECTOR && e.kind == RESONA_EVENT_TURN) {
        const int cur = s.form.selected();
        int32_t target = ((int32_t)cur + e.value) % (int32_t)P_COUNT;
        if (target < 0) target += (int32_t)P_COUNT;
        const Cell *tc = cell_for((uint32_t)target);
        if (tc && tc->page != s.form.page()) {
            // Click forward until the target page shows; selection lands
            // on that page's first parameter, then turn within the page.
            for (int guard = 0; guard < 3 && s.form.page() != tc->page; ++guard) {
                resona_event click = e;
                click.kind = RESONA_EVENT_CLICK;
                click.value = 1;
                s.form.handle(click);
            }
            const int first = kFirstParam[tc->page];
            if (target != first) {
                resona_event turn = e;
                turn.value = target - first;
                s.form.handle(turn);
            }
        } else {
            s.form.handle(e);
        }
        s.editing_ = 0;
        return -1;
    }
    const int changed = s.form.handle(e);
    if (e.input == RESONA_INPUT_SELECTOR) {
        s.editing_ = 0;
    } else if (e.input == RESONA_INPUT_CUSTOMIZE) {
        s.editing_ = (e.kind == RESONA_EVENT_TURN && changed >= 0) ? 1 : 0;
    }
    return changed;
}

float screen_value(const Screen &s, uint32_t index)
{
    if (index >= P_COUNT) return 0.0f;
    const int ks = knob_slot(index);
    const int ts = toggle_slot(index);
    const int cs = choice_slot(index);
    if (ks >= 0) {
        float value = s.knob[ks].value();
        if (index == P_RECORD_TIME) {
            if (!(value >= -1.0e30f && value <= 1.0e30f)) value = 2.0f;
            int tenths = (int)((value < 0.5f ? 0.5f : value > 8.0f ? 8.0f : value) * 10.0f + 0.5f);
            value = (float)tenths * 0.1f;
        } else if (index == P_OCTAVE) {
            static const float steps[7] = {-12.0f,-7.0f,-5.0f,0.0f,5.0f,7.0f,12.0f};
            float best = steps[0], dist = value > best ? value - best : best - value;
            for (int i = 1; i < 7; ++i) { float d = value > steps[i] ? value - steps[i] : steps[i] - value; if (d < dist) { dist = d; best = steps[i]; } }
            value = best;
        }
        return value;
    }
    if (ts >= 0) return s.toggle[ts].value();
    if (cs >= 0) return s.choice[cs].value();
    return 0.0f;
}
