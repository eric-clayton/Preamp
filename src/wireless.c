#include "wireless.h"
#include "mcc_generated_files/spi/spi1.h"
#include "mcc_generated_files/system/pins.h"
#include "mcc_generated_files/system/clock.h"

/* ---- nRF24L01 commands and registers ------------------------------------ */
#define CMD_R_REGISTER     0x00
#define CMD_W_REGISTER     0x20
#define CMD_R_RX_PL_WID    0x60
#define CMD_R_RX_PAYLOAD   0x61
#define CMD_W_ACK_PAYLOAD  0xA8          /* | pipe number (pipe 0) */
#define CMD_FLUSH_TX       0xE1
#define CMD_FLUSH_RX       0xE2
#define CMD_ACTIVATE       0x50
#define CMD_NOP            0xFF

#define REG_CONFIG         0x00
#define REG_EN_AA          0x01
#define REG_EN_RXADDR      0x02
#define REG_SETUP_AW       0x03
#define REG_SETUP_RETR     0x04
#define REG_RF_CH          0x05
#define REG_RF_SETUP       0x06
#define REG_STATUS         0x07
#define REG_RX_ADDR_P0     0x0A
#define REG_TX_ADDR        0x10
#define REG_FIFO_STATUS    0x17
#define REG_DYNPD          0x1C
#define REG_FEATURE        0x1D

#define ST_RX_DR           0x40
#define ST_ALL_FLAGS       0x70
#define FIFO_RX_EMPTY      0x01

/* CONFIG: 2-byte CRC; TX_DS and MAX_RT masked so only a received packet
 * pulls IRQ low (that is the wake-up source). */
#define CONFIG_DOWN        0x3C          /* powered down, still configurable */
#define CONFIG_RX          0x3F          /* PWR_UP + PRIM_RX: receiving */

/* ---- Pin and bus glue (adjust here if your names differ) ---------------- */
#define RF_CS_LOW()        WRCS_SetLow()
#define RF_CS_HIGH()       WRCS_SetHigh()

/* Same open/close pattern as shift_register.c. HOST_CONFIG must be SPI mode 0
 * (CPOL 0, CPHA 0), MSB first, which the nRF24 requires. */
#define RF_SPI_OPEN()      SPI1_Host.Open(HOST_CONFIG)
#define RF_SPI_CLOSE()     SPI1_Host.Close()

/* ---- State -------------------------------------------------------------- */
static const wireless_hooks_t *h;
static volatile bool rf_event;           /* set by the IOC handler */
static bool     status_dirty;
static bool     have_seq;
static uint8_t  last_seq;
static uint16_t last_rx;

static void rf_irq(void) { rf_event = true; }

/* ---- SPI helpers --------------------------------------------------------- */
static uint8_t rf_cmd(uint8_t cmd, const uint8_t *tx, uint8_t *rx, uint8_t n)
{
    uint8_t buf[33];
    uint8_t i;

    if (n > 32) n = 32;
    buf[0] = cmd;
    for (i = 0; i < n; i++) buf[i + 1] = tx ? tx[i] : CMD_NOP;

    RF_SPI_OPEN();
    RF_CS_LOW();
    SPI1_Host.BufferExchange(buf, (size_t)(n + 1));
    RF_CS_HIGH();
    RF_SPI_CLOSE();

    if (rx) for (i = 0; i < n; i++) rx[i] = buf[i + 1];
    return buf[0];                       /* STATUS register, shifted out first */
}

static void write_reg(uint8_t reg, uint8_t v)
{
    rf_cmd((uint8_t)(CMD_W_REGISTER | reg), &v, 0, 1);
}

static uint8_t read_reg(uint8_t reg)
{
    uint8_t v = 0;
    rf_cmd((uint8_t)(CMD_R_REGISTER | reg), 0, &v, 1);
    return v;
}

/* ---- ACK payload ---------------------------------------------------------- */
/* The radio sends the loaded payload with the ACK of the NEXT packet, so the
 * remote always sees the state from just before its action. Keep one payload
 * loaded at all times. */
static void load_ack(void)
{
    uint8_t st[STATUS_LEN];
    uint8_t i;

    for (i = 0; i < STATUS_LEN; i++) st[i] = 0;
    if (h && h->build_status) h->build_status(st);

    rf_cmd(CMD_FLUSH_TX, 0, 0, 0);       /* drop any unsent older payload */
    rf_cmd((uint8_t)(CMD_W_ACK_PAYLOAD | 0), st, 0, STATUS_LEN);
    status_dirty = false;
}

/* ---- Packet handling ------------------------------------------------------- */
static void handle_packet(const uint8_t *p, uint8_t n)
{
    uint8_t type, seq;
    uint16_t now = (h && h->millis) ? h->millis() : 0;

    if (n < REQ_LEN) return;
    if ((uint8_t)(p[0] >> 4) != PROTO_VERSION) return;
    type = (uint8_t)(p[0] & 0x0F);
    seq  = p[3];

    /* Same sequence as the last accepted packet = a retry after a lost ACK.
     * Do not apply it twice (the ACK payload is still refreshed by the caller). */
    if (have_seq && seq == last_seq &&
        (!h || !h->millis || (uint16_t)(now - last_rx) <= WIRELESS_SEQ_TIMEOUT_MS)) {
        last_rx = now;
        return;
    }
    have_seq = true;
    last_seq = seq;
    last_rx  = now;

    switch (type) {
    case MSG_ADJUST:
        if (h && h->adjust) h->adjust(p[1], (int8_t)p[2]);
        break;
    case MSG_KEY:
        if (h && h->key) h->key(p[1], p[2]);
        break;
    default:                             /* MSG_STATUS_REQ: nothing to apply */
        break;
    }
}

/* Read everything waiting in the RX FIFO (it is 3 deep). */
static void drain_rx(void)
{
    uint8_t pkt[32], w, guard = 4;
    bool got = false;

    /* Release the IRQ line first, then drain: a packet arriving after this
     * point raises RX_DR again and gives a fresh falling edge. */
    write_reg(REG_STATUS, ST_RX_DR);

    while (guard--) {
        if (read_reg(REG_FIFO_STATUS) & FIFO_RX_EMPTY) break;
        rf_cmd(CMD_R_RX_PL_WID, 0, &w, 1);
        if (w == 0 || w > 32) {          /* corrupt width: flush as the datasheet says */
            rf_cmd(CMD_FLUSH_RX, 0, 0, 0);
            break;
        }
        rf_cmd(CMD_R_RX_PAYLOAD, 0, pkt, w);
        handle_packet(pkt, w);
        got = true;
    }
    if (got) status_dirty = true;
}

/* ---- Public API ------------------------------------------------------------- */
bool Wireless_Init(const wireless_hooks_t *hooks)
{
    static const uint8_t addr[5] = RF_ADDR;
    uint8_t key = 0x73;

    h = hooks;
    have_seq = false;
    rf_event = false;
    RF_CS_HIGH();
    __delay_ms(100);                     /* radio power-on reset time */

    /* Configure while powered down. CE is tied high, so the chip only starts
     * listening when PWR_UP and PRIM_RX are set at the very end. */
    write_reg(REG_CONFIG, CONFIG_DOWN);
    write_reg(REG_SETUP_AW, 0x03);       /* 5-byte addresses */
    write_reg(REG_SETUP_RETR, 0x4F);     /* same as the remote */
    write_reg(REG_RF_CH, RF_CHANNEL);
    write_reg(REG_RF_SETUP, 0x06);       /* 1 Mbps, 0 dBm */

    write_reg(REG_FEATURE, 0x06);        /* dynamic payload + ACK payload */
    if (read_reg(REG_FEATURE) != 0x06) { /* older parts need ACTIVATE first */
        rf_cmd(CMD_ACTIVATE, &key, 0, 1);
        write_reg(REG_FEATURE, 0x06);
    }
    write_reg(REG_DYNPD, 0x01);          /* pipe 0 */
    write_reg(REG_EN_AA, 0x01);
    write_reg(REG_EN_RXADDR, 0x01);
    rf_cmd((uint8_t)(CMD_W_REGISTER | REG_RX_ADDR_P0), addr, 0, 5);
    rf_cmd((uint8_t)(CMD_W_REGISTER | REG_TX_ADDR), addr, 0, 5);

    rf_cmd(CMD_FLUSH_TX, 0, 0, 0);
    rf_cmd(CMD_FLUSH_RX, 0, 0, 0);
    write_reg(REG_STATUS, ST_ALL_FLAGS); /* IRQ line goes high */

    load_ack();                          /* payload ready before the first packet */

    RF_IRQ_SetInterruptHandler(rf_irq);
    write_reg(REG_CONFIG, CONFIG_RX);    /* now receiving */
    __delay_ms(5);

    return read_reg(REG_RF_CH) == RF_CHANNEL &&
           read_reg(REG_CONFIG) == CONFIG_RX;
}

bool Wireless_Pending(void)
{
    /* The level check covers an edge missed before the IOC interrupt was
     * enabled, or one that arrived while the MCU was waking up. */
    return rf_event || status_dirty || (RF_IRQ_GetValue() == 0);
}

void Wireless_Update(void)
{
    if (!Wireless_Pending()) return;

    rf_event = false;                    /* clear first so a new edge is not lost */
    drain_rx();
    if (status_dirty) load_ack();
}

void Wireless_RefreshStatus(void)
{
    status_dirty = true;
}
