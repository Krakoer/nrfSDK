#include "ble.h"

uint16_t ble_channel_to_freq(uint8_t channel) {
    if (channel <= 10) {
        return 4 + (channel * 2);
    } else if (channel <= 36) {
        return 6 + (channel * 2);
    } else if (channel == 37) {
        return 2;
    } else if (channel == 38) {
        return 26;
    } else if (channel == 39) {
        return 80;
    }
    return 0;
}
