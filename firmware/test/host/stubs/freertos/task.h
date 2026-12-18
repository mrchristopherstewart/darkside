// Host stub (test_store.c): tasks.
#pragma once
#include <stdint.h>
#include "freertos/FreeRTOS.h"
typedef void (*TaskFunction_t)(void *);
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int prio, void *handle);
void vTaskDelay(TickType_t ticks);
