#include "far.h"

static uint8_t far_orig;

void far_init(void)
{
    far_orig = ZXN_READ_REG(NR_MMU7);
}

void far_done(void)
{
    ZXN_WRITE_REG(NR_MMU7, far_orig);
}
