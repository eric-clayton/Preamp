#ifndef WIRELESS_H
#define WIRELESS_H

/* PreAmp II preamp-side radio (nRF24L01 / BK2425 compatible), receiver (PRX).
 *
 *  - CE is tied high in hardware, so the radio listens whenever PWR_UP and
 *    PRIM_RX are set (done at the end of Wireless_Init).
 *  - IRQ is on RC7 (MCC name RF_IRQ): input, interrupt-on-change, falling edge.
 *  - SPI is the shared SPI1 bus, chip select WRCS (RD3), SPI mode 0.
 *  - All SPI access happens from the main loop, never from an interrupt.
 *
 * The packet and status layouts are in the remote's handoff note (v0.1) and
 * protocol.h. Copy the remote's protocol.h into this project unchanged.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocol.h"

/* Radio link settings, must match the remote's config.h */
#define RF_CHANNEL   76
#define RF_ADDR      { 'P','R','E','2','1' }

/* Duplicate-sequence memory is forgotten after this much silence (the remote's
 * counter restarts at 0 after a reset). Needs the millis hook below. */
#define WIRELESS_SEQ_TIMEOUT_MS  1000

typedef struct {
    /* Remote turned a control: steps = signed detents since its last packet
     * (merged, +-100). Route it through the same path as the front panel. */
    void (*adjust)(uint8_t control, int8_t steps);

    /* Remote key event: event = KEYEV_PRESS / KEYEV_LONG / KEYEV_RELEASE. */
    void (*key)(uint8_t id, uint8_t event);

    /* Fill STATUS_LEN bytes in the layout of the handoff note, section 4
     * (power flag clear while the preamp is in standby). */
    void (*build_status)(uint8_t *out);

    /* Optional millisecond counter (wraps at 65536). NULL disables the
     * silence timeout for the duplicate-sequence check. */
    uint16_t (*millis)(void);
} wireless_hooks_t;

/* Configure the radio as a receiver and preload the first ACK payload.
 * Returns false if the chip did not answer or did not take its settings. */
bool Wireless_Init(const wireless_hooks_t *hooks);

/* Call every main-loop pass. Does nothing (no SPI) unless the radio has
 * something to report or the status payload needs refreshing. */
void Wireless_Update(void);

/* True while the radio needs servicing. power.c must not go to sleep while
 * this is true. */
bool Wireless_Pending(void);

/* Call after ANY setting changed (front panel, Bluetooth, remote, power).
 * The ACK payload is rebuilt on the next Wireless_Update. */
void Wireless_RefreshStatus(void);

#endif
