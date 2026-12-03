#ifndef ROTORYENC_H
#define	ROTORYENC_H

#include <stdbool.h>
#include <stdint.h>

#define KNOB_COUNT 6

// A tiny tap or bump of a knob must not change a value: a turn has to build up a
// few clicks first. Steps are quadrature transitions, not detents.
// To find ENC_STEPS_PER_CLICK: turn the volume knob one click and divide the
// change (in tenths of dB) by its slow step, 5. A change of 10 = 2 steps, 20 = 4.
#define ENC_STEPS_PER_CLICK   2
#define ENC_START_CLICKS      2     // raise if taps still get through, lower if it is slow to start
#define ENC_START_COUNTS      (ENC_STEPS_PER_CLICK * ENC_START_CLICKS)
#define ENC_START_WINDOW_MS   1000  // progress towards starting is forgotten after this long without a step
#define ENC_ACTIVE_IDLE_MS    400   // idle this long and the next turn must start over

typedef struct { uint8_t RCA; uint8_t RCB;} RCValues;

typedef struct {
    RCValues (*ReadHardware)(void); // Pointer to the functions above
    uint8_t lastState;
    int8_t lastDirection;
    uint32_t lastChangeTime;
    int8_t  net;         // net steps (forward minus back) counted towards starting a turn
    bool    active;      // true once the knob has passed the start threshold
} PhysicalKnob_t;

extern PhysicalKnob_t physicalKnobs[KNOB_COUNT];

void ROTARYENC_Initialize(void);
void ROTARYENC_UpdateLastState(PhysicalKnob_t *hw);
int8_t ROTARYENC_Read(PhysicalKnob_t *hw, uint32_t systemTicks, bool *fast);


#endif