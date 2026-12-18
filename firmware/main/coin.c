#include "coin.h"

#include <stdbool.h>

coin_result_t coin_pick(uint32_t r, int players)
{
    bool second = (r & 1u) != 0;
    if (players == 2) {
        return second ? COIN_P2 : COIN_P1;
    }
    return second ? COIN_TAILS : COIN_HEADS;
}

static uint64_t coin_fmix(uint64_t z)   // splitmix64's finalizer (Steele, Lea and Flood 2014)
{
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

uint32_t coin_mix(uint64_t *state, uint32_t hw, uint64_t t_us)
{
    uint64_t z = coin_fmix(*state ^ ((uint64_t)hw << 32 | hw));
    z = coin_fmix(z ^ t_us);
    *state = z;
    return (uint32_t)(z >> 32);
}

coin_result_t coin_flip(uint32_t (*rnd)(void), int players)
{
    return coin_pick(rnd(), players);
}

const char *coin_name(coin_result_t c)
{
    static const char *const n[] = { "heads", "tails", "p1", "p2" };
    return (unsigned)c < 4 ? n[c] : "?";
}
