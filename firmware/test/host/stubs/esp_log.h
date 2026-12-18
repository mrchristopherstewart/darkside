// Host stub (test_store.c, test_power.c): ESP-IDF logging is silenced. The arguments are still compiled (in dead
// code), so a value used only in a log line is not an unused variable, and the formats are still checked.
#pragma once
#include <stdio.h>
#define ESP_LOGI(tag, ...) do { (void)(tag); if (0) { printf(__VA_ARGS__); } } while (0)
#define ESP_LOGW(tag, ...) do { (void)(tag); if (0) { printf(__VA_ARGS__); } } while (0)
#define ESP_LOGE(tag, ...) do { (void)(tag); if (0) { printf(__VA_ARGS__); } } while (0)
#define ESP_LOG_NONE 0
#define esp_log_level_set(tag, level) ((void)(tag), (void)(level))
