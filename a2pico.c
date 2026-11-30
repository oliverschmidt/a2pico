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

#include <string.h>
#include <stdlib.h>
#include <hardware/sync.h>
#include <hardware/flash.h>

#if PICO_RP2350
#include "a2pico2.pio.h"
#else
#include "a2pico1.pio.h"
#endif

#include "a2pico.h"

#if PICO_RP2350
#define FLASH_ADDRESS (XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE)
#else
#define FLASH_ADDRESS (XIP_BASE)
#endif

#if PICO_RP2350_A2_SUPPORTED
#define FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE - FLASH_SECTOR_SIZE)
#else
#define FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#endif

#define MAGIC 0x5069636F  // "Pico"

struct flash {
    uint32_t size;
    uint32_t magic;
    char wifi_ssid  [32 + 1];
    char wifi_passwd[63 + 1];
};

static_assert(sizeof(struct flash) <= FLASH_PAGE_SIZE, "struct flash too big");

static void(*a2_synchandler)(void);

static void a2_sync(void) {
    a2_synchandler();
    pio_interrupt_clear(pio0, 0);
}

void a2pico_synchandler(void(*handler)(void), uint32_t counter) {
    static int           offset = -1;
    static pio_sm_config config;

    if (offset < 0) {
        offset = pio_add_program(pio0, &sync_program);
        config = sync_program_get_default_config(offset);
        pio_set_irq0_source_enabled(pio0, pis_interrupt0, true);
        irq_set_exclusive_handler(PIO0_IRQ_0, a2_sync);
    }

    pio_sm_set_enabled(pio0, SM_SYNC, false);
    irq_set_enabled(PIO0_IRQ_0, false);
    pio_interrupt_clear(pio0, 0);

    if (counter) {
        pio_sm_init(pio0, SM_SYNC, offset, &config);
        pio_sm_put(pio0, SM_SYNC, counter - 1);

        if (handler != NULL) { 
            a2_synchandler = handler;
            irq_set_enabled(PIO0_IRQ_0, true);
        }
        
        pio_sm_set_enabled(pio0, SM_SYNC, true);
    }
}

bool __no_inline_not_in_flash_func(a2pico_save_wifi_credentials)(const char *ssid,
                                                                 const char *passwd) {
    struct flash *flash_data = malloc(FLASH_PAGE_SIZE);
    if (flash_data == NULL) {
        return false;
    }

    flash_data->size  = sizeof(*flash_data);
    flash_data->magic = MAGIC;
    strcpy(flash_data->wifi_ssid,   ssid);
    strcpy(flash_data->wifi_passwd, passwd);

    uint32_t save = save_and_disable_interrupts();
    flash_range_erase(FLASH_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(FLASH_OFFSET, (void*)flash_data, FLASH_PAGE_SIZE);
    restore_interrupts(save);

    free(flash_data);
    return true;
}

bool a2pico_load_wifi_credentials(const char **ssid, const char **passwd) {
    const struct flash *flash_data = (struct flash *)(FLASH_ADDRESS + FLASH_OFFSET);

    if (flash_data->size  != sizeof(*flash_data) ||
        flash_data->magic != MAGIC) {
        *ssid   = NULL;
        *passwd = NULL;
        return false;
    }

    *ssid   = flash_data->wifi_ssid;
    *passwd = flash_data->wifi_passwd;
    return true;
}

void __no_inline_not_in_flash_func(a2pico_delete_wifi_credentials)(void) {
    uint32_t save = save_and_disable_interrupts();
    flash_range_erase(FLASH_OFFSET, FLASH_SECTOR_SIZE);
    restore_interrupts(save);
}

uint32_t a2pico_flashsize(void) {
    return FLASH_OFFSET;
}
