#include <stdint.h>

uint8_t dirty;

/* Expected: dirty |= bit(o) | bit(f) | 32. */
void focus_moved(uint8_t o, uint8_t f)
{
    dirty |= (o == 5 ? 64 : 1 << o) | (f == 5 ? 64 : 1 << f) | 32;
}
