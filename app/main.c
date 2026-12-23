#include "app.h"
#include "timer.h"
#include "clock.h"
#include "usb.h"
#include "delay.h"
#include "config.h"

int main(void) {
    enable_hfxo();
    if(!hfxo_enabled()){
        while(1) {}
    }
    usb_init();

    unsigned long timer_delay = timer_alloc();
    init_delay(timer_delay);

    if(MODE == 0){
        advertiser_run();
    } else{
        sniffer_run();
    }
}