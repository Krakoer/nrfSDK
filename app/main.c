#include "app.h"
#include "timer.h"
#include "clock.h"
#include "usb.h"
#include "delay.h"

int main(void) {
    enable_hfxo();
    if(!hfxo_enabled()){
        while(1) {}
    }
    usb_init();

    unsigned long timer_delay = timer_alloc();
    init_delay(timer_delay);

    advertiser_run();
}