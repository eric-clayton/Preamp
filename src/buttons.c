#include "buttons.h"
#include "as1115.h"
#include "systick.h"

#define LONG_PRESS_MS 1500  // Duration for a "Long Press"
#define DEBOUNCE_MS 20
#define MAX_SUBSCRIBERS 10  // Adjust based on how many modules need to listen

// Struct to link a specific button to a handler
typedef struct {
    ButtonType watchedButton;
    ButtonEventHandler handler;
} Subscriber_t;

// --- Publisher / Subscriber State ---
static Subscriber_t subscribers[MAX_SUBSCRIBERS];
static uint8_t subscriberCount = 0;

// --- Physical Button State ---
ButtonType activeButton = BUTTON_NONE;
volatile bool buttonEventPending = false;

typedef struct {
    bool isCurrentlyPressed;
    bool longPressFired;
    uint32_t pressStartTime;
} ButtonState_t;

ButtonState_t pressState = {false, false, 0};

static ButtonType candidate = BUTTON_NONE;
static bool candidateValid = false;
static uint32_t candidateSince = 0;
static uint8_t candidateRaw[2];
volatile uint8_t rejectedReads = 0;
volatile uint8_t failedKeyReads = 0;
uint8_t lastRejectedRaw[2];

void Button_Subscribe(ButtonType buttonToWatch, ButtonEventHandler handler) {
    if (subscriberCount < MAX_SUBSCRIBERS) {
        subscribers[subscriberCount].watchedButton = buttonToWatch;
        subscribers[subscriberCount].handler = handler;
        subscriberCount++;
    }
}
static void PublishEvent(ButtonType button, ButtonEvent event) {
    for (uint8_t i = 0; i < subscriberCount; i++) {
        // Only trigger the handler if it matches the exact button, 
        // or if it was subscribed to BUTTON_ALL
        if (subscribers[i].watchedButton == button || subscribers[i].watchedButton == BUTTON_ALL) {
            subscribers[i].handler(button, event);
        }
    }
}

// --- Core Logic ---
void HandleButtonPressed() {
    buttonEventPending = true;
}
static ButtonType exclusiveButton = BUTTON_NONE;

void Button_SetExclusive(ButtonType button) { exclusiveButton = button; }
void Button_ClearExclusive(void) { exclusiveButton = BUTTON_NONE; }
ButtonType Button_GetExclusive(void) { return exclusiveButton; }

// --- Remote (radio) buttons ---
// The remote reports press / long press / release. These publish the same events
// a front-panel press would, so every subscriber behaves identically.
static ButtonType remoteButton = BUTTON_NONE;
static bool remoteLongFired = false;

static bool RemoteButtonAllowed(ButtonType button) {
    bool isSubSettingsButton = button >= BUTTON_INPUT_ONE &&
                               button <= BUTTON_TONE;
    return exclusiveButton == BUTTON_NONE ||
           button == exclusiveButton ||
           isSubSettingsButton;
}

void Button_RemoteEvent(ButtonType button, ButtonEvent event) {
    if (button >= BUTTON_NONE) return;

    switch (event) {
    case BUTTON_EVENT_PRESSED:
        if (!RemoteButtonAllowed(button)) { remoteButton = BUTTON_NONE; return; }
        remoteButton = button;
        remoteLongFired = false;
        PublishEvent(button, BUTTON_EVENT_PRESSED);
        break;

    case BUTTON_EVENT_LONG_PRESS:
        if (button != remoteButton) return;
        remoteLongFired = true;
        PublishEvent(button, BUTTON_EVENT_LONG_PRESS);
        break;

    case BUTTON_EVENT_RELEASED:
        if (button != remoteButton) return;
        PublishEvent(button, BUTTON_EVENT_RELEASED);
        if (!remoteLongFired)
            PublishEvent(button, BUTTON_EVENT_SHORT_PRESS);
        remoteButton = BUTTON_NONE;
        break;

    default:
        break;
    }
}

void UpdateButton() {
    if (!buttonEventPending) return;
    buttonEventPending = false;

    uint8_t readData[2] = {0xFF, 0xFF};
    if (!AS1115_ReadKeys(readData)) {
        failedKeyReads++;
        candidateValid = false;
        buttonEventPending = true;
        return;
    }
   
    uint8_t pA = ~readData[0];
    uint8_t pB = ~readData[1];
    
    // 1. Determine what is physically being pressed right now
    ButtonType physicalButton = BUTTON_NONE;
    if (pA & (1 << 6))      physicalButton = BUTTON_TONE;
    else if (pB & (1 << 6)) physicalButton = BUTTON_INPUT_ONE;
    else if (pA & (1 << 5)) physicalButton = BUTTON_INPUT_TWO;
    else if (pB & (1 << 5)) physicalButton = BUTTON_INPUT_THREE;
    else if (pA & (1 << 4)) physicalButton = BUTTON_INPUT_BT;
    else if (pB & (1 << 4)) physicalButton = BUTTON_PREV;
    else if (pA & (1 << 3)) physicalButton = BUTTON_PAUSE;
    else if (pB & (1 << 3)) physicalButton = BUTTON_NEXT;

    bool isSubSettingsButton = physicalButton >= BUTTON_INPUT_ONE &&
                               physicalButton <= BUTTON_TONE;
    if (exclusiveButton != BUTTON_NONE &&
        physicalButton != exclusiveButton &&
        !isSubSettingsButton) {
        physicalButton = BUTTON_NONE; 
    }

    bool wantPressed = (physicalButton != BUTTON_NONE);
    if (wantPressed == pressState.isCurrentlyPressed) {
        if (candidateValid) {
            rejectedReads++;
            lastRejectedRaw[0] = candidateRaw[0];
            lastRejectedRaw[1] = candidateRaw[1];
            candidateValid = false;
        }
        return;
    }

    if (!candidateValid || physicalButton != candidate) {
        candidate = physicalButton;
        candidateSince = SysTick_Now();
        candidateRaw[0] = readData[0];
        candidateRaw[1] = readData[1];
        candidateValid = true;
        buttonEventPending = true;
        return;
    }
    if (SysTick_Now() - candidateSince < DEBOUNCE_MS) {
        buttonEventPending = true;
        return;
    }
    candidateValid = false;

    // 2. Handle State Changes
    if (physicalButton != BUTTON_NONE) {
        // FRESH TOUCH
        if (!pressState.isCurrentlyPressed) {
            pressState.isCurrentlyPressed = true;
            pressState.pressStartTime = SysTick_Now();
            pressState.longPressFired = false;
            activeButton = physicalButton;
            PublishEvent(activeButton, BUTTON_EVENT_PRESSED);
        }
    } 
    else {
        // FINGER RELEASED
        if (pressState.isCurrentlyPressed) {
            PublishEvent(activeButton, BUTTON_EVENT_RELEASED);

            // If released before a long press was triggered, it's a short press
            if (!pressState.longPressFired) {
                PublishEvent(activeButton, BUTTON_EVENT_SHORT_PRESS);
            }
            
            // Reset state
            pressState.isCurrentlyPressed = false;
            activeButton = BUTTON_NONE;
        }
    }
}

void CheckIfLongPress() {
    if (pressState.isCurrentlyPressed && !pressState.longPressFired) {
        // Check if this specific button is allowed to trigger a long press
        if ((SysTick_Now() - pressState.pressStartTime) >= LONG_PRESS_MS) {
            
            // Mark as fired so releasing the button doesn't trigger a short press
            pressState.longPressFired = true; 
            
            // Broadcast the long press event to all listeners
            PublishEvent(activeButton, BUTTON_EVENT_LONG_PRESS);
        }
    }
}