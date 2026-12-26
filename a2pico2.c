/*

MIT License

Copyright (c) 2026 Oliver Schmidt (https://a2retro.de/)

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

#include <pico/multicore.h>
#include <hardware/adc.h>
#include <hardware/clocks.h>
#include <hardware/flash.h>
#include <hardware/structs/busctrl.h>
#include <hardware/structs/powman.h>
#include <hardware/structs/sysinfo.h>
#include <hardware/structs/watchdog.h>

#include "a2pico2.pio.h"

#include "a2pico.h"

#define A2_RADIO_SCRATCH 7          // POWMAN SCRATCH7: the W check's power-on answer
#define A2_RADIO_TAG     0xA200u

// PIO1
#define SM_DEVSEL 0
#define SM_IOSEL  1
#define SM_IOSTRB 2

static struct {
    uint          offset;
    pio_sm_config config;
} a2_sm[3];

static bool a2_lite;
static bool a2_radio;
static bool a2_eth;

static void(*a2_resethandler)(bool);
static void(*a2_core1handler)(void);

static void __time_critical_func(a2_reset)(uint gpio, uint32_t events) {
    if (events & GPIO_IRQ_EDGE_FALL) {
        pio_set_sm_mask_enabled(pio0, 0b0111, false);
        // make sure to get off the bus no matter what
        pio_sm_set_pindirs_with_mask(pio0, 0, 0, 0b11111111 << GPIO_DATA);

        void(*handler)(bool) = a2_resethandler;
        if (handler) {
            handler(true);
        }
    }
    else  // do not come out of reset on spikes
    if (events & GPIO_IRQ_EDGE_RISE) {
        for (uint sm = 0; sm < 3; sm++) {
            pio_sm_init(pio0, sm, a2_sm[sm].offset, &a2_sm[sm].config);
        }
        pio_set_sm_mask_enabled(pio0, 0b0111, true);

        void(*handler)(bool) = a2_resethandler;
        if (handler) {
            handler(false);
        }
    }
}

static void a2_core1(void) {
    if (a2_lite && !a2_radio) {
        a2_reset(0, GPIO_IRQ_EDGE_RISE);
    } else {
        gpio_set_irq_enabled_with_callback(GPIO_RESET, GPIO_IRQ_EDGE_FALL
                                                     | GPIO_IRQ_EDGE_RISE, true, a2_reset);
        if (gpio_get(GPIO_RESET)) {
            a2_reset(GPIO_RESET, GPIO_IRQ_EDGE_RISE);
        }
    }
    a2_core1handler();
}

static uint8_t __no_inline_not_in_flash_func(flash_capacity)(void) {
    uint8_t txbuf[4] = {0x9F};  // JEDEC Read ID Command
    uint8_t rxbuf[4] = {};

    uint32_t save = save_and_disable_interrupts();
    flash_do_cmd(txbuf, rxbuf, sizeof(txbuf)); 
    restore_interrupts(save);

    return rxbuf[3];
}

// How much higher GPIO29 reads with GPIO25 high than low: about 900 on a W, 0 without the radio. Single
// readings on a W vary by 500, so average many; high and low take turns, beginning and ending with low, so
// that a supply still rising at power-on doesn't look like a step.
static int radio_step(void) {
    int sum[2] = {};
    gpio_init(25);
    gpio_set_dir(25, GPIO_OUT);
    for (int i = 0; i < 9; i++) {
        gpio_put(25, i & 1);
        busy_wait_us(500);
        for (int n = 0; n < 16; n++) {
            sum[i & 1] += adc_read();
        }
    }
    gpio_put(25, false);
    gpio_deinit(25);
    return sum[1] / (4 * 16) - sum[0] / (5 * 16);
}

void a2pico_init(void (*core1handler)(void)) {
    set_sys_clock_khz(200000, false);
    adc_init();

    a2_lite = sysinfo_hw->package_sel & 0b1;  // QFN-60
    if (a2_lite) {
        if (flash_capacity() == 0x16) {  // JEDEC Capacity ID == 4 MB
            // 'Connecting to the Internet with Raspberry Pi Pico W-series.'
            //     section 'Which hardware am I running on?'
            //
            // adc_gpio_init(29); isn't allowed if PICO_RP2350A equals 0
            gpio_set_function(29, GPIO_FUNC_NULL);
            gpio_disable_pulls(29);
            gpio_set_input_enabled(29, false);

            adc_select_input(3);

            // On a W, GPIO29 only reads VSYS/3 while GPIO25 (the radio's SPI CS) is high. With GPIO25
            // low it reads about 0 right after a power-on, but 2000-3000 once the board has been
            // running, so after a warm restart (watchdog, or BOOTSEL by 1200 baud) a W looked like a
            // board without the radio, and got the wrong PIO programs: the first read the card
            // served then kept D0-D7 driven and stopped the Apple II.
            //
            // So the check is made at power-on and its answer is kept in a POWMAN scratch register,
            // which survives every reset except power-on and brown-out. "About 0" lasts only a few
            // milliseconds: firmware that starts later (the boot ROM checking a partition table) read
            // about 2000 at power-on too. So either sign of a W counts.
            uint32_t saved = powman_hw->scratch[A2_RADIO_SCRATCH] & 0xFFFFu;
            if ((saved & 0xFF00u) == A2_RADIO_TAG) {
                a2_radio = saved & 1u;
            } else {
                // about 0 on a W straight after a power-on; later, or warm with nothing saved: see
                // whether GPIO25 switches VSYS/3 onto GPIO29
                a2_radio = adc_read() < 500 || radio_step() > 300;
                powman_hw->scratch[A2_RADIO_SCRATCH] = POWMAN_PASSWORD_BITS | A2_RADIO_TAG | (a2_radio ? 1u : 0u);
            }
        } else {
            a2_radio = false;
        }
        a2_eth = false;
    } else {
        gpio_init(41);
        a2_radio = gpio_get(41);
        a2_eth = gpio_get(41);
    }

    for (uint gpio = GPIO_ADDR; gpio < GPIO_ADDR + SIZE_ADDR; gpio++) {
        pio_gpio_init(pio0, gpio);
        gpio_disable_pulls(gpio);
        gpio_set_input_hysteresis_enabled(gpio, false);
        gpio_set_drive_strength(gpio, GPIO_DRIVE_STRENGTH_12MA);
    }
    
    pio_gpio_init(pio0, GPIO_PHI0);
    gpio_disable_pulls(GPIO_PHI0);

    gpio_init(GPIO_IRQ);
    gpio_disable_pulls(GPIO_IRQ);
    gpio_set_drive_strength(GPIO_IRQ, GPIO_DRIVE_STRENGTH_12MA);
    gpio_put(GPIO_IRQ, false);  // active low

    pio_claim_sm_mask(pio0, 0b1111);  // incl. sync

    if (a2_lite && !a2_radio) {
        a2_sm[SM_ADDR].offset = pio_add_program(pio0, &addr_indirect_program);
        a2_sm[SM_ADDR].config = addr_indirect_program_get_default_config(a2_sm[SM_ADDR].offset);
    } else {
        a2_sm[SM_ADDR].offset = pio_add_program(pio0, &addr_program);
        a2_sm[SM_ADDR].config = addr_program_get_default_config(a2_sm[SM_ADDR].offset);
    }
    addr_program_set_config(&a2_sm[SM_ADDR].config);

    if (a2_lite && !a2_radio) {
        a2_sm[SM_READ].offset = pio_add_program(pio0, &read_indirect_program);
        a2_sm[SM_READ].config = read_indirect_program_get_default_config(a2_sm[SM_READ].offset);
    } else {
        a2_sm[SM_READ].offset = pio_add_program(pio0, &read_program);
        a2_sm[SM_READ].config = read_program_get_default_config(a2_sm[SM_READ].offset);
    }
    read_program_set_config(&a2_sm[SM_READ].config);

    a2_sm[SM_WRITE].offset = pio_add_program(pio0, &write_program);
    a2_sm[SM_WRITE].config = write_program_get_default_config(a2_sm[SM_WRITE].offset);
    write_program_set_config(&a2_sm[SM_WRITE].config);

    if (a2_lite && !a2_radio) {
        for (uint gpio = GPIO_DEVSEL; gpio < GPIO_DEVSEL + SIZE_ENBL; gpio++) {
            pio_gpio_init(pio1, gpio);
            gpio_disable_pulls(gpio);
        }

        pio_claim_sm_mask(pio1, 0b0111);

        uint          offset;
        pio_sm_config config;

        offset = pio_add_program(pio1, &devsel_program);
        config = devsel_program_get_default_config(offset);
        pio_sm_init(pio1, SM_DEVSEL, offset, &config);

        offset = pio_add_program(pio1, &iosel_program);
        config = iosel_program_get_default_config(offset);
        pio_sm_init(pio1, SM_IOSEL, offset, &config);

        offset = pio_add_program(pio1, &iostrb_program);
        config = iostrb_program_get_default_config(offset);
        pio_sm_init(pio1, SM_IOSTRB, offset, &config);

        pio_set_sm_mask_enabled(pio1, 0b0111, true);
    } else {
        pio_gpio_init(pio0, GPIO_ENBL);
        gpio_disable_pulls(GPIO_ENBL);

        gpio_init(GPIO_RESET);
        gpio_disable_pulls(GPIO_RESET);
    }

    a2_core1handler = core1handler;
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_PROC1_BITS;
    multicore_launch_core1(a2_core1);
}

bool a2pico_sd(void) {
    return !a2_lite;
}

bool a2pico_radio(void) {
    return a2_radio;
}

bool a2pico_eth(void) {
    return a2_eth;
}

int a2pico_led(void) {
    if (a2_lite) {
        if (a2_radio) {
            return -1;
        }
        return 25;
    }
    return 28;
}

int a2pico_tx(void) {
    if (a2_lite) {
        if (a2_radio) {
            return 28;
        }
        return -1;
    }
    return 32;
}

int a2pico_rx(void) {
    if (a2_lite) {
        return -1;
    }
    return 33;
}

void a2pico_resethandler(void(*handler)(bool)) {
    a2_resethandler = handler;
}
