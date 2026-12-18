#include "bl_gamma.h"

// round(1023 * (p / 100)^2.2) for p = 5..100 (gamma 2.2, 10-bit duty).
static const uint16_t s_duty[BL_GAMMA_MAX_PCT - BL_GAMMA_MIN_PCT + 1] = {
       1,    2,    3,    4,    5,    6,    8,   10,   11,   14,   16,   18,
      21,   24,   26,   30,   33,   37,   40,   44,   48,   53,   57,   62,
      67,   72,   78,   83,   89,   95,  102,  108,  115,  122,  129,  136,
     144,  152,  160,  168,  177,  185,  194,  204,  213,  223,  233,  243,
     253,  264,  275,  286,  297,  309,  320,  333,  345,  357,  370,  383,
     397,  410,  424,  438,  452,  467,  482,  497,  512,  527,  543,  559,
     576,  592,  609,  626,  643,  661,  679,  697,  715,  734,  753,  772,
     792,  811,  831,  852,  872,  893,  914,  935,  957,  979, 1001, 1023,
};

uint16_t bl_gamma_duty(int pct)
{
    if (pct < BL_GAMMA_MIN_PCT) {
        pct = BL_GAMMA_MIN_PCT;
    }
    if (pct > BL_GAMMA_MAX_PCT) {
        pct = BL_GAMMA_MAX_PCT;
    }
    return s_duty[pct - BL_GAMMA_MIN_PCT];
}
