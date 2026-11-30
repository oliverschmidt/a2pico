/*

MIT License

Copyright (c) 2022 Oliver Schmidt (https://a2retro.de/)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

*/

#ifndef _A2PICO_H
#define _A2PICO_H

#include <hardware/pio.h>

#define A2_PIO      pio0

#define SM_ADDR     0
#define SM_READ     1
#define SM_WRITE    2
#define SM_SYNC     3

#if PICO_RP2350

#define RW_BIT      0x100000
#define GPIO_IRQ    0

#else

#define RW_BIT      0x1000
#define GPIO_IRQ    18

#endif

void a2pico_init(void (*core1handler)(void));

static __always_inline uint32_t a2pico_getaddr(void) {
    while (A2_PIO->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_ADDR))) {
        tight_loop_contents();
    }
    return A2_PIO->rxf[SM_ADDR];
}

static __always_inline uint32_t a2pico_getdata(void) {
    uint retry = 100;
    while (A2_PIO->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_WRITE)) && --retry) {
        tight_loop_contents();
    }
    return A2_PIO->rxf[SM_WRITE];
}

static __always_inline void a2pico_putdata(uint32_t data) {
    A2_PIO->txf[SM_READ] = data;
}

static __always_inline void a2pico_irq(bool assert) {
    gpio_set_dir(GPIO_IRQ, assert ? GPIO_OUT : GPIO_IN);
}

bool a2pico_sd(void);

bool a2pico_radio(void);

bool a2pico_eth(void);

int a2pico_led(void);

int a2pico_tx(void);

int a2pico_rx(void);

void a2pico_resethandler(void(*handler)(bool asserted));

void a2pico_synchandler(void(*handler)(void), uint32_t counter);

bool a2pico_save_wifi_credentials(const char *ssid, const char *passwd);

bool a2pico_load_wifi_credentials(const char **ssid, const char **passwd);

void a2pico_delete_wifi_credentials(void);

uint32_t a2pico_flashsize(void);

#endif
