// Host stub (test_store.c): mutexes; test_store.c decides whether a take succeeds and records the wait.
#pragma once
#include "freertos/FreeRTOS.h"
typedef struct { int taken; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf);
SemaphoreHandle_t xSemaphoreCreateMutex(void);   // test_phase5_4.c (touch.c's; touch_init is never called there)
BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t h);
