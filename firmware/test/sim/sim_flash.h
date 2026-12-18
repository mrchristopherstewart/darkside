// The simulator's RAM `images` partition (sim_flash.c).
#pragma once
#include <stddef.h>
#include <stdint.h>
extern long sim_flash_erases, sim_flash_writes, sim_flash_out_of_range;
int sim_flash_put_slot(int slot, const uint8_t *body, size_t len);   // a 115,264 B upload body into slot 0..17
int sim_flash_load_dir(const char *dir);                            // slotNN.bin files; returns how many loaded
uint8_t *sim_flash_raw(void);
