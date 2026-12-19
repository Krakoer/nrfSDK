#pragma once

#include <stdint.h>

#define RADIO_BASE 0x40001000
#define RADIO_TASKS_TXEN (*(volatile unsigned long *)(RADIO_BASE + 0x000))
#define RADIO_TASKS_RXEN (*(volatile unsigned long *)(RADIO_BASE + 0x004))
#define RADIO_TASKS_START (*(volatile unsigned long *)(RADIO_BASE + 0x008))
#define RADIO_TASKS_STOP (*(volatile unsigned long *)(RADIO_BASE + 0x00C))
#define RADIO_TASKS_DISABLE (*(volatile unsigned long *)(RADIO_BASE + 0x010))
#define RADIO_EVENTS_READY (*(volatile unsigned long *)(RADIO_BASE + 0x100))
#define RADIO_EVENTS_ADDRESS (*(volatile unsigned long *)(RADIO_BASE + 0x104))
#define RADIO_EVENTS_END (*(volatile unsigned long *)(RADIO_BASE + 0x10C))
#define RADIO_EVENTS_DISABLE (*(volatile unsigned long *)(RADIO_BASE + 0x110))
#define RADIO_EVENTS_DEVMATCH (*(volatile unsigned long *)(RADIO_BASE + 0x114))
#define RADIO_EVENTS_DEVMISS (*(volatile unsigned long *)(RADIO_BASE + 0x118))
#define RADIO_EVENTS_BCMATCH (*(volatile unsigned long *)(RADIO_BASE + 0x128))
#define RADIO_EVENTS_TXREADY (*(volatile unsigned long *)(RADIO_BASE + 0x154))
#define RADIO_EVENTS_RXREADY (*(volatile unsigned long *)(RADIO_BASE + 0x158))
#define RADIO_SHORTS (*(volatile unsigned long *)(RADIO_BASE + 0x200))
#define RADIO_INTENSET (*(volatile unsigned long *)(RADIO_BASE + 0x304))
#define RADIO_CRCSTATUS (*(volatile unsigned long *)(RADIO_BASE + 0x400))
#define RADIO_PACKET_PTR (*(volatile unsigned long *)(RADIO_BASE + 0x504))
#define RADIO_FREQUENCY (*(volatile unsigned long *)(RADIO_BASE + 0x508))
#define RADIO_TXPOWER (*(volatile unsigned long *)(RADIO_BASE + 0x50C))
#define RADIO_MODE (*(volatile unsigned long *)(RADIO_BASE + 0x510))
// Disabled  0  RADIO is in the Disabled state
// RxRu      1  RADIO is in the RXRU state
// RxIdle    2  RADIO is in the RXIDLE state
// Rx        3  RADIO is in the RX state
// RxDisable 4  RADIO is in the RXDISABLED state
// TxRu      9  RADIO is in the TXRU state
// TxIdle    10 RADIO is in the TXIDLE state
// Tx        11 RADIO is in the TX state
// TxDisable 12 RADIO is in the TXDISABLED state
#define RADIO_PCNF0 (*(volatile unsigned long *)(RADIO_BASE + 0x514))
#define RADIO_PCNF1 (*(volatile unsigned long *)(RADIO_BASE + 0x518))
#define RADIO_BASE0 (*(volatile unsigned long *)(RADIO_BASE + 0x51C))
#define RADIO_PREFIX0 (*(volatile unsigned long *)(RADIO_BASE + 0x524))
#define RADIO_TXADDRESS (*(volatile unsigned long *)(RADIO_BASE + 0x52C))
#define RADIO_RXADDRESSES (*(volatile unsigned long *)(RADIO_BASE + 0x530))
#define RADIO_CRCCNF (*(volatile unsigned long *)(RADIO_BASE + 0x534))
#define RADIO_CRCPOLY (*(volatile unsigned long *)(RADIO_BASE + 0x538))
#define RADIO_CRCINIT (*(volatile unsigned long *)(RADIO_BASE + 0x53C))
#define RADIO_TIFS (*(volatile unsigned long *)(RADIO_BASE + 0x544))
#define RADIO_STATE (*(volatile unsigned long *)(RADIO_BASE + 0x550))
#define RADIO_DATAWHITEIV (*(volatile unsigned long *)(RADIO_BASE + 0x554))
#define RADIO_BCC (*(volatile unsigned long *)(RADIO_BASE + 0x560))
#define RADIO_DAB_N(n) (*(volatile unsigned long *)(RADIO_BASE + 0x600+4*(n)))
#define RADIO_DAP_N(n) (*(volatile unsigned long *)(RADIO_BASE + 0x620+4*(n)))
#define RADIO_DACNF (*(volatile unsigned long *)(RADIO_BASE + 0x640))
#define RADIO_MODECNF0 (*(volatile unsigned long *)(RADIO_BASE + 0x650))

#define RADIO_READY_START 0
#define RADIO_END_DISABLE 1
#define RADIO_DISABLED_TXEN 2
#define RADIO_DISABLED_RXEN 3
#define RADIO_ADDRESS_RSSISTART 4
#define RADIO_END_START 5
#define RADIO_ADDRESS_BCSTART 6
#define RADIO_DISABLED_RSSISTOP 8
#define RADIO_RXREADY_CCASTART 11
#define RADIO_CCAIDLE_TXEN 12
#define RADIO_CCABUSY_DISABLE 13
#define RADIO_FRAMESTART_BCSTART 14
#define RADIO_READY_EDSTART 15
#define RADIO_EDEND_DISABLE 16
#define RADIO_CCAIDLE_STOP 17
#define RADIO_TXREADY_START 18
#define RADIO_RXREADY_START 19
#define RADIO_PHYEND_DISABLE 20
#define RADIO_PHYEND_START 21

#define RADIO_READY_INT 0
#define RADIO_ADDRESS_INT 1
#define RADIO_PAYLOAD_INT 2
#define RADIO_END_INT 3
#define RADIO_DISABLED_INT 4
#define RADIO_DEVMATCH_INT 5
#define RADIO_DEVMISS_INT 6
#define RADIO_RSSIEND_INT 7
#define RADIO_BCMATCH_INT 10
#define RADIO_CRCOK_INT 12
#define RADIO_CRCERROR_INT 13
#define RADIO_FRAMESTART_INT 14
#define RADIO_EDEND_INT 15
#define RADIO_EDSTOPPED_INT 16
#define RADIO_CCAIDLE_INT 17
#define RADIO_CCABUSY_INT 18
#define RADIO_CCASTOPPED_INT 19
#define RADIO_RATEBOOST_INT 20
#define RADIO_TXREADY_INT 21
#define RADIO_RXREADY_INT 22
#define RADIO_MHRMATCH_INT 23
#define RADIO_SYNC_INT 26
#define RADIO_PHYEND_INT 27

#define CNF0_LFLEN_POS 0UL
#define CNF0_S0LEN_POS 8UL
#define CNF0_S1LEN_POS 16UL
#define CNF0_CILEN_POS 22UL
#define CNF0_PLEN_POS 24UL
#define CNF0_CRCINC_POS 26UL
#define CNF0_TERMLEN_POS 28UL

#define CNF1_MAXLEN_POS 0UL
#define CNF1_STATLEN_POS 8UL
#define CNF1_BALEN_POS 16UL
#define CNF1_ENDIAN_POS 24UL
#define CNF1_WHITEEN_POS 25UL

#define RADIO_TXPWR_POS8DBM 0x8  // +8 dBm
#define RADIO_TXPWR_POS7DBM 0x7  // +7 dBm
#define RADIO_TXPWR_POS6DBM 0x6  // +6 dBm
#define RADIO_TXPWR_POS5DBM 0x5  // +5 dBm
#define RADIO_TXPWR_POS4DBM 0x4  // +4 dBm
#define RADIO_TXPWR_POS3DBM 0x3  // +3 dBm
#define RADIO_TXPWR_POS2DBM 0x2  // +2 dBm
#define RADIO_TXPWR_0DBM 0x0  // 0 dBm
#define RADIO_TXPWR_NEG4DBM 0xFC //  -4 dBm
#define RADIO_TXPWR_NEG8DBM 0xF8 //  -8 dBm
#define RADIO_TXPWR_NEG12DBM 0xF4 //  -12 dBm
#define RADIO_TXPWR_NEG16DBM 0xF0 //  -16 dBm
#define RADIO_TXPWR_NEG20DBM 0xEC //  -20 dBm
#define RADIO_TXPWR_NEG30DBM 0xE2 //  -40 dBm

typedef enum {
    PLEN_8BITS = 0,
    PLEN_16BITS = 1,
    PLEN_32BITS = 2,
    PLEN_LONGRANGE = 3,
} radio_plen_t;

typedef enum {
    MODE_NRF_1MBIT = 0, // 1 Mbit/s Nordic proprietary radio mode
    MODE_NRF_2MBIT = 1, // 2 Mbit/s Nordic proprietary radio mode
    MODE_BLE_1MBIT = 3, // 1 Mbit/s BLE
    MODE_BLE_2MBIT = 4, // 2 Mbit/s BLE
    MODE_BLE_LR125KBIT = 5, // Long range 125 kbit/s TX, 125 kbit/s and 500 kbit/s RX
    MODE_BLE_LR500KBIT = 6, // Long range 500 kbit/s TX, 125 kbit/s and 500 kbit/s RX
} radio_mode_t;

typedef struct {
    unsigned     lflen;   // Length on air of LENGTH field in number of bits.
    unsigned     s0len;   // Length on air of S0 field in number of bytes.
    unsigned     s1len;   // Length on air of S1 field in number of bits.
    radio_plen_t plen;    // Length of preamble on air. Decision point: TASKS_START task.
} radio_pcnf0_t;

typedef struct {
    unsigned     maxlen;  // Maximum length of packet payload.
    unsigned     statlen; // Static length in number of bytes.
    unsigned     balen;   // Base address length in number of bytes.
    unsigned     endian;   // On air endianness of packet, this applies to the S0, LENGTH, S1 and the PAYLOAD fields.
    unsigned     whiteen;   // Enable or disable packet whitening.
} radio_pcnf1_t;

typedef struct {
    radio_mode_t mode;
    radio_pcnf0_t pcnf0;
    radio_pcnf1_t pcnf1;
    unsigned base0;
    unsigned prefix0;
    unsigned datawhiteiv;
    unsigned txaddr;
    unsigned rxaddr;
    unsigned frequency;
    unsigned crccnf;
    unsigned crcinit;
    unsigned crcpoly;
    unsigned txpower;
    unsigned tifs;
    unsigned long timer_base; // Base addr of the timer instance used to measure packet timestamps (0 if no measurement)
    int timer_cc; // CC of the timer instance used to measure packet timestamps
} radio_config_t;

typedef struct {
    uint8_t *payload;
    unsigned len;
    unsigned buf_len;
    int crc_status;
    unsigned long timestamp_ticks;
} radio_packet_t;

typedef void (*radio_irq_cb_t)(void);

void radio_configure(const radio_config_t *cfg);
void radio_enable_rx();
void radio_arm_rx();
void radio_enable_tx();
void radio_arm_tx();
void radio_disable();
void radio_enable_short(int short_num);
void radio_disable_short(int short_num);
void radio_enable_irq(int int_n);
void radio_register_irq_handler(radio_irq_cb_t handler);
void radio_set_rx_slot(radio_packet_t *slot);
void radio_set_pckt_buf(void *buf);
int radio_packet_ready();
void radio_slot_available();
unsigned radio_get_dropped_count();
unsigned radio_get_received_count();
void radio_set_frequency(unsigned freq);
void radio_set_datawhiteiv(unsigned iv);
void radio_set_bcc(unsigned bcc);