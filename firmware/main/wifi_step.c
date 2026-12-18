// The CHANNEL step (wifi_step.h).
#include "wifi_step.h"

#include <stddef.h>
#include "wifi_chan.h"

static volatile bool s_pending;   // set by wifi_task, read by the server's task (images_write_begin)

wifi_step_result_t wifi_step_run(const wifi_step_ops_t *ops, int new_channel)
{
    if (ops->stop(ops->ctx) != 0) {
        return WIFI_STEP_FAIL_STOP;
    }
    if (ops->set_config(ops->ctx, new_channel) != 0) {
        return WIFI_STEP_FAIL_SET_CONFIG;
    }
    if (ops->start(ops->ctx) != 0) {
        return WIFI_STEP_FAIL_START;
    }
    return WIFI_STEP_OK;
}

const char *wifi_step_fail_msg(wifi_step_result_t r)
{
    return r == WIFI_STEP_OK ? NULL : "channel change failed";
}

bool wifi_step_begin(bool (*upload_active)(void), bool (*write_open)(void), int list_len)
{
    s_pending = true;   // first: from here on no write can start (images_write_begin)
    if (!wifi_chan_step_allowed(upload_active(), write_open(), list_len)) {
        s_pending = false;
        return false;
    }
    return true;
}

void wifi_step_end(void)
{
    s_pending = false;
}

void wifi_step_session_start(void)
{
    s_pending = false;
}

bool wifi_step_pending(void)
{
    return s_pending;
}
