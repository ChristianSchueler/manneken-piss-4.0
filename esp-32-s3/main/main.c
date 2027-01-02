// (c) 2025-2027, Christian Schüler, hello@christianschueler.at

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <driver/gpio.h>
#include "driver/uart.h"
#include "peristaltic-pump.h"
#include "coin-acceptor.h"
#include "load-cell.h"
#include "storage.h"
#include "settings-portal.h"
#include "log-buffer.h"
#include <esp_timer.h>

#define VERSION 1.1
//#define DEBUG_PRINTF 1

enum State {
  INSERT_COIN,          // donate coins
  DISPENSING,           // dispense drink
  TAKE_CUP              // waiting to take cup
};

#define MAIN_LOOP_DELAY_MS 100                // how much we intentionally slow down the main loop -> 100 ms by default
#define DEFAULT_COCKTAIL_SIZE_ML 100          // default drink size is 10 ml
#define DEFAULT_COCKTAIL_DONATION_CENTS 200   // donate eur 2 for drink
#define DEFAULT_CUP_WEIGHT_MIN_GRAMS 3        // default minimum empty cup weight, used to identify placement of a cup
#define CUP_WEIGHT_MAX_GRAMS 1000             // maximum empty cup weight -> 1000 g: be sure to accept EVERY cup
#define DEFAULT_DISPENSING_TIMEOUT_MS 1000*90 // by default after 90s of dispensing time out we stop; most probably empty supply
#define MIN_FILL_DURATION_MS 1000             // how long we fill the cup at least, even if someone removed the cup (necessary to ignore load scale measures bouncing)
#define MIN_DISPENSING_DELAY_MS 1000*2        // start 2 s after (!) placing the cup to make sure shaky hands do get splashed (trust me with this one)

enum State state = INSERT_COIN;               // simple state based application with 3 states

float initial_weight_grams;                   // remember weight when starting to fill the cup. most probably very small
int targetDrinkSize_ml;                       // how large in ml (g) a cocktail will be
int targetDonation_cents;                     // how much coins have to be inserted to get a drink (in cents, i.e. 200 = 2 EUR)
float minCupWeight_grams;                     // from which weight on we assume a cup has been placed
int dispensingTimeout_ms;                     // when to stop dispensing if the cup does not get full

int drinks_since_start = 0;                   // how many drinks have been fully dispensed since start

// computation of data types for times: microsecs: 86.400.000.000 per 24 hours
// long int: max.: 2.147.483.647 -> overflow after about 1h 40s! 
// -> we need 64 bit, i.e. int64_t

uint64_t dispensing_started_time_ms;          // when we started to dispense; used for timeout
int64_t cup_placed_time_ms = -1;              // when we placed the cup; used to wait a bit until the hands are away

void app_main(void)
{
    vTaskDelay(1000 / portTICK_PERIOD_MS);    // wait a second until debug monitor is ready

    printf("Pissed Off - Mechatronic Interactive Cocktail Machine, (c) 2025-2027 Christian Schüler, hello@christianschueler.at\n");
    printf("Version: %1.1f\n", VERSION);

    printf("application: starting initialization...\n");
    peristaltic_pump_init();    // first, such that even if everythink else fails, the pump gets stopped
    log_buffer_init();          // from here on, the settings portal shows all output
    coin_acceptor_init();
    load_cell_init();
    storage_init();

    targetDrinkSize_ml = DEFAULT_COCKTAIL_SIZE_ML;
    printf("pissed off: drink size selected: %d ml\n", targetDrinkSize_ml);
    targetDonation_cents = DEFAULT_COCKTAIL_DONATION_CENTS;
    printf("pissed off: donation size selected: %d,%02d EUR\n", targetDonation_cents / 100, targetDonation_cents % 100);
    minCupWeight_grams = DEFAULT_CUP_WEIGHT_MIN_GRAMS;
    dispensingTimeout_ms = DEFAULT_DISPENSING_TIMEOUT_MS;
    settings_portal_init(&targetDrinkSize_ml, &targetDonation_cents, &minCupWeight_grams, &dispensingTimeout_ms);    // overwrites the defaults above with saved settings

    printf("application: initialized.\n");

    printf("starting main loop, tick duration: %d ms.\n", MAIN_LOOP_DELAY_MS);
    printf("pissed off: insert coin\n");

    int last_total_cents = 0;    // used to detect new coins

    while (1) {
        peristaltic_pump_loop();
        coin_acceptor_loop();
        load_cell_loop();

        // keep track of donation and weight
        float weight = load_cell_get_last_load_grams();
        int coins = coin_acceptor_get_amount_cents();

        // new coins inserted? (uses the total since start, because it never gets reset)
        int total_cents = coin_acceptor_get_amount_since_start_cents();
        if (total_cents != last_total_cents) printf("pissed off: donated %d,%02d of %d,%02d EUR\n", coins / 100, coins % 100, targetDonation_cents / 100, targetDonation_cents % 100);
        last_total_cents = total_cents;

        #ifdef DEBUG_PRINTF
        printf("DEBUG - state: %d\n", state);
        #endif

        switch (state) {
          // -------------------------------------------------------------------------------------------------------------------------------------------
          case INSERT_COIN:
            int cup_placed = (weight >= minCupWeight_grams && weight <= CUP_WEIGHT_MAX_GRAMS);    // true when cup is present

            // remember when we placed the cup (or -1 when no cup present)
            if (cup_placed) {   // if cup has been placed just now
              if (cup_placed_time_ms < 0) {
                cup_placed_time_ms = esp_timer_get_time()/1000;
                printf("pissed off: empty cup has been placed\n");
                printf("pissed off: empty cup weight: %1.1f g\n", weight);
              }
            }
            else {     // if cup has been lifted just now
              if (cup_placed_time_ms > 0) {
                cup_placed_time_ms = -1;
                printf("pissed off: empty cup has been taken\n");
              }
            }

            // compute how long the cup has been present (or -1 when not present)
            long int duration_cup_present_ms;
            if (cup_placed && cup_placed_time_ms >= 0) {
              duration_cup_present_ms = (esp_timer_get_time() - cup_placed_time_ms*1000)/1000;
              #ifdef DEBUG_PRINTF
              printf("pissed off: cup present duration: %ld ms\n", duration_cup_present_ms);
              #endif
            }
            else duration_cup_present_ms = -1;

            // coins donated, cup present for long enough? -> go!
            if (coins >= targetDonation_cents &&
                cup_placed &&
                duration_cup_present_ms >= MIN_DISPENSING_DELAY_MS) {   // if enough donation and cup is present and at least some time has passed since placing the cup
                  printf("pissed off: coins donated: %d cents\n", coins);
                  initial_weight_grams = weight;
                  printf("pissed off: empty cup final weight: %1.1f g\n", initial_weight_grams);
                  printf("pissed off: dispensing: %d ml\n", targetDrinkSize_ml);
                  dispensing_started_time_ms = esp_timer_get_time()/1000;
                  set_peristaltic_pump_on();

                  printf("pissed off: coins donated and cup placed -> dispensing\n");
                  
                  state = DISPENSING;
                }
            break;

          // -------------------------------------------------------------------------------------------------------------------------------------------
          case DISPENSING:
            int drink_dispensed_ml = weight - initial_weight_grams;    // assuming ml == grams
            uint64_t duration_ms = (esp_timer_get_time() - dispensing_started_time_ms*1000)/1000;
            int tookCup = (weight < minCupWeight_grams && duration_ms >= MIN_FILL_DURATION_MS);

            #ifdef DEBUG_PRINTF
            printf("DEBUG - drink_dispensed_ml: %d\n", drink_dispensed_ml);
            printf("DEBUG - duration_ms: %lld\n", duration_ms);
            #endif

            // if we either have reached drink size or timeout -> stop
            if (drink_dispensed_ml >= targetDrinkSize_ml || duration_ms > dispensingTimeout_ms) {    // cup is filled or timeout (e.g. ran out of booze)
              if (duration_ms > dispensingTimeout_ms) printf("pissed off: ERROR ran out of supply\n");
              else {
                printf("pissed off: cup filled -> take cup\n");
                drinks_since_start++;
              }
              set_peristaltic_pump_off();
              state = TAKE_CUP;
            }
            else if (tookCup) {   // someone removed the cup mid-dispensing ot it "fell" down -> stop!
              printf("pissed off: ERROR cup removed -> insert coin\n");
              set_peristaltic_pump_off();
              coin_acceptor_reset_amount();   // clear already donated money. reason: prevents immediate dispensind when a new cup is being placed, i.e. more foreseeable
              cup_placed_time_ms = -1;
              state = INSERT_COIN;
            }
            break;

          // -------------------------------------------------------------------------------------------------------------------------------------------
          case TAKE_CUP:
            if (weight < minCupWeight_grams) {
              printf("pissed off: cup taken -> insert coin\n");
              coin_acceptor_reset_amount();
              cup_placed_time_ms = -1;
              load_cell_tare();                       // reset load cell every time to account for drift
              state = INSERT_COIN;
            }
            break;
        }

        storage_save(drinks_since_start, coin_acceptor_get_amount_since_start_cents());    // only writes on change

        vTaskDelay(MAIN_LOOP_DELAY_MS / portTICK_PERIOD_MS);
    }
}
