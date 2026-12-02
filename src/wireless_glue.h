#ifndef WIRELESS_GLUE_H
#define WIRELESS_GLUE_H

#include <stdbool.h>

/* Connects the radio driver (wireless.c) to the preamp: remote turns go through
 * the same parameter path as the front-panel encoders, remote keys are published
 * as button events, and the 17-byte status block is built from the parameters. */

/* Call once in main(), after SYSTEM_Initialize and before global interrupts are
 * enabled and before GrabDataFromEEPROM() (a unit saved as "off" goes to sleep
 * from inside that call, and the radio must already be listening). */
bool Wireless_Glue_Init(void);

/* Call every main-loop pass. Rebuilds the ACK payload when any setting changed
 * (from any source), then services the radio. */
void Wireless_Glue_Update(void);

#endif
