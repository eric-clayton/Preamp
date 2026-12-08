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
#include "tone.h"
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

static bool tone_filters_on(void) { return isToneOn != 0; }

/* 0 = In1, 1 = In2, 2 = In3, 3 = BT (the InputType order, as input.c indexes it). */
static uint8_t input_index(void)
{
    InputType t = GetInputType();
    return (t < INPUT_NONE) ? (uint8_t)t : 0;
}

static uint16_t rf_millis(void) { return (uint16_t)SysTick_Now(); }

/* ---- Setup pages ------------------------------------------------------------- */
/* Tone-long-press opens the sub page (layout starts with subLevelKnob); an input's
 * long press opens that input's page (layout starts with its power-on delay). */
#define NO_PAGE 0xFF
static Parameter_t *const IN_ON_KNOB[4]   = { &inputOneOnKnob,   &inputTwoOnKnob,   &inputThreeOnKnob,   &inputBtOnKnob };
static Parameter_t *const IN_OFF_KNOB[4]  = { &inputOneOffKnob,  &inputTwoOffKnob,  &inputThreeOffKnob,  &inputBtOffKnob };
static Parameter_t *const IN_GAIN_KNOB[4] = { &inputOneGainKnob, &inputTwoGainKnob, &inputThreeGainKnob, &inputBtGainKnob };

static bool open_sub_page(void) { return activeParameters[0] == &subLevelKnob; }

static uint8_t open_input_page(void)         /* which input's page is open, or NO_PAGE */
{
    uint8_t i;
    for (i = 0; i < 4; i++)
        if (activeParameters[0] == IN_ON_KNOB[i]) return i;
    return NO_PAGE;
}

static void put16(uint8_t *o, uint16_t v)
{
    o[0] = (uint8_t)(v & 0xFF);
    o[1] = (uint8_t)(v >> 8);
}

/* ---- Status block (handoff note, section 4) -------------------------------- */
static void rf_build_status(uint8_t *o)
{
    int16_t bal = Balance_Offset(balanceKnob.value);
    uint8_t ip = open_input_page();

    if (bal > 127)  bal = 127;
    if (bal < -127) bal = -127;

    o[0]  = (uint8_t)((in_standby() ? 0 : 0x01) |
                      (tone_filters_on() ? 0x02 : 0) |
                      (in_setup() ? 0x04 : 0) |
                      (ip != NO_PAGE ? 0x08 : 0));      /* the open setup page is an input page */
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
    o[15] = (uint8_t)(int8_t)subLevelKnob.value;        /* tenths of dB; one sub level, so L and R carry it */
    o[16] = o[15];

    /* the settings of the open setup page (see protocol.h) */
    o[17] = o[18] = o[19] = 0;
    if (ip != NO_PAGE) {
        o[17] = (uint8_t)IN_ON_KNOB[ip]->value;         /* power-on delay */
        o[18] = (uint8_t)IN_OFF_KNOB[ip]->value;        /* power-off delay, 100 = never */
        o[19] = (uint8_t)IN_GAIN_KNOB[ip]->value;       /* input gain, tenths */
    } else if (open_sub_page()) {
        o[17] = (uint8_t)subOuputKnob.value;            /* sub output level, tenths of volts */
    }
}

/* ---- Remote turns a control ------------------------------------------------ */

/* Direction of each remote control: +1 = a clockwise turn raises the value.
 * Set an entry to -1 to flip that one control. (To flip everything on one remote
 * encoder, use ENC_REVERSE_VOL / ENC_REVERSE_FUNC in the remote's config.h instead.)
 * Indexed by the CTL_* ids in protocol.h. */
static const int8_t rf_dir[CTL_COUNT] = {
    +1,   /* CTL_VOLUME      */
    +1,   /* CTL_BALANCE     */
    +1,   /* CTL_LF_GAIN     */
    +1,   /* CTL_LF_FREQ     */
    +1,   /* CTL_LF_Q        */
    +1,   /* CTL_HF_GAIN     */
    +1,   /* CTL_HF_FREQ     */
    +1,   /* CTL_HF_Q        */
    +1,   /* CTL_SUB_MODE    + = Off -> 0deg -> 180deg */
    +1,   /* CTL_SUB_EQ      + = EQ in, - = EQ out */
    +1,   /* CTL_SUB_LEVEL_L */
    +1,   /* CTL_SUB_LEVEL_R */
    +1,   /* CTL_SUB_OUT_GAIN  (setup, sub page) */
    +1,   /* CTL_IN_ON_DELAY   (setup, input page) */
    +1,   /* CTL_IN_OFF_DELAY  (setup, input page) */
    +1    /* CTL_IN_GAIN       (setup, input page) */
};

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
static void step_sub_mode(int8_t dir, uint8_t n, bool show)
{
    int16_t opt = subPhaseKnob.value / SUB_PHASE_STEPS_PER_OPTION + dir * (int16_t)n;

    if (opt < 0) opt = 0;
    if (opt > SUB_PHASE_OPTION_COUNT - 1) opt = SUB_PHASE_OPTION_COUNT - 1;
    UI_Manager_SetParameter(&subPhaseKnob, (int16_t)(opt * SUB_PHASE_STEPS_PER_OPTION), show);
}

/* Positive = EQ in, negative = EQ out (so merged detents cannot flip it back). */
static void step_sub_eq(int8_t dir, bool show)
{
    int16_t opt = (dir > 0) ? SUB_EQ_IN_OPTION : (1 - SUB_EQ_IN_OPTION);

    if (subEqKnob.value / SUB_EQ_STEPS_PER_OPTION == opt) return;
    UI_Manager_SetParameter(&subEqKnob, (int16_t)(opt * SUB_EQ_STEPS_PER_OPTION), show);
}

/* The settings of the open setup page. Everything else is ignored while setup is open. */
static Parameter_t *setup_param(uint8_t control)
{
    uint8_t ip = open_input_page();

    if (ip != NO_PAGE) {
        switch (control) {
        case CTL_IN_ON_DELAY:  return IN_ON_KNOB[ip];
        case CTL_IN_OFF_DELAY: return IN_OFF_KNOB[ip];
        case CTL_IN_GAIN:      return IN_GAIN_KNOB[ip];
        default:               return NULL;
        }
    }
    if (open_sub_page()) {
        switch (control) {
        case CTL_SUB_LEVEL_L:
        case CTL_SUB_LEVEL_R:  return &subLevelKnob;
        case CTL_SUB_EQ:       return &subEqKnob;
        case CTL_SUB_MODE:     return &subPhaseKnob;
        case CTL_SUB_OUT_GAIN: return &subOuputKnob;
        default:               return NULL;
        }
    }
    return NULL;
}

static void rf_adjust(uint8_t control, int8_t steps)
{
    bool setup = in_setup();
    Parameter_t *p = setup ? setup_param(control) : control_param(control);
    int8_t dir;
    uint8_t n;

    if (p == NULL || steps == 0) return;
    if (in_standby()) return;

    if (rf_dir[control] < 0) steps = (int8_t)-steps;   /* control is flipped (steps is limited to +-100) */
    dir = (steps > 0) ? 1 : -1;
    n   = (uint8_t)((steps > 0) ? steps : -steps);

    if (p == &subPhaseKnob) { step_sub_mode(dir, n, setup); return; }
    if (p == &subEqKnob)    { step_sub_eq(dir, setup);      return; }

    if (!setup) {
        if (p == &lfBoostKnob || p == &frequencyKnobLow || p == &QKnobLow)
            UI_Manager_ShowToneLayout(false);
        else if (p == &hfBoostKnob || p == &frequencyKnobHigh || p == &QKnobHigh)
            UI_Manager_ShowToneLayout(true);
    }

    /* In a setup page every setting is drawn (and the page's scroll restarts from it).
     * Outside setup the sub level has no screen, so it is applied without drawing. */
    UI_Manager_AdjustParameterBy(p, dir, n, false, setup || p != &subLevelKnob);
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
 