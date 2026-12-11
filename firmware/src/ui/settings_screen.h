#pragma once

#include "lvgl.h"

void settings_screen_create(lv_obj_t *parent);
void settings_screen_on_show(void);

// Shown at the bottom of the page, e.g. the firmware version.
void settings_screen_set_about(const char *text);

// Paired → Forget iPhone. Unpaired → Pair phone (Waiting… while advertising).
void settings_screen_set_phone_paired(bool paired);
// After a failed or canceled pair, back to Pair phone.
void settings_screen_phone_pair_ended(void);

// Called when the user confirms Forget iPhone.
void settings_screen_on_forget(void (*cb)(void));
// Called when the user taps Pair phone (or taps again to cancel Waiting…).
void settings_screen_on_pair(void (*cb)(void));
void settings_screen_on_cancel_pair(void (*cb)(void));
// Called when the user confirms Factory reset.
void settings_screen_on_factory_reset(void (*cb)(void));
