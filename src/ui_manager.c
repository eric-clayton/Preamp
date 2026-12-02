#include "ui_manager.h"
#include "rotoryenc.h"
#include "systick.h"
#include "storage.h"
#include <stddef.h>

#define DISPLAY_TIMEOUT 4000
#define BLINK_INTERVAL 250 // Moved here from the old buttons.c

Parameter_t* activeDisplay2Encoder = &volumeKnob;
Parameter_t* activeParameters[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
uint32_t display2Timer = 0;


static LEDType activeBlinkLed = LED_NONE;
static uint32_t lastBlinkTime = 0;

// ... (other variables like activeParameters) ...
void Mode_SetEncoderLayout(Parameter_t* p0, Parameter_t* p1, Parameter_t* p2, Parameter_t* p3, Parameter_t* p4, Parameter_t* p5) {
    activeParameters[0] = p0;
    activeParameters[1] = p1;
    activeParameters[2] = p2;
    activeParameters[3] = p3;
    activeParameters[4] = p4;
    activeParameters[5] = p5;
}

void UI_Manager_ApplyLayout(const UI_Layout* layout) {
    // 1. Update params
    for(int i=0; i<6; i++) activeParameters[i] = layout->params[i];
    
    // 2. Update Blink State
    activeBlinkLed = layout->blinkLed;
    Display_SetBlinkBitIndex(activeBlinkLed); 
    Display_SetNegLeftLED(false);
    Parameter_Display(activeParameters[0]);
}

void UI_Manager_Reset() {
    Mode_SetEncoderLayout(&lfBoostKnob, &frequencyKnobLow, &QKnobLow, &hfBoostKnob, &balanceKnob, &volumeKnob);
    
    // Reset Blink State
    activeBlinkLed = LED_NONE;
    Display_SetBlinkBitIndex(LED_NONE);
    
    Parameter_Display(&volumeKnob);
    Parameter_Display(&lfBoostKnob);
    activeDisplay2Encoder = &volumeKnob;
}

// New function to replace the old HandleLEDBlink
void UI_Manager_HandleBlink() {
    if (activeBlinkLed == LED_NONE) return; // Nothing to blink

    if (SysTick_Now() - lastBlinkTime >= BLINK_INTERVAL) {
        Display_BlinkLED();
        lastBlinkTime = SysTick_Now();
    }
}

bool UI_Manager_AdjustParameterBy(Parameter_t *current, int8_t direction, uint8_t count, bool fast, bool show) {
    int16_t oldValue = current->value;

    while (count--)
        Parameter_Adjust(current, direction, fast);
    if (current->value == oldValue)
        return false;

    // Base mode switching logic
    if (current == &lfBoostKnob) Mode_SetEncoderLayout(&lfBoostKnob, &frequencyKnobLow, &QKnobLow, &hfBoostKnob, &balanceKnob, &volumeKnob);
    else if (current == &hfBoostKnob)  Mode_SetEncoderLayout(&lfBoostKnob, &frequencyKnobHigh, &QKnobHigh, &hfBoostKnob, &balanceKnob, &volumeKnob);
    else if (current == &balanceKnob || current == &volumeKnob) {
        activeDisplay2Encoder = current;
        display2Timer = SysTick_Now();
    }

    current->isDirty = true;
    if (show) Parameter_Display(current);
    Parameter_Update(current);
    Storage_MarkDirty();
    return true;
}

void UI_Manager_SetParameter(Parameter_t *p, int16_t value) {
    if (value < p->minValue) value = p->minValue;
    if (value > p->maxValue) value = p->maxValue;
    if (value == p->value) return;

    p->value = value;
    p->isDirty = true;
    Parameter_Update(p);
    Storage_MarkDirty();
}

void UI_Manager_ShowToneLayout(bool hf) {
    if (hf) Mode_SetEncoderLayout(&lfBoostKnob, &frequencyKnobHigh, &QKnobHigh, &hfBoostKnob, &balanceKnob, &volumeKnob);
    else    Mode_SetEncoderLayout(&lfBoostKnob, &frequencyKnobLow, &QKnobLow, &hfBoostKnob, &balanceKnob, &volumeKnob);
}

void UpdateEncoders() {
    for(uint8_t i = 0; i < 6; i++) {
        Parameter_t* current = activeParameters[i];
        if (current == NULL) continue;                  // no parameter on this knob

        bool fast = false;
        int8_t direction = ROTARYENC_Read(&physicalKnobs[i], SysTick_Now(), &fast);
        if (direction == 0) continue;

        UI_Manager_AdjustParameterBy(current, direction, 1, fast, true);
    }

    // Timeout for volume display (unchanged)
    if (activeDisplay2Encoder != &volumeKnob) {
        if ((SysTick_Now() - display2Timer) >= DISPLAY_TIMEOUT) {
            Parameter_Display(&volumeKnob);
            activeDisplay2Encoder = &volumeKnob;
        }
    }
}