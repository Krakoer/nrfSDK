#include "app.h"
#include "timer.h"
#include "clock.h"
#include "usb.h"
#include "delay.h"
#include "config.h"
#include "led.h"
#include "nvic.h"

void HardFault_Handler(void){
    while(1){
        led_on(LED2_RED);
        delay(500);
        led_off(LED2_RED);
        delay(500);
    }
}
void MemManage_Handler(void){
    while(1){
        led_on(LED2_GREEN);
        delay(500);
        led_off(LED2_GREEN);
        delay(500);
    }
}
void BusFault_Handler(void){
        while(1){
        led_on(LED2_BLUE);
        delay(500);
        led_off(LED2_BLUE);
        delay(500);
    }
}
void UsageFault_Handler(void){
        while(1){
        led_on(LED1);
        delay(500);
        led_off(LED1);
        delay(500);
    }
}

int main(void) {
    enable_hfxo();
    if(!hfxo_enabled()){
        while(1) {}
    }
    usb_init();

    unsigned long timer_delay = timer_alloc();
    init_delay(timer_delay);
    led_init(LED1);
    led_init(LED2_BLUE);
    led_init(LED2_GREEN);
    led_init(LED2_RED);
    led_off(LED1);
    led_off(LED2_BLUE);
    led_off(LED2_GREEN);
    led_off(LED2_RED);

    SHCSR = 1UL << 16 | 1UL << 17 | 1UL << 18;

    if(MODE == 0){
        advertiser_run();
    } else{
        sniffer_run();
    }
}