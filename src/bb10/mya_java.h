#ifndef MYA_JAVA_H
#define MYA_JAVA_H
#include "mya_lib.h"
/* Java (J2ME) games. mya_java_run() turns this process into the Java VM and does NOT return when
   the game starts; -1 = could not start (reason in mya_java_error()). The Java side starts MYA
   Games again when the player leaves; mya_java_returned() then counts that session's play time
   (call it once after the first library scan). */
int  mya_java_run(MyaGame *g);
const char *mya_java_error(void);
void mya_java_returned(void);
/* the guide sheet's key rows for the key table in use ("caps|action"), 0 = none yet */
const char *const *mya_java_guide_keys(int *n);
#endif
