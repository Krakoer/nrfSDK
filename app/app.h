#pragma once

#include "stdint.h"

void advertiser_run(void);
void sniffer_run(void);

typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint8_t type;
    uint8_t len;
} common_header_t;

// Type 0 - record
typedef struct __attribute__((packed)) {
    uint8_t channel;
    uint32_t addr_ts;
    uint8_t rssi;
    uint8_t flags; // bit 0: CRC, bit 1: clamped, bit 2: bcmatch
    uint32_t end_ts;
} record_header_t;

// Type 1 - stats
typedef struct __attribute__((packed)) {
    uint32_t hw;
    uint32_t slow;
    uint32_t clamped;
    uint32_t built;
    uint32_t bcmatch;
    uint32_t too_short;
    uint32_t tx;
} stats_msg_t;

#define MSG_TYPE_RECORD 0
#define MSG_TYPE_STATS  1