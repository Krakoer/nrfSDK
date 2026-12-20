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

const volatile int K = 159;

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
    unsigned long measure_timer = timer_alloc();
    unsigned long watchdog_timer = timer_alloc();
    // 1MHz = 16MHz/(2^4), so 1 tick is 1 us
    timer_set_prescaler(rx_timeout_timer, 4);
    // Set RX timeout to 100us
    timer_set_cc_value(rx_timeout_timer, 0, 100);
    timer_set_mode(rx_timeout_timer, TIMER_MODE_TIMER);
    timer_set_cmp_clear_short(rx_timeout_timer, 0);
    timer_set_cmp_stop_short(rx_timeout_timer, 0);

    timer_set_prescaler(measure_timer, 0);
    timer_set_mode(measure_timer, TIMER_MODE_TIMER);
    timer_set_bitmode(measure_timer, TIMER_BITMODE_32BIT);

    timer_set_prescaler(watchdog_timer, 4);
    timer_set_mode(watchdog_timer, TIMER_MODE_TIMER);
    timer_set_cc_value(watchdog_timer, 0, 5000);
    timer_set_bitmode(watchdog_timer, TIMER_BITMODE_32BIT);
    timer_set_cmp_stop_short(watchdog_timer, 0);

    int measure_ppi1 = ppi_alloc_channel();
    int measure_ppi2 = ppi_alloc_channel();
    int measure_ppi3 = ppi_alloc_channel();
    ppi_set_channel_event_addr(measure_ppi1, (void *)&RADIO_EVENTS_BCMATCH);
    ppi_set_channel_task_addr(measure_ppi1, (void *)&TIMER_REG(measure_timer, TIMER_TASKS_CAPTURE_OFFSET(0)));
    ppi_set_channel_event_addr(measure_ppi2, (void *)&RADIO_EVENTS_END);
    ppi_set_channel_task_addr(measure_ppi2, (void *)&TIMER_REG(measure_timer, TIMER_TASKS_CAPTURE_OFFSET(1)));
    ppi_set_channel_event_addr(measure_ppi3, (void *)&RADIO_EVENTS_DISABLE);
    ppi_set_channel_task_addr(measure_ppi3, (void *)&TIMER_REG(measure_timer, TIMER_TASKS_CAPTURE_OFFSET(2)));
    ppi_enable_channel(measure_ppi1);
    ppi_enable_channel(measure_ppi2);
    ppi_enable_channel(measure_ppi3);

    int timeout_ppi = ppi_alloc_channel();
    ppi_set_channel_event_addr(timeout_ppi, (void *)&TIMER_REG(rx_timeout_timer, TIMER_EVENTS_COMPARE_OFFSET(0)));
    ppi_set_channel_task_addr(timeout_ppi, (void *)&RADIO_TASKS_DISABLE);
    ppi_enable_channel(timeout_ppi);

    int watchdog_ppi = ppi_alloc_channel();
    ppi_set_channel_event_addr(watchdog_ppi, (void *)&TIMER_REG(watchdog_timer, TIMER_EVENTS_COMPARE_OFFSET(0)));
    ppi_set_channel_task_addr(watchdog_ppi, (void *)&RADIO_TASKS_DISABLE);
    ppi_enable_channel(watchdog_ppi);

    int success = 0;
    unsigned cc0 = 0;
    unsigned cc1 = 0;
    unsigned cc2 = 0;
    unsigned abort = 0;

    timer_start(measure_timer);
    
    while(1) {
        success = 0;
        // Phase 0: configure
        radio_set_frequency(ble_channel_to_freq(channel));
        radio_set_datawhiteiv(channel);
        // Phase 1: advertise
        radio_set_pckt_buf(adv_buf);
        radio_enable_short(RADIO_READY_START);
        radio_enable_short(RADIO_END_DISABLE);
        radio_enable_short(RADIO_DISABLED_RXEN);
        radio_disable_short(RADIO_ADDRESS_BCSTART);
        radio_disable_short(RADIO_DISABLED_TXEN);
        
        nrf_event_clear(&RADIO_EVENTS_END);
        nrf_event_clear(&RADIO_EVENTS_DISABLE);
        nrf_event_clear(&RADIO_EVENTS_ADDRESS);
        nrf_event_clear(&RADIO_EVENTS_BCMATCH);
        nrf_event_clear(&RADIO_EVENTS_RXREADY);
        nrf_event_clear(&RADIO_EVENTS_TXREADY);
        phase = PHASE_ADV;
        radio_arm_tx();

        timer_stop(watchdog_timer);
        timer_stop(rx_timeout_timer);
        timer_clear(watchdog_timer);
        timer_clear(rx_timeout_timer);
        timer_clear_event_cmp(watchdog_timer, 0);
        timer_clear_event_cmp(rx_timeout_timer, 0);
        timer_start(watchdog_timer);
        // Phase 2: loop
        while(phase != PHASE_DONE){
            // Wait for an event
            switch(phase){
                case PHASE_ADV:
                    while(timer_check_event_cmp(watchdog_timer, 0) == 0 && RADIO_EVENTS_END == 0) {}
                    // Watchdog fired
                    if(timer_check_event_cmp(watchdog_timer, 0)){
                        timer_clear_event_cmp(watchdog_timer, 0);
                        abort ++;
                        phase = PHASE_DONE;
                        break;
                    }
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
                    while(timer_check_event_cmp(watchdog_timer, 0) == 0 && RADIO_EVENTS_RXREADY == 0) {}
                    // Watchdog fired
                    if(timer_check_event_cmp(watchdog_timer, 0)){
                        timer_clear_event_cmp(watchdog_timer, 0);
                        abort ++;
                        phase = PHASE_DONE;
                        break;
                    }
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
                    while(timer_check_event_cmp(watchdog_timer, 0) == 0 && RADIO_EVENTS_DISABLE == 0 && RADIO_EVENTS_ADDRESS == 0) {}
                    // Watchdog fired
                    if(timer_check_event_cmp(watchdog_timer, 0)){
                        timer_clear_event_cmp(watchdog_timer, 0);
                        abort ++;
                        phase = PHASE_DONE;
                        break;
                    }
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
                    }
                    break;
                case PHASE_REQ: {
                    int adva_ok = 1;
                    while(timer_check_event_cmp(watchdog_timer, 0) == 0  && RADIO_EVENTS_BCMATCH == 0 && RADIO_EVENTS_END == 0 && RADIO_EVENTS_DISABLE == 0) {}
                    if(RADIO_EVENTS_BCMATCH){
                        // BCMATCH while in REQ means we got the adva of the SCAN_REQ.
                        // If AdvA is ours, stop timeout, enable TX short & answer
                        // Otherwise, ignore.
                        RADIO_EVENTS_BCMATCH = 0;
                        // Compare AdvA with our address
                        for(int i = 0; i < 6; i++){
                            if(buf[8+i] != MAC[5-i]){
                                adva_ok = 0;
                                break;
                            }
                        }
                        //usb_hex_dump(&buf[8], 6);
                        unsigned k = K;
                        while (k--) { __asm__ volatile ("nop"); }
                        // Not for us, abort
                        if(!adva_ok){
                            phase = PHASE_DONE;
                        } else{
                            radio_enable_short(RADIO_DISABLED_TXEN);
                            radio_disable_short(RADIO_ADDRESS_BCSTART);
                            timer_capture(measure_timer, 3);
                            radio_set_pckt_buf(rsp_buf);
                            // Clear event RSP RAMP will wait
                            nrf_event_clear(&RADIO_EVENTS_TXREADY);
                            phase = PHASE_RSP_RAMP;
                        }
                    } else if(RADIO_EVENTS_END) {
                        nrf_event_clear(&RADIO_EVENTS_END);
                        phase = PHASE_DONE;
                    } else if(RADIO_EVENTS_DISABLE) {
                        nrf_event_clear(&RADIO_EVENTS_DISABLE);
                        phase = PHASE_DONE;
                    } else {
                        // Watchdog fired
                        timer_clear_event_cmp(watchdog_timer, 0);
                        abort ++;
                        phase = PHASE_DONE;
                    }
                    break;
                }
                case PHASE_RSP_RAMP:
                    while(timer_check_event_cmp(watchdog_timer, 0) == 0 && RADIO_EVENTS_TXREADY == 0) {}
                    // Watchdog fired
                    if(timer_check_event_cmp(watchdog_timer, 0)){
                        timer_clear_event_cmp(watchdog_timer, 0);
                        abort ++;
                        phase = PHASE_DONE;
                        break;
                    }
                    // Latch END and DISABLED measurement, which at the time of RADIO_EVENTS_TXREADY should have occured
                    cc1 = TIMER_REG(measure_timer, TIMER_CC_OFFSET(1));
                    cc2 = TIMER_REG(measure_timer, TIMER_CC_OFFSET(2));
                    success = 1;
                    nrf_event_clear(&RADIO_EVENTS_TXREADY);
                    // TX ready while in RSP_RAMP means RSP started, disable the short
                    radio_disable_short(RADIO_DISABLED_TXEN);
                    // Clear event RSP will wait
                    nrf_event_clear(&RADIO_EVENTS_END);
                    phase = PHASE_RSP;
                    break;
                case PHASE_RSP:
                    while(timer_check_event_cmp(watchdog_timer, 0) == 0 && RADIO_EVENTS_END == 0) {}
                    // Watchdog fired
                    if(timer_check_event_cmp(watchdog_timer, 0)){
                        timer_clear_event_cmp(watchdog_timer, 0);
                        abort ++;
                        phase = PHASE_DONE;
                        break;
                    }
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
        cc0 = TIMER_REG(measure_timer, TIMER_CC_OFFSET(0));
        if(success && cc1-cc0 == 386){
            usb_println("Margins: ");
            usb_print("C1 - C0: ");
            usb_print_dec(cc1-cc0);
            usb_println(" ticks");
            usb_print("C2 - C1: ");
            usb_print_dec(cc2-cc1);
            usb_println(" ticks");
            usb_print("C2 - C3: ");
            usb_print_dec(cc2-TIMER_REG(measure_timer, TIMER_CC_OFFSET(3)));
            usb_println(" ticks");
        }
        usb_print("Aborts: ");
        usb_print_dec(abort);
        usb_println("");
        
        // Transmit every 100ms + random delay between 0 and 10ms
        rng_get(&random);
        random %= 11;
        delay(100+random);
    }
}