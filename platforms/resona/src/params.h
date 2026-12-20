// params.h: the twelve parameters, in design order. Values arrive via
// set_param(), driven by the platform MIDI mapping; the module never
// sees raw MIDI bytes. A module can have up to 12 parameters; the pitch
// direction folds into the delay character choice (PITCH+ / PITCH-).
#ifndef PARAMS_H
#define PARAMS_H

#include <stdint.h>

#include <resona/module.h>

enum Param : uint32_t {
    P_RECORD_TIME,
    P_RECORD_MODE,
    P_LOOP_COUNT,
    P_THRESHOLD,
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

// name (12 characters at most), minimum, maximum, default, unit
const resona_param kParams[P_COUNT] = {
    {"REC TIME", 0.5f, 8.0f, 2.0f, "s"},
    {"REC MODE", 0.0f, 9000000.0f, 6195070.0f, ""},
    {"LOOP COUNT", 0.0f, 16.0f, 4.0f, ""},
    {"THRESHOLD", -60.0f, -6.0f, -36.0f, "dB"},
    {"DELAY TIME", 1.0f, 2100000.0f, 400.0f, "ms"},
    {"TAIL", 0.0f, 10000.0f, 200.0f, "ms"},
    {"DELAY", 0.0f, 1.0f, 1.0f, ""},
    {"DELAY CHAR", 0.0f, 20000.0f, 0.0f, ""},
    {"OCTAVE", -12.0f, 50000.0f, 12.0f, ""},
    {"REVERB TYPE", 0.0f, 20000.0f, 1.0f, ""},
    {"REVERB TAIL", 0.0f, 10000.0f, 1000.0f, "ms"},
    {"REVERB", 0.0f, 1.0f, 1.0f, ""},
};

// Extra knobs fold into stored values; see fold.h for the exact
// packing and old-preset defaults. Ranges above cover folded codes;
// the Box App presents every knob separately on LOOP, DELAY,
// REVERB, TUNE and FADE pages.
const char *const kRecordModeChoices[] = {"FIXED", "AUTO"};
const char *const kDelayCharChoices[] = {"TAPE", "CLEAN", "ANALOG", "CLIMB/DROP", "PITCH"};
const char *const kReverbTypeChoices[] = {"ROOM", "HALL", "PLATE", "SPRING", "CLOUD", "SHIMMER"};

const resona_param_ext kParamExt[P_COUNT] = {
    {0, 0.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},  // folded code (mode + fade + strengths)
    {RESONA_PARAM_STEPPED, 1.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},  // folded code (delay ms + boosts)
    {0, 0.0f, 0, nullptr},
    {RESONA_PARAM_TOGGLE, 0.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},  // folded code (delay char + cloud + shimmer)
    {0, 0.0f, 0, nullptr},  // folded code (octave + plate + spring)
    {0, 0.0f, 0, nullptr},  // folded code (reverb type + room + hall)
    {0, 0.0f, 0, nullptr},
    {RESONA_PARAM_TOGGLE, 0.0f, 0, nullptr},
};

#endif
