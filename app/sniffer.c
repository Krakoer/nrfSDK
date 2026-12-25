#include "app.h"
#include "ble.h"
#include "config.h"
#include "delay.h"
#include "hal.h"
#include "nvic.h"
#include "ppi.h"
#include "radio.h"
#include "ring.h"
#include "timer.h"
#include "usb.h"

#define REC_MAGIC_0 0x13
#define REC_MAGIC_1 0x12

static struct {
    unsigned long ts_timer, cnt_timer;
    uint8_t buf[2][64];
    uint8_t tx_buf[64];
    ring_buff_t ring;
    volatile uint32_t slow_drops;
    volatile uint32_t clamped;
    volatile uint32_t too_short;
    volatile uint32_t built;
    volatile uint32_t bcmatch;
    volatile uint32_t tx;
    volatile uint8_t channel;
    volatile uint8_t arm_tick;
} snif;

typedef enum {
    PHASE_SNIFFING,
    PHASE_ARMED,
    PHASE_TX,
} phase_t;

static phase_t phase;

static int cur_buf = 0;

void RADIO_IRQHandler(void){
    if(RADIO_EVENTS_ADDRESS){
        nrf_event_clear(&RADIO_EVENTS_ADDRESS);
        if(phase == PHASE_SNIFFING){
            radio_set_pckt_buf(snif.buf[cur_buf^1]);
        }
    }
    if(RADIO_EVENTS_BCMATCH){
        nrf_event_clear(&RADIO_EVENTS_BCMATCH);
        if(phase == PHASE_SNIFFING){
            snif.bcmatch++;
            uint8_t *buf = snif.buf[cur_buf];
            // Check if we must arm
            if(snif.arm_tick && buf[1] >= 6){
                snif.arm_tick = 0;
                radio_disable_short(RADIO_END_START);
                radio_disable_short(RADIO_DISABLED_RXEN);
                radio_enable_short(RADIO_END_DISABLE);
                radio_enable_short(RADIO_DISABLED_TXEN);
                radio_set_pckt_buf(snif.tx_buf);
                phase = PHASE_ARMED;
            }
        }
    }
    if(RADIO_EVENTS_TXREADY){
        nrf_event_clear(&RADIO_EVENTS_TXREADY);
        if(phase == PHASE_ARMED){
            radio_disable_short(RADIO_DISABLED_TXEN);
            radio_enable_short(RADIO_DISABLED_RXEN);
            phase = PHASE_TX;
        }
    }
    if(RADIO_EVENTS_END){
        nrf_event_clear(&RADIO_EVENTS_END);
        if(phase == PHASE_SNIFFING || phase == PHASE_ARMED){
            uint8_t *buf = snif.buf[cur_buf];
            cur_buf = cur_buf ? 0 : 1;
    
            uint8_t flags = 0;
    
            uint32_t addr_ts = timer_read_cc(snif.ts_timer, 0);
            uint32_t end_ts = timer_read_cc(snif.ts_timer, 1);
            int len = buf[1] + 2;
            if(buf[1] < 6){
                // No AdvA
                snif.too_short++;
            }
            if(buf[1] > 38){
                len = 40;
                snif.clamped++;
                flags |= 2;
            }
            if(RADIO_CRCSTATUS){
                flags |= 1;
            }
            if(ring_free(&snif.ring) >= sizeof(common_header_t) + sizeof(record_header_t) + len){
                snif.built++;
                common_header_t cm_header = {
                    .magic = REC_MAGIC_0 | (REC_MAGIC_1 << 8),
                    .len = sizeof(record_header_t) + len,
                    .type = MSG_TYPE_RECORD,
                };
                record_header_t header = {
                    .channel = snif.channel,
                    .flags = flags,
                    .rssi = RADIO_RSSISAMPLE,
                    .addr_ts = addr_ts,
                    .end_ts = end_ts,
                };
                ring_write(&snif.ring, (uint8_t *)&cm_header, sizeof(cm_header));
                ring_write(&snif.ring, (uint8_t *)&header, sizeof(header));
                ring_write(&snif.ring, buf, len);
            } else{
                snif.slow_drops++;
            }
        } else if(phase == PHASE_TX){
            radio_disable_short(RADIO_END_DISABLE);
            radio_enable_short(RADIO_END_START);
            radio_set_pckt_buf(snif.buf[cur_buf]);
            snif.tx++;
            phase = PHASE_SNIFFING;
        }
    }
}

void sniffer_run(void){
    radio_config_t radio_conf = {
        .mode = MODE_BLE_1MBIT,
        .pcnf0 = (radio_pcnf0_t){
            .lflen = 8,
            .s0len = 1,
            .s1len = 0,
            .plen  = PLEN_8BITS,
        },
        .pcnf1 = (radio_pcnf1_t){
            .maxlen = sizeof(snif.buf[0]) - 2,
            .statlen = 0,
            .balen = 3,
            .endian = 0, // Little
            .whiteen = 1,
        },
        .base0 = 0x89BED600UL,
        .prefix0 = 0x0000008EUL,
        .datawhiteiv = 37,
        .rxaddr = 1,
        .txaddr = 0,
        .txpower = RADIO_TXPWR_0DBM,
        .frequency = 2,
        .crccnf = 3 | 1<<8,
        .crcinit = 0x555555,
        .crcpoly = 1<<10|1<<9|1<<6|1<<4|1<<3|1<<1|1,
        .tifs = 150,
    };
    snif.channel = 37;
    radio_configure(&radio_conf);
    radio_set_bcc(64); // BCCSTART will be triggered at ADDRESS when receiving, so we need to wait for 64 bits for the AdvA field to arrive (2 bytes for header + 6 bytes of AdvA)
    
    radio_set_pckt_buf(snif.buf[0]);
    radio_enable_short(RADIO_ADDRESS_RSSISTART);
    radio_enable_short(RADIO_ADDRESS_BCSTART);
    radio_enable_short(RADIO_END_START);
    radio_enable_short(RADIO_READY_START);

    unsigned stats_timer = timer_alloc();
    timer_set_prescaler(stats_timer, 4);
    timer_set_bitmode(stats_timer, TIMER_BITMODE_32BIT);
    timer_set_cc_value(stats_timer, 0, 1000000); // 1s
    timer_set_cmp_clear_short(stats_timer, 0);

    unsigned hop_timer = timer_alloc();
    timer_set_prescaler(hop_timer, 4);
    timer_set_bitmode(hop_timer, TIMER_BITMODE_32BIT);
    timer_set_cc_value(hop_timer, 0, CHANNEL_HOP_INT*1000);
    timer_set_cmp_clear_short(hop_timer, 0);

    unsigned counter_timer = timer_alloc();
    snif.cnt_timer = counter_timer;
    unsigned timestamp_timer = timer_alloc();
    snif.ts_timer = timestamp_timer;
    
    timer_set_mode(timestamp_timer, TIMER_MODE_TIMER);
    timer_set_prescaler(timestamp_timer, 4);
    timer_set_bitmode(timestamp_timer, TIMER_BITMODE_32BIT);

    timer_set_mode(counter_timer, TIMER_MODE_COUNTER);
    timer_set_bitmode(counter_timer, TIMER_BITMODE_32BIT);

    unsigned counter_ppi = ppi_alloc_channel();
    ppi_set_channel_event_addr(counter_ppi, (void*)&RADIO_EVENTS_END);
    ppi_set_channel_task_addr(counter_ppi, (void *)&TIMER_REG(counter_timer, TIMER_TASKS_COUNT_OFFSET));
    ppi_enable_channel(counter_ppi);

    unsigned timestamp_ppi = ppi_alloc_channel();
    ppi_set_channel_event_addr(timestamp_ppi, (void*)&RADIO_EVENTS_ADDRESS);
    ppi_set_channel_task_addr(timestamp_ppi, (void *)&TIMER_REG(timestamp_timer, TIMER_TASKS_CAPTURE_OFFSET(0)));
    ppi_enable_channel(timestamp_ppi);
    unsigned timestamp_end_ppi = ppi_alloc_channel();
    ppi_set_channel_event_addr(timestamp_end_ppi, (void*)&RADIO_EVENTS_END);
    ppi_set_channel_task_addr(timestamp_end_ppi, (void *)&TIMER_REG(timestamp_timer, TIMER_TASKS_CAPTURE_OFFSET(1)));
    ppi_enable_channel(timestamp_end_ppi);

    uint8_t ringbuffer[4096] = { 0 };
    ring_init(&snif.ring, ringbuffer, 4096);
    
    RADIO_EVENTS_RXREADY = 0;
    radio_arm_rx();
    while(RADIO_EVENTS_RXREADY == 0) {}
    RADIO_EVENTS_RXREADY = 0;
    
    radio_enable_irq(RADIO_END_INT);
    radio_enable_irq(RADIO_ADDRESS_INT);
    radio_enable_irq(RADIO_BCMATCH_INT);
    radio_enable_irq(RADIO_TXREADY_INT);
    NVIC_IPR_N(1) = 2 << 5; // 1 is radio
    NVIC_IPR_N(39) = 6 << 5; // 39 is USBD

    timer_start(timestamp_timer);
    timer_start(stats_timer);
    timer_start(counter_timer);
    timer_start(hop_timer);
    RADIO_TASKS_START = 1;

    uint32_t n, k = 0;
    void *ring_buf;
    unsigned hw = 0;

    while(1) {
        ring_peek(&snif.ring, &ring_buf, &n);
        if(n){
            k = usb_write(ring_buf, n);
            ring_consume(&snif.ring, k);
        }
        // Switch channel
        if(timer_check_event_cmp(hop_timer, 0)){
            NVIC_ICER0 = 1<<1; // mask RADIO int
            if(phase != PHASE_SNIFFING){
                NVIC_ISER0 = 1<<1;
            } else{
                timer_clear_event_cmp(hop_timer, 0);
                snif.channel++;
                if(snif.channel == 40){
                    snif.channel = 37;
                }
                nrf_event_clear(&RADIO_EVENTS_DISABLE);
                RADIO_TASKS_DISABLE = 1;
                while(RADIO_EVENTS_DISABLE == 0) { }
                nrf_event_clear(&RADIO_EVENTS_DISABLE);
                nrf_event_clear(&RADIO_EVENTS_END);
                nrf_event_clear(&RADIO_EVENTS_ADDRESS);
                nrf_event_clear(&RADIO_EVENTS_RXREADY);
                nrf_event_clear(&RADIO_EVENTS_TXREADY);
                nrf_event_clear(&RADIO_EVENTS_BCMATCH);
                NVIC_ICPR0 = 1<<1; // Clear pending interrupts
                radio_set_frequency(ble_channel_to_freq(snif.channel));
                radio_set_datawhiteiv(snif.channel);
                cur_buf = 0;
                radio_set_pckt_buf(snif.buf[0]);
                NVIC_ISER0 = 1<<1;
                radio_arm_rx();
                while(RADIO_EVENTS_RXREADY == 0) {}
                nrf_event_clear(&RADIO_EVENTS_RXREADY);
                RADIO_TASKS_START = 1;
            }
        }
        if(timer_check_event_cmp(stats_timer, 0)){
            timer_clear_event_cmp(stats_timer, 0);
            // Gate the RADIO interrupts between the write
            NVIC_ICER0 = 1<<1;
            snif.arm_tick = 1; // Use timer for sending SCAN_REQ as well
            // Send stats to USB ring
            timer_capture(snif.cnt_timer, 0);
            hw = timer_read_cc(snif.cnt_timer, 0);
            common_header_t cm_header = {
                .len = sizeof(stats_msg_t),
                .magic = REC_MAGIC_0 | (REC_MAGIC_1 << 8),
                .type = MSG_TYPE_STATS, 
            };
            stats_msg_t msg = {
                .built = snif.built,
                .hw = hw,
                .clamped = snif.clamped,
                .slow = snif.slow_drops,
                .bcmatch = snif.bcmatch,
                .too_short = snif.too_short,
                .tx = snif.tx,
            };

            if(ring_free(&snif.ring) >= sizeof(common_header_t) + sizeof(stats_msg_t)){
                ring_write(&snif.ring, (uint8_t *)&cm_header, sizeof(cm_header));
                ring_write(&snif.ring, (uint8_t *)&msg, sizeof(msg));
            }

            NVIC_ISER0 = 1<<1;
        }
    }
}