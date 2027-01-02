// (c) 2027, Christian Schüler, hello@christianschueler.at

#ifndef SETTINGS_PORTAL_H
#define SETTINGS_PORTAL_H

// loads saved settings into the given variables (unchanged if nothing has been saved yet) and starts the
// captive portal. the portal runs in its own tasks and updates the variables whenever settings are saved.
void settings_portal_init(int *drink_size_ml, int *donation_cents, float *min_cup_weight_grams, int *timeout_ms);

#endif
