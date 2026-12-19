#include "ble_ad.h"
#include "ble_adv.h"
#include "clock.h"
#include "gpio.h"
#include "gpiote.h"
#include "hal.h"
#include "led.h"
#include "nrf52_regs.h"
#include "ppi.h"
#include "radio.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "delay.h"
#include "rng.h"
#include "usb.h"
#include "ble.h"

const uint8_t MAC[] = {
    0xde,
    0xad,
    0xbe,
    0xef,
    0xca,
    0xfe,
};

const uint8_t SERVICE_ID[] = {0x0D, 0x18};

const uint8_t SHORT_NAME[] = "Fake Crimpy";

typedef enum {
    PHASE_ADV,
    PHASE_RX_RAMP,
    PHASE_RX,
    PHASE_REQ,
    PHASE_RSP_RAMP,
    PHASE_RSP,
    PHASE_DONE,
} phase_t;

static phase_t phase;

int main(void)
{
    enable_hfxo();
    if(!hfxo_enabled()){
        while(1) {}
    }
    usb_init();

    unsigned long timer_delay = timer_alloc();
    init_delay(timer_delay);

    radio_config_t radio_conf = {
        .mode = MODE_BLE_1MBIT,
        .pcnf0 = (radio_pcnf0_t){
            .lflen = 8,
            .s0len = 1,
            .s1len = 0,
            .plen  = PLEN_8BITS,
        },
        .pcnf1 = (radio_pcnf1_t){
            .maxlen = 255,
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

    radio_configure(&radio_conf);
    // BCCSTART will be triggered at ADDRESS when receiving, so we need to wait for 112 bits for the AdvA field to arrive
    radio_set_bcc(112);

    uint8_t adv_buf[257] = {0};
    uint8_t rsp_buf[257] = {0};
    
    radio_set_pckt_buf(adv_buf);
    ad_item_t adv_ad_data[2] = {
        // Flags
        (ad_item_t){
            .length = 1,
            .type = 1,
            .value = (const uint8_t *)"\x06",
        },
        // Name
        (ad_item_t){
            .length = 11,
            .type = 9,
            .value = SHORT_NAME,
        },
    };
    ad_item_t rsp_ad_data[2] = {
        // Name
        (ad_item_t){
            .length = 11,
            .type = 9,
            .value = SHORT_NAME,
        },
        // Complete List of 16-bit Service or Service Class UUIDs
        (ad_item_t){
            .length = 2,
            .type = 0x03,
            .value = SERVICE_ID,
        },
    };
    uint8_t adv_ad_buffer[64] = {0};
    uint8_t rsp_ad_buffer[64] = {0};
    unsigned adv_ad_len = 0;
    unsigned rsp_ad_len = 0;
    build_ad_data(adv_ad_data, 2, adv_ad_buffer, 64, &adv_ad_len);
    build_ad_data(rsp_ad_data, 2, rsp_ad_buffer, 64, &rsp_ad_len);
    ble_adv_packet_t adv_pckt = (ble_adv_packet_t){
        .addr = MAC,
        .header = (ble_adv_header_t){
            .adv_type = ADV_IND,
            .rx_add = 0,
            .tx_add = 1,
        },
        .adv_data = adv_ad_buffer,
        .adv_len = adv_ad_len,
    };
    ble_adv_packet_t rsp_pckt = (ble_adv_packet_t){
        .addr = MAC,
        .header = (ble_adv_header_t){
            .adv_type = SCAN_RSP,
            .rx_add = 0,
            .tx_add = 1,
        },
        .adv_data = rsp_ad_buffer,
        .adv_len = rsp_ad_len,
    };

    ble_adv_to_raw(adv_buf, 257, &adv_pckt);
    ble_adv_to_raw(rsp_buf, 257, &rsp_pckt);

    unsigned random = 0;

    // RX packet
    // radio_packet_t pckt = { 0 };
    uint8_t buf[257] = {0};
    //pckt.payload = buf;
    //pckt.buf_len = 257;

    int channel = 37;

    unsigned long rx_timeout_timer = timer_alloc();
    // 1MHz = 16MHz/(2^4), so 1 tick is 1 us
    timer_set_prescaler(rx_timeout_timer, 4);
    // Set RX timeout to 100us
    timer_set_cc_value(rx_timeout_timer, 0, 100);
    timer_set_mode(rx_timeout_timer, TIMER_MODE_TIMER);

    timer_set_cmp_clear_short(rx_timeout_timer, 0);
    timer_set_cmp_stop_short(rx_timeout_timer, 0);

    int timeout_ppi = ppi_alloc_channel();
    ppi_set_channel_event_addr(timeout_ppi, (void *)&TIMER_REG(rx_timeout_timer, TIMER_EVENTS_COMPARE_OFFSET(0)));
    ppi_set_channel_task_addr(timeout_ppi, (void *)&RADIO_TASKS_DISABLE);
    ppi_enable_channel(timeout_ppi);

    int timed_out = 0;
    int addr_rejected = 0;
    int addr_ok = 0;
    int no_bcmatch = 0;
    
    while(1) {
        // Phase 0: configure
        radio_set_frequency(ble_channel_to_freq(channel));
        radio_set_datawhiteiv(channel);
        // Phase 1: advertise
        radio_set_pckt_buf(adv_buf);
        radio_enable_short(RADIO_READY_START);
        radio_enable_short(RADIO_END_DISABLE);
        radio_enable_short(RADIO_DISABLED_RXEN);
        
        nrf_event_clear(&RADIO_EVENTS_END);
        phase = PHASE_ADV;
        radio_arm_tx();

        // Phase 2: loop
        while(phase != PHASE_DONE){
            // Wait for an event
            switch(phase){
                case PHASE_ADV:
                    while(RADIO_EVENTS_END == 0) {}
                    nrf_event_clear(&RADIO_EVENTS_END);
                    // Address has been set too
                    nrf_event_clear(&RADIO_EVENTS_ADDRESS);
                    // End in ADV means adv packet was sent, change pckt while rx ramp up and advance
                    radio_set_pckt_buf(buf);
                    // Clear event RX RAMP will wait
                    nrf_event_clear(&RADIO_EVENTS_RXREADY);
                    phase = PHASE_RX_RAMP;
                    break;
                case PHASE_RX_RAMP:
                    while(RADIO_EVENTS_RXREADY == 0) {}
                    // RX ready while in RX RAMP means we can start timeout & disable short
                    nrf_event_clear(&RADIO_EVENTS_RXREADY);
                    timer_start(rx_timeout_timer);
                    radio_disable_short(RADIO_DISABLED_RXEN);
                    radio_enable_short(RADIO_ADDRESS_BCSTART);
                    // Clear events RX will wait
                    nrf_event_clear(&RADIO_EVENTS_DISABLE);
                    nrf_event_clear(&RADIO_EVENTS_ADDRESS);
                    phase = PHASE_RX;
                    break;
                case PHASE_RX:
                    while(RADIO_EVENTS_DISABLE == 0 && RADIO_EVENTS_ADDRESS == 0) {}
                    // Addr while in RX means we got a REQ packet, disarm the timer
                    // and wait for the adva to arrive
                    if(RADIO_EVENTS_ADDRESS){
                        nrf_event_clear(&RADIO_EVENTS_ADDRESS);
                        timer_stop(rx_timeout_timer);
                        timer_clear(rx_timeout_timer);
                        // Clear event REQ will wait
                        nrf_event_clear(&RADIO_EVENTS_BCMATCH);
                        nrf_event_clear(&RADIO_EVENTS_END);
                        phase = PHASE_REQ;
                    }
                    // Disabled while in RX means we have timeout
                    else if(RADIO_EVENTS_DISABLE){
                        nrf_event_clear(&RADIO_EVENTS_DISABLE);
                        timer_clear_event_cmp(rx_timeout_timer, 0);
                        phase = PHASE_DONE;
                        timed_out += 1;
                    }
                    break;
                case PHASE_REQ: {
                    int adva_ok = 1;
                    while(RADIO_EVENTS_BCMATCH == 0 && RADIO_EVENTS_END == 0 && RADIO_EVENTS_DISABLE == 0) {}
                    radio_disable_short(RADIO_ADDRESS_BCSTART);

                    if(RADIO_EVENTS_BCMATCH){
                        // BCMATCH while in REQ means we got the adva of the SCAN_REQ.
                        // If AdvA is ours, stop timeout, enable TX short & answer
                        // Otherwise, ignore.
                        nrf_event_clear(&RADIO_EVENTS_BCMATCH);
                        // Compare AdvA with our address
                        for(int i = 0; i < 6; i++){
                            if(buf[8+i] != MAC[5-i]){
                                adva_ok = 0;
                                break;
                            }
                        }
                        // Not for us, abort
                        if(!adva_ok){
                            phase = PHASE_DONE;
                            addr_rejected += 1;
                        } else{
                            radio_enable_short(RADIO_DISABLED_TXEN);
                            radio_set_pckt_buf(rsp_buf);
                            // Clear event RSP RAMP will wait
                            nrf_event_clear(&RADIO_EVENTS_TXREADY);
                            phase = PHASE_RSP_RAMP;
                            addr_ok += 1;
                        }
                    } else if(RADIO_EVENTS_END) {
                        nrf_event_clear(&RADIO_EVENTS_END);
                        phase = PHASE_DONE;
                        no_bcmatch += 1;
                    } else if(RADIO_EVENTS_DISABLE) {
                        nrf_event_clear(&RADIO_EVENTS_DISABLE);
                        phase = PHASE_DONE;
                        no_bcmatch += 1;
                    }
                    break;
                }
                case PHASE_RSP_RAMP:
                    while(RADIO_EVENTS_TXREADY == 0) {}
                    nrf_event_clear(&RADIO_EVENTS_TXREADY);
                    // TX ready while in RSP_RAMP means RSP started, disable the short
                    radio_disable_short(RADIO_DISABLED_TXEN);
                    // Clear event RSP will wait
                    nrf_event_clear(&RADIO_EVENTS_END);
                    phase = PHASE_RSP;
                    break;
                case PHASE_RSP:
                    while(RADIO_EVENTS_END == 0) {}
                    nrf_event_clear(&RADIO_EVENTS_END);
                    phase = PHASE_DONE;
                    break;
                default:
                    break;
            }
        }

        // Change channel
        channel++;
        if(channel == 40) channel = 37;

        // Clear AdvA from previous round
        memset(&buf[8], 0, 6);

        // Print out counter:
        usb_print("Timeout: ");
        usb_print_dec(timed_out);
        usb_println("");

        usb_print("Rejected: ");
        usb_print_dec(addr_rejected);
        usb_println("");

        usb_print("No BCMATCH: ");
        usb_print_dec(no_bcmatch);
        usb_println("");

        usb_print("Ok: ");
        usb_print_dec(addr_ok);
        usb_println("");

        // Transmit every 100ms + random delay between 0 and 10ms
        rng_get(&random);
        random %= 11;
        delay(100+random);
    }
}