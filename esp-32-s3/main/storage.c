// (c) 2025-2027, Christian Schüler, hello@christianschueler.at

// persistent statistics in non-volatile storage (NVS)
// - one uint32 per application start, key = number of start ("1", "2", ...)
// - upper 12 bits: number of drinks (max. 4095), lower 20 bits: donations in cents (max. 10485,75 EUR)
// - when one of these limits is exceeded, counting continues in a new entry, as if there had been a new start
// - starts without any donation or drink do not create an entry
// - on any error the application continues without statistics; nothing gets erased automatically

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "storage.h"

#define STORAGE_PRINT_LAST_N 10         // how many of the latest starts to print on startup; -1 = all, 0 = none
#define STORAGE_NAMESPACE "stats"
#define CENTS_BITS 20
#define CENTS_MASK ((1UL << CENTS_BITS) - 1)
#define DRINKS_MAX 4095                 // 12 bits
#define CENTS_MAX ((int)CENTS_MASK)     // 20 bits

static bool storage_initialized = false;    // true when ready to be used
static nvs_handle_t storage_handle;
static uint32_t storage_start_number = 1;   // number of the current start
static uint32_t storage_last_value = 0;     // last saved value, used to only write changes
static int storage_base_drinks = 0;         // drinks already stored in previous, full entries of this start
static int storage_base_cents = 0;          // same for donations

static esp_err_t storage_read(uint32_t start_number, uint32_t *value) {
    char key[NVS_KEY_NAME_MAX_SIZE];
    snprintf(key, sizeof(key), "%" PRIu32, start_number);
    return nvs_get_u32(storage_handle, key, value);
}

static void storage_print() {
    uint32_t count = storage_start_number - 1;      // number of stored starts
    uint32_t total_drinks = 0;
    uint32_t total_cents = 0;

    for (uint32_t i = 1; i <= count; i++) {
        uint32_t value;
        if (storage_read(i, &value) != ESP_OK) continue;

        uint32_t drinks = value >> CENTS_BITS;
        uint32_t cents = value & CENTS_MASK;
        total_drinks += drinks;
        total_cents += cents;

        if (STORAGE_PRINT_LAST_N < 0 || count - i < (uint32_t)STORAGE_PRINT_LAST_N) {
            printf("storage: start #%" PRIu32 ": %" PRIu32 " drinks, %" PRIu32 ",%02" PRIu32 " EUR\n", i, drinks, cents / 100, cents % 100);
        }
    }

    printf("storage: total (%" PRIu32 " starts): %" PRIu32 " drinks, %" PRIu32 ",%02" PRIu32 " EUR\n", count, total_drinks, total_cents / 100, total_cents % 100);
}

void storage_init() {
    printf("storage: initializing...\n");

    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) err = nvs_open(STORAGE_NAMESPACE, NVS_READWRITE, &storage_handle);

    // the first key not found is the number of the current start
    if (err == ESP_OK) {
        uint32_t value;
        while ((err = storage_read(storage_start_number, &value)) == ESP_OK) storage_start_number++;
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }

    if (err != ESP_OK) {
        printf("storage: ERROR initializing, continuing without statistics: %s\n", esp_err_to_name(err));
        return;
    }

    storage_print();
    storage_initialized = true;
    printf("storage: initialized.\n");
}

// save totals of the current start; only writes when something has changed
void storage_save(int drinks, int cents) {
    // entry full -> continue with a new one, containing only what has been added since the last save
    if (storage_initialized && (drinks - storage_base_drinks > DRINKS_MAX || cents - storage_base_cents > CENTS_MAX)) {
        storage_base_drinks += storage_last_value >> CENTS_BITS;
        storage_base_cents += storage_last_value & CENTS_MASK;
        storage_last_value = 0;
        storage_start_number++;
        printf("storage: entry full, continuing with start #%" PRIu32 "\n", storage_start_number);
    }

    uint32_t value = ((uint32_t)(drinks - storage_base_drinks) << CENTS_BITS) | (uint32_t)(cents - storage_base_cents);
    if (!storage_initialized || value == storage_last_value) return;
    storage_last_value = value;     // also when saving fails: retry with next change, not in every loop

    char key[NVS_KEY_NAME_MAX_SIZE];
    snprintf(key, sizeof(key), "%" PRIu32, storage_start_number);
    esp_err_t err = nvs_set_u32(storage_handle, key, value);
    if (err == ESP_OK) err = nvs_commit(storage_handle);
    if (err != ESP_OK) printf("storage: ERROR saving: %s\n", esp_err_to_name(err));
}
