#include "bl_ctl.h"

#include "bl_gamma.h"

static int duty_of(int pct)
{
    return pct > 0 ? (int)bl_gamma_duty(pct) : 0;
}

void bl_ctl_init(bl_ctl_t *b)
{
    b->state = BL_CTL_AWAKE;
    b->pct = 0;
    b->step = 0;
}

int bl_ctl_dim_pct(int pct)
{
    int d = (2 * pct + 5) / 10;   // round(0.2 x pct): 2 x pct is even, so it never lands on .5
    return d < BL_GAMMA_MIN_PCT ? BL_GAMMA_MIN_PCT : d;
}

int bl_ctl_set_brightness(bl_ctl_t *b, int pct)
{
    b->pct = pct;
    if (b->state == BL_CTL_ASLEEP) {
        return BL_CTL_NO_WRITE;
    }
    b->state = BL_CTL_AWAKE;
    return duty_of(pct);
}

int bl_ctl_dim(bl_ctl_t *b)
{
    if (b->state == BL_CTL_AWAKE && b->pct > bl_ctl_dim_pct(b->pct)) {
        b->state = BL_CTL_RAMPING;
        b->step = 0;
    }
    return BL_CTL_NO_WRITE;   // the ticks write
}

int bl_ctl_undim(bl_ctl_t *b)
{
    if (b->state != BL_CTL_RAMPING && b->state != BL_CTL_DIMMED) {
        return BL_CTL_NO_WRITE;
    }
    b->state = BL_CTL_AWAKE;
    return duty_of(b->pct);
}

int bl_ctl_sleep(bl_ctl_t *b, bool sleep)
{
    if (sleep) {
        b->state = BL_CTL_ASLEEP;
        return 0;
    }
    if (b->state == BL_CTL_ASLEEP) {
        b->state = BL_CTL_AWAKE;
    }
    return BL_CTL_NO_WRITE;
}

int bl_ctl_tick(bl_ctl_t *b)
{
    if (b->state != BL_CTL_RAMPING) {
        return BL_CTL_NO_WRITE;
    }
    b->step++;
    int fall = b->pct - bl_ctl_dim_pct(b->pct);
    int p = b->pct - (fall * b->step + BL_CTL_RAMP_STEPS / 2) / BL_CTL_RAMP_STEPS;
    if (b->step >= BL_CTL_RAMP_STEPS) {
        b->state = BL_CTL_DIMMED;
    }
    return duty_of(p);
}

bool bl_ctl_is_dimmed(const bl_ctl_t *b)
{
    return b->state == BL_CTL_RAMPING || b->state == BL_CTL_DIMMED;
}
