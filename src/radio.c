#include "radio.h"
#include "nvic.h"
#include "hal.h"
#include "timer.h"
#include <stdint.h>

static inline unsigned long radio_pcnf0_encode(radio_pcnf0_t cfg)
{
    return  ((cfg.lflen & 0xFUL)        << CNF0_LFLEN_POS)
          | ((cfg.s0len & 0x1UL)        << CNF0_S0LEN_POS)
          | ((cfg.s1len & 0xFUL)        << CNF0_S1LEN_POS)
          | (((unsigned long)cfg.plen)  << CNF0_PLEN_POS);
}

static inline unsigned long radio_pcnf1_encode(radio_pcnf1_t cfg)
{
    return  ((cfg.maxlen & 0xFFUL)      << CNF1_MAXLEN_POS)
          | ((cfg.statlen & 0xFFUL)     << CNF1_STATLEN_POS)
          | ((cfg.balen & 0x7UL)        << CNF1_BALEN_POS)
          | ((cfg.endian & 0x1UL)       << CNF1_ENDIAN_POS)
          | ((cfg.whiteen & 0x1UL)      << CNF1_WHITEEN_POS);
}

void radio_configure(const radio_config_t *cfg){
    RADIO_MODE = cfg->mode;
    RADIO_PCNF0 = radio_pcnf0_encode(cfg->pcnf0);
    RADIO_PCNF1 = radio_pcnf1_encode(cfg->pcnf1);
    RADIO_BASE0 = cfg->base0;
    RADIO_PREFIX0 = cfg->prefix0;
    RADIO_DATAWHITEIV = cfg->datawhiteiv;
    RADIO_RXADDRESSES = cfg->rxaddr;
    RADIO_TXADDRESS = cfg->txaddr;
    RADIO_TXPOWER = cfg->txpower;
    RADIO_FREQUENCY = cfg->frequency;
    RADIO_CRCCNF = cfg->crccnf;
    RADIO_CRCPOLY = cfg->crcpoly;
    RADIO_CRCINIT = cfg->crcinit;
    RADIO_TIFS = cfg->tifs;
}

void radio_set_frequency(unsigned freq){
    RADIO_FREQUENCY = freq;
}

void radio_set_datawhiteiv(unsigned iv){
    RADIO_DATAWHITEIV = iv;
}

void radio_arm_rx(){
    RADIO_TASKS_RXEN = 1;
}

void radio_enable_tx(){
    RADIO_EVENTS_READY = 0;
    RADIO_TASKS_TXEN = 1;
    while(RADIO_EVENTS_READY == 0) { }
    RADIO_EVENTS_READY = 0;
}

void radio_arm_tx(){
    RADIO_TASKS_TXEN = 1;
}

void radio_set_pckt_buf(void *buf){
    RADIO_PACKET_PTR = (long unsigned int)buf;
}

void radio_disable(){
    RADIO_EVENTS_DISABLE = 0;
    RADIO_TASKS_DISABLE = 1;
    while(RADIO_EVENTS_DISABLE == 0) { }
    RADIO_EVENTS_DISABLE = 0;
}

void radio_enable_short(int short_num){
    RADIO_SHORTS |= 1UL<<short_num;
}

void radio_disable_short(int short_num){
    RADIO_SHORTS &= ~(1UL<<short_num);
}

void radio_enable_irq(int int_n){
    RADIO_INTENSET = (1UL<<int_n);
    NVIC_ISER0 = (1UL<<1); // RADIO ID is 1
}

void radio_set_bcc(unsigned bcc){
    RADIO_BCC = bcc;
}