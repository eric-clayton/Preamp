/* protocol.h - wire format between remote and main unit.
 * Share this file with the main-unit firmware.
 * All multi-byte values are little-endian.
 *
 * Remote -> main (REQ_LEN = 4 bytes):
 *   [0] (PROTO_VERSION << 4) | message type
 *   [1] id    (control id for ADJUST, button id for KEY, 0 for STATUS_REQ)
 *   [2] value (ADJUST: signed encoder steps; KEY: KEYEV_*; else 0)
 *   [3] sequence number
 *
 * Main -> remote: sent as the nRF24 ACK payload (STATUS_LEN = 20 bytes).
 * The main unit must preload it with W_ACK_PAYLOAD, so the status the
 * remote sees is the one prepared before its packet arrived.
 *   [0]  flags: b0 power on, b1 tone filters on, b2 setup page open,
 *               b3 the open setup page is an input page (0 = the sub page)
 *   [1]  input: 0=In1 1=In2 2=In3 3=BT
 *   [2:3]   volume, tenths of dB (int16)
 *   [4]  balance, -127..127 (int8)
 *   [5]  LF gain, tenths of dB (int8, -90..90)
 *   [6]  HF gain, tenths of dB (int8, -90..90)
 *   [7:8]   LF frequency, Hz (uint16, 22..999)
 *   [9:10]  HF frequency, Hz (uint16, 1000..16000)
 *   [11] LF Q, tenths (10..100)
 *   [12] HF Q, tenths (10..100)
 *   [13] sub mode: 0=off 1=on 0deg 2=on 180deg
 *   [14] sub EQ: 0=out 1=in
 *   [15] sub level left,  tenths of dB (int8, -60..60)
 *   [16] sub level right, tenths of dB (int8; the preamp has one sub level, so same as [15])
 *   [17] setup_a, [18] setup_b, [19] setup_c: the settings of the open setup page, else 0
 *          sub page:   a = sub output level, tenths of volts (5..25)
 *          input page: a = power-on delay (0..30), b = power-off delay (0..100, 100 = never),
 *                      c = input gain, tenths (5..25)
 */
#ifndef PROTOCOL_H
#define PROTOCOL_H
#include <stdint.h>

#define PROTO_VERSION   1
#define REQ_LEN         4
#define STATUS_LEN      20

#define MSG_STATUS_REQ  0
#define MSG_ADJUST      1
#define MSG_KEY         2

#define KEYEV_PRESS     0
#define KEYEV_LONG      1
#define KEYEV_RELEASE   2

/* control ids (ADJUST) */
#define CTL_VOLUME      0
#define CTL_BALANCE     1
#define CTL_LF_GAIN     2
#define CTL_LF_FREQ     3
#define CTL_LF_Q        4
#define CTL_HF_GAIN     5
#define CTL_HF_FREQ     6
#define CTL_HF_Q        7
#define CTL_SUB_MODE    8
#define CTL_SUB_EQ      9
#define CTL_SUB_LEVEL_L 10
#define CTL_SUB_LEVEL_R 11
/* setup-page settings: only accepted while that page is open on the main unit */
#define CTL_SUB_OUT_GAIN 12     /* sub page */
#define CTL_IN_ON_DELAY  13     /* input page of the input being set up */
#define CTL_IN_OFF_DELAY 14
#define CTL_IN_GAIN      15
#define CTL_COUNT       16

/* button ids (KEY) */
#define BTN_POWER       0
#define BTN_TONE        1
#define BTN_IN1         2
#define BTN_IN2         3
#define BTN_IN3         4
#define BTN_BT          5
#define BTN_PREV        6
#define BTN_PP          7
#define BTN_NEXT        8

typedef struct {
    uint8_t  flags;
    uint8_t  input;
    int16_t  volume_tenths;
    int8_t   balance;
    int8_t   lf_gain_tenths;
    int8_t   hf_gain_tenths;
    uint16_t lf_freq_hz;
    uint16_t hf_freq_hz;
    uint8_t  lf_q_tenths;
    uint8_t  hf_q_tenths;
    uint8_t  sub_mode;
    uint8_t  sub_eq;
    int8_t   sub_level_l;
    int8_t   sub_level_r;
    uint8_t  setup_a;
    uint8_t  setup_b;
    uint8_t  setup_c;
} status_t;

#endif