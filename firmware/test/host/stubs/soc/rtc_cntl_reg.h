// Host stub (test_power.c): register access goes to test_power.c's register model (batch 5.5a: the dl, dlwdt and arm
// paths are run, and their register writes logged). The addresses and fields are the ESP-IDF 5.4.4 esp32c3 values
// (soc/esp32c3/register/soc/rtc_cntl_reg.h, reg_base.h); tools\test_phase5_5a.ps1 compares each one with the IDF header.
#pragma once
#include <stdint.h>
uint32_t host_reg_read(uint32_t addr);
void host_reg_write(uint32_t addr, uint32_t val);
void host_reg_set_bit(uint32_t addr, uint32_t bits);
#define BIT(n) (1u << (n))
#define REG_READ(a) host_reg_read((uint32_t)(a))
#define REG_WRITE(a, v) host_reg_write((uint32_t)(a), (uint32_t)(v))
#define REG_SET_BIT(a, b) host_reg_set_bit((uint32_t)(a), (uint32_t)(b))
#define RTC_CNTL_DIG_PAD_HOLD_REG 0x600080D4u
#define RTC_CNTL_OPTION1_REG 0x600080F4u
#define RTC_CNTL_FORCE_DOWNLOAD_BOOT BIT(0)
#define RTC_CNTL_OPTIONS0_REG 0x60008000u
#define RTC_CNTL_SW_PROCPU_RST BIT(5)
#define RTC_CNTL_WDTWPROTECT_REG 0x600080A8u
#define RTC_CNTL_WDTCONFIG0_REG 0x60008090u
#define RTC_CNTL_WDTCONFIG1_REG 0x60008094u
#define RTC_CNTL_WDTFEED_REG 0x600080A4u
#define RTC_CNTL_WDT_FEED BIT(31)
#define RTC_CNTL_WDT_EN BIT(31)
#define RTC_CNTL_WDT_STG0_S 28
#define RTC_CNTL_WDT_CPU_RESET_LENGTH_S 16
#define RTC_CNTL_WDT_SYS_RESET_LENGTH_S 13
#define RTC_WDT_STG_SEL_RESET_CPU 2
#define RTC_WDT_STG_SEL_RESET_SYSTEM 3
#define RTC_CNTL_SWD_WPROTECT_REG 0x600080B0u
#define RTC_CNTL_SWD_CONF_REG 0x600080ACu
#define RTC_CNTL_SWD_AUTO_FEED_EN BIT(31)
