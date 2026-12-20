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
    P_LOOP_LEVEL,
    P_DELAY_TIME,
    P_DELAY_TAIL,
    P_DELAY_ON,
    P_DELAY_CHAR,
    P_REVERB_TYPE,
    P_REVERB_TAIL,
    P_REVERB_ON,
    P_COUNT,
};

// name (12 characters at most), minimum, maximum, default, unit
const resona_param kParams[P_COUNT] = {
    {"REC TIME", 0.5f, 8.0f, 2.0f, "s"},
    {"REC MODE", 0.0f, 25.0f, 0.0f, ""},
    {"LOOP COUNT", 1.0f, 16.0f, 4.0f, ""},
    {"THRESHOLD", -60.0f, -6.0f, -36.0f, "dB"},
    {"LOOP LEVEL", 0.0f, 100.0f, 80.0f, "%"},
    {"DELAY TIME", 20.0f, 1000.0f, 50.0f, "ms"},
    {"DELAY TAIL", 0.0f, 3000.0f, 200.0f, "ms"},
    {"DELAY", 0.0f, 1.0f, 1.0f, ""},
    {"DELAY CHAR", 0.0f, 4.0f, 0.0f, ""},
    {"REVERB TYPE", 0.0f, 5.0f, 1.0f, ""},
    {"REVERB TAIL", 0.0f, 10000.0f, 1000.0f, "ms"},
    {"REVERB", 0.0f, 1.0f, 1.0f, ""},
};

// REC MODE folds the loop fade selection: value = mode + fade * 2,
// fade positions OFF, DECAY 3..1, BUILD 1..3, EDGE UP 1..3,
// EDGE DOWN 3..1. The Box App presents them as separate controls.
const char *const kRecordModeChoices[] = {"FIXED", "AUTO", "FIXED D3", "AUTO D3", "FIXED D2", "AUTO D2", "FIXED D1", "AUTO D1", "FIXED B1", "AUTO B1", "FIXED B2", "AUTO B2", "FIXED B3", "AUTO B3", "FIXED EU1", "AUTO EU1", "FIXED EU2", "AUTO EU2", "FIXED EU3", "AUTO EU3", "FIXED ED3", "AUTO ED3", "FIXED ED2", "AUTO ED2", "FIXED ED1", "AUTO ED1"};
const char *const kDelayCharChoices[] = {"TAPE", "CLEAN", "ANALOG", "PITCH+", "PITCH-"};
const char *const kReverbTypeChoices[] = {"ROOM", "HALL", "PLATE", "SPRING", "CLOUD", "SHIMMER"};

const resona_param_ext kParamExt[P_COUNT] = {
    {0, 0.0f, 0, nullptr},
    {RESONA_PARAM_CHOICE, 0.0f, 26, kRecordModeChoices},
    {RESONA_PARAM_STEPPED, 1.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},
    {0, 0.0f, 0, nullptr},
    {RESONA_PARAM_TOGGLE, 0.0f, 0, nullptr},
    {RESONA_PARAM_CHOICE, 0.0f, 5, kDelayCharChoices},
    {RESONA_PARAM_CHOICE, 0.0f, 6, kReverbTypeChoices},
    {0, 0.0f, 0, nullptr},
    {RESONA_PARAM_TOGGLE, 0.0f, 0, nullptr},
};

#endif
