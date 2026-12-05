/* MYA Games / BB10: the NDK's gcc 4.6 has no C11 <stdalign.h> */
#ifndef MYA_STDALIGN_H
#define MYA_STDALIGN_H
#ifndef __cplusplus
#define alignas(x) __attribute__((aligned(x)))
#define alignof(x) __alignof__(x)
#define _Alignas(x) __attribute__((aligned(x)))
#define _Alignof(x) __alignof__(x)
#endif
#define __alignas_is_defined 1
#define __alignof_is_defined 1
#endif
