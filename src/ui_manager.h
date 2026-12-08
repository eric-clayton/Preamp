#ifndef UI_MANAGER_H
#define UI_MANAGER_H

#include "parameters.h"
#include "display.h"

typedef enum {
    MODE_FREQ_LOW, MODE_FREQ_HIGH, MODE_SUB,
    MODE_INPUT_ONE_POWER, MODE_INPUT_TWO_POWER,
    MODE_INPUT_THREE_POWER, MODE_INPUT_BT_POWER
} SystemMode;

typedef struct {
    Parameter_t* params[6];
    LEDType blinkLed;
} UI_Layout;

extern SystemMode currentSystemMode;
extern Parameter_t* activeDisplay2Encoder;
extern Parameter_t* activeParameters[6];
extern uint32_t display2Timer;

void SwitchMode(SystemMode newMode);
void UpdateEncoders(void);

// Shared "a parameter was turned" path: used by the front-panel encoders and the radio remote.
// Applies 'count' detents, then (once) updates layout, display, wipers and storage.
// show = false applies the change without touching the panel display. Returns true if the value changed.
bool UI_Manager_AdjustParameterBy(Parameter_t *p, int8_t direction, uint8_t count, bool fast, bool show);
// Sets a value directly (clamped), runs the wiper update and marks storage dirty.
// show = true also draws it on the panel (setup pages); false leaves the display alone.
void UI_Manager_SetParameter(Parameter_t *p, int16_t value, bool show);
// Makes the tone encoders control the LF (hf = false) or HF (hf = true) set.
void UI_Manager_ShowToneLayout(bool hf);
void UI_Manager_Reset(void);
void UI_Manager_ApplyLayout(const UI_Layout* layout);
void UI_Manager_HandleBlink(void);

#endif