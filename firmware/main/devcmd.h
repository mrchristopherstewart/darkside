// Dev-only serial command channel on the USB-Serial-JTAG console (CONFIG_LIFEPUCK_DEV_BUILD).
// Every symbol is prefixed devcmd_, so flash.ps1 can refuse a release image that contains one.
#pragma once
#include "sdkconfig.h"

#if CONFIG_LIFEPUCK_DEV_BUILD
void devcmd_start(void);
#endif
