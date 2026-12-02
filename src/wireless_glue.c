#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "wireless_glue.h"
#include "wireless.h"
#include "protocol.h"
#include "parameters.h"
#include "ui_manager.h"
#include "buttons.h"
#include "power.h"
#include "balance.h"
#include "input.h"
#include "shift_register.h"
#include "systick.h"

/* ---- Assumptions to confirm (each is a one-line change) ------------------ */

/* Sub EQ: display.c shows option 0 as "In" and option 1 as "Out", so the status
 * reports "in" for option 0. subcontrol.c enables its SEQ output at option 1, which
 * reads the other way round. If the display text is the inverted one, set this to 1. */
#define SUB_EQ_IN_OPTION    0

/* ---- Small helpers ---------------------------------------------------------- */

static bool in_standby(void)   { return GetPowerState() == 0; }


/* Setup = any layout other than the normal tone/volume one. The base layouts
 * (Mode_SetEncoderLayout) put lfBoostKnob on encoder 0 and volumeKnob on encoder 5;
 * the tone (sub) and input setup layouts replace both. */
static bool in_setup(void)
{
    return activeParameters[0] != &lfBoostKnob || activeParameters[5] != &volumeKnob;
}

/* Tone filters engaged. Confirm the polarity of TONE_MASK against tone.c. */
static bool tone_filters_on(void) { return (hc595_shadow & TONE_MASK) != 0; }

/* 0 = In1, 1 = In2, 2 = In3, 3 = BT. Confirm the InputType order in input.h. */
static uint8_t input_index(void)
{
    InputType t = GetInputType();
    return (t < INPUT_NONE) ? (uint8_t)t : 0;
}

static uint16_t rf_millis(void) { return (uint16_t)SysTick_Now(); }

static void put16(uint8_t *o, uint16_t v)
{
    o[0] = (uint8_t)(v & 0xFF);
    o[1] = (uint8_t)(v >> 8);
}

/* subLevelKnob runs -60..60 (tenths of dB); the protocol carries 0..99. */
static uint8_t sub_level_0_99(void)
{
    int32_t range = (int32_t)subLevelKnob.maxValue - subLevelKnob.minValue;
    int32_t off   = (int32_t)subLevelKnob.value    - subLevelKnob.minValue;

    if (range <= 0) return 0;
    return (uint8_t)((off * 99 + range / 2) / range);
}

/* ---- Status block (handoff note, section 4) -------------------------------- */
static void rf_build_status(uint8_t *o)
{
    int16_t bal = Balance_Offset(balanceKnob.value);

    if (bal > 127)  bal = 127;
    if (bal < -127) bal = -127;

    o[0]  = (uint8_t)((in_standby() ? 0 : 0x01) |
                      (tone_filters_on() ? 0x02 : 0) |
                      (in_setup() ? 0x04 : 0));
    o[1]  = input_index();
    put16(&o[2], (uint16_t)volumeKnob.value);           /* tenths of dB, same unit */
    o[4]  = (uint8_t)(int8_t)bal;
    o[5]  = (uint8_t)(int8_t)lfBoostKnob.value;         /* tenths of dB */
    o[6]  = (uint8_t)(int8_t)hfBoostKnob.value;
    put16(&o[7],  (uint16_t)frequencyKnobLow.value);    /* Hz */
    put16(&o[9],  (uint16_t)(frequencyKnobHigh.value * 100));   /* setting 10..160 = 1000..16000 Hz */
    o[11] = (uint8_t)QKnobLow.value;                    /* tenths */
    o[12] = (uint8_t)QKnobHigh.value;
    o[13] = (uint8_t)(subPhaseKnob.value / SUB_PHASE_STEPS_PER_OPTION);   /* 0 off, 1 0deg, 2 180deg */
    o[14] = (subEqKnob.value / SUB_EQ_STEPS_PER_OPTION == SUB_EQ_IN_OPTION) ? 1 : 0;
    o[15] = sub_level_0_99();                           /* one sub level on the preamp: L and R carry it */
    o[16] = o[15];
}

/* ---- Remote turns a control ------------------------------------------------ */
static Parameter_t *control_param(uint8_t control)
{
    switch (control) {
    case CTL_VOLUME:      return &volumeKnob;
    case CTL_BALANCE:     return &balanceKnob;
    case CTL_LF_GAIN:     return &lfBoostKnob;
    case CTL_LF_FREQ:     return &frequencyKnobLow;
    case CTL_LF_Q:        return &QKnobLow;
    case CTL_HF_GAIN:     return &hfBoostKnob;
    case CTL_HF_FREQ:     return &frequencyKnobHigh;
    case CTL_HF_Q:        return &QKnobHigh;
    case CTL_SUB_MODE:    return &subPhaseKnob;
    case CTL_SUB_EQ:      return &subEqKnob;
    case CTL_SUB_LEVEL_L:
    case CTL_SUB_LEVEL_R: return &subLevelKnob;
    default:              return NULL;
    }
}

/* One detent moves a whole option (Off -> 0deg -> 180deg). Stops at the ends. */
static void step_sub_mode(int8_t dir, uint8_t n)
{
    int16_t opt = subPhaseKnob.value / SUB_PHASE_STEPS_PER_OPTION + dir * (int16_t)n;

    if (opt < 0) opt = 0;
    if (opt > SUB_PHASE_OPTION_COUNT - 1) opt = SUB_PHASE_OPTION_COUNT - 1;
    UI_Manager_SetParameter(&subPhaseKnob, (int16_t)(opt * SUB_PHASE_STEPS_PER_OPTION));
}

/* Positive = EQ in, negative = EQ out (so merged detents cannot flip it back). */
static void step_sub_eq(int8_t dir)
{
    int16_t opt = (dir > 0) ? SUB_EQ_IN_OPTION : (1 - SUB_EQ_IN_OPTION);

    if (subEqKnob.value / SUB_EQ_STEPS_PER_OPTION == opt) return;
    UI_Manager_SetParameter(&subEqKnob, (int16_t)(opt * SUB_EQ_STEPS_PER_OPTION));
}

static void rf_adjust(uint8_t control, int8_t steps)
{
    Parameter_t *p = control_param(control);
    int8_t dir;
    uint8_t n;

    if (p == NULL || steps == 0) return;
    if (in_standby() || in_setup()) return;

    dir = (steps > 0) ? 1 : -1;
    n   = (uint8_t)((steps > 0) ? steps : -steps);

    if (p == &subPhaseKnob) { step_sub_mode(dir, n); return; }
    if (p == &subEqKnob)    { step_sub_eq(dir);      return; }

    if (p == &lfBoostKnob || p == &frequencyKnobLow || p == &QKnobLow)
        UI_Manager_ShowToneLayout(false);
    else if (p == &hfBoostKnob || p == &frequencyKnobHigh || p == &QKnobHigh)
        UI_Manager_ShowToneLayout(true);

    /* Sub level has no screen outside Setup, so it is applied without drawing. */
    UI_Manager_AdjustParameterBy(p, dir, n, false, p != &subLevelKnob);
}

/* ---- Remote key events ------------------------------------------------------ */
static bool key_to_button(uint8_t id, ButtonType *b)
{
    switch (id) {
    case BTN_TONE: *b = BUTTON_TONE;        return true;
    case BTN_IN1:  *b = BUTTON_INPUT_ONE;   return true;
    case BTN_IN2:  *b = BUTTON_INPUT_TWO;   return true;
    case BTN_IN3:  *b = BUTTON_INPUT_THREE; return true;
    case BTN_BT:   *b = BUTTON_INPUT_BT;    return true;
    case BTN_PREV: *b = BUTTON_PREV;        return true;
    case BTN_PP:   *b = BUTTON_PAUSE;       return true;
    case BTN_NEXT: *b = BUTTON_NEXT;        return true;
    default:       return false;
    }
}

static void rf_key(uint8_t id, uint8_t event)
{
    ButtonType b;

    if (id == BTN_POWER) {                   /* same path as the IR remote's power key */
        if (event == KEYEV_PRESS) HandleRemotePowerButton();
        return;
    }
    if (in_standby()) return;                /* only Power does anything while off */
    if (!key_to_button(id, &b)) return;

    switch (event) {
    case KEYEV_PRESS:   Button_RemoteEvent(b, BUTTON_EVENT_PRESSED);    break;
    case KEYEV_LONG:    Button_RemoteEvent(b, BUTTON_EVENT_LONG_PRESS); break;
    case KEYEV_RELEASE: Button_RemoteEvent(b, BUTTON_EVENT_RELEASED);   break;
    default: break;
    }
}

/* ---- Public ------------------------------------------------------------------ */
static const wireless_hooks_t rf_hooks = { rf_adjust, rf_key, rf_build_status, rf_millis };

bool Wireless_Glue_Init(void)
{
    return Wireless_Init(&rf_hooks);
}

/* The ACK payload must reflect a change from ANY source (front panel, IR,
 * Bluetooth, remote). Rather than hook every module, compare the status block
 * every 20 ms and reload the payload when it differs. */
void Wireless_Glue_Update(void)
{
    static uint8_t  last[STATUS_LEN];
    static uint16_t lastCheck;
    uint8_t  now[STATUS_LEN];
    uint16_t t = rf_millis();

    if ((uint16_t)(t - lastCheck) >= 20) {
        lastCheck = t;
        rf_build_status(now);
        if (memcmp(now, last, STATUS_LEN) != 0) {
            memcpy(last, now, STATUS_LEN);
            Wireless_RefreshStatus();
        }
    }
    Wireless_Update();
}
