#include <xc.h>
#include "rotoryenc.h"
#include "mcc_generated_files/system/pins.h"

// Adjust this based on your MCC settings. 
// If 1 tick = 64us, then 800 counts = ~51ms threshold.
#define FAST_THRESHOLD 10

static RCValues ReadKnobOne()   { return (RCValues){LFA_PORT,  LFB_PORT};  }
static RCValues ReadKnobTwo()   { return (RCValues){FREQA_PORT,FREQB_PORT};}
static RCValues ReadKnobThree() { return (RCValues){QA_PORT,  QB_PORT};  }
static RCValues ReadKnobFour()  { return (RCValues){HFA_PORT,  HFB_PORT};  }
static RCValues ReadKnobFive()  { return (RCValues){BALA_PORT, BALB_PORT}; }
static RCValues ReadKnobSix()   { return (RCValues){VOLA_PORT, VOLB_PORT}; }

PhysicalKnob_t physicalKnobs[KNOB_COUNT] = {
    {ReadKnobOne,   0, 0, 0},
    {ReadKnobTwo,   0, 0, 0},
    {ReadKnobThree, 0, 0, 0},
    {ReadKnobFour,  0, 0, 0},
    {ReadKnobFive,  0, 0, 0},
    {ReadKnobSix,   0, 0, 0},
};

void ROTARYENC_Initialize(void) {
    for (uint8_t i = 0; i < KNOB_COUNT; i++) {
        ROTARYENC_UpdateLastState(&physicalKnobs[i]);
    }
}
void ROTARYENC_UpdateLastState(PhysicalKnob_t *hw)
{
    RCValues rcValues = hw->ReadHardware(); 
    
    uint8_t currentState = (uint8_t)(rcValues.RCA << 1) | rcValues.RCB;
    hw->lastState = currentState;
}
// A transition is valid only when exactly one encoder bit changes.
static const int8_t rot_states[] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
// Reads one knob. Returns -1, 0 or +1; *fast is set when the turn is fast.
int8_t ROTARYENC_Read(PhysicalKnob_t *hw, uint32_t systemTicks, bool *fast)
{
    *fast = false;
    uint32_t timeDelta = systemTicks - hw->lastChangeTime;
    RCValues rcValues  = hw->ReadHardware();
    uint8_t currentState = (uint8_t)((rcValues.RCA << 1) | rcValues.RCB);
    if (currentState == hw->lastState) return 0;

    uint8_t index        = (uint8_t)((hw->lastState << 2) | currentState);
    int8_t  direction    = rot_states[index];

    hw->lastState = currentState;
    if (direction == 0) {
        // Resynchronize after a skipped state; retaining the old state can
        // make the next sample look like motion in the opposite direction.
        hw->lastDirection = 0;
        hw->lastChangeTime = systemTicks;
        return 0;
    }

    // Start gate. Once a turn is under way every step counts, including a reversal.
    // From rest or after a pause the knob has to move a net ENC_START_COUNTS steps one
    // way first. A step the other way cancels one forward step instead of starting
    // over, so the chatter of a slow turn does not hold it back, while a bounce back
    // and forth never gets anywhere.
    if (hw->active && timeDelta > ENC_ACTIVE_IDLE_MS) {
        hw->active = false;
        hw->net = 0;                          // a fresh start after a pause
    }
    if (!hw->active) {
        if (timeDelta > ENC_START_WINDOW_MS)
            hw->net = 0;                      // old progress is forgotten
        hw->net = (int8_t)(hw->net + direction);
        if (hw->net > -ENC_START_COUNTS && hw->net < ENC_START_COUNTS) {
            hw->lastDirection  = direction;
            hw->lastChangeTime = systemTicks;
            return 0;                         // not there yet
        }
        hw->active = true;
        hw->net = 0;
    }

    *fast = (direction == hw->lastDirection && timeDelta < FAST_THRESHOLD);

    hw->lastDirection  = direction;
    hw->lastChangeTime = systemTicks;
    return direction;
}