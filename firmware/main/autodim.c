#include "autodim.h"

bool autodim_should_dim(bool enabled, int64_t idle_ms, uint32_t timeout_ms, uint32_t block_mask)
{
    return enabled && block_mask == 0 && idle_ms >= (int64_t)timeout_ms;
}

void autodim_apply_override(int override_s, bool *enabled, uint32_t *timeout_ms)
{
    if (override_s == AUTODIM_OVERRIDE_OFF) {
        *enabled = false;
    } else if (override_s > 0) {
        *timeout_ms = (uint32_t)override_s * 1000u;
    }
}

autodim_action_t autodim_step(bool *fired, bool want_dim, bool dimmed)
{
    if (!want_dim) {
        *fired = false;
        return dimmed ? AUTODIM_UNDIM : AUTODIM_NONE;
    }
    if (*fired) {
        return AUTODIM_NONE;
    }
    *fired = true;
    return dimmed ? AUTODIM_NONE : AUTODIM_DIM;
}
