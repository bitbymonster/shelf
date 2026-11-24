/* Dummy "game" for the handover test: fills the screen red so a launch is visible. */
#include <arch/zxn.h>
void main(void)
{
    zx_border(2);
    zx_cls(PAPER_RED | INK_WHITE);
    for (;;) ;
}
