#ifndef MYA_CORE_H
#define MYA_CORE_H
#include "mya_lib.h"
/* Runs a libretro core game until the player presses 0 (back to the game list).
   Borrows the audio device from gpSP and gives it back. 0 = played, -1 = could not start
   (reason in mya_core_error()). */
int mya_core_run(MyaGame *g);
const char *mya_core_error(void);
#endif
