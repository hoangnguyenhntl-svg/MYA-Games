#ifndef MYA_LIB_H
#define MYA_LIB_H
/* MYA Games game list: systems, ROM scan (misc/roms/<sys> on the phone and the SD card),
   play statistics (misc/gbaemu/stats.txt) and last-frame thumbnails (misc/gbaemu/shots). */
#include <stdint.h>

enum { SYS_GBA = 0, SYS_GBC, SYS_NES, SYS_SNES, SYS_SEGA, SYS_PS1, SYS_ARCADE, SYS_JAVA, SYS_COUNT };

typedef struct {
	const char *id;       /* folder name under misc/roms */
	const char *label;    /* tab / badge text */
	const char *core;     /* libretro core .so in app/native/lib, NULL = built-in gpSP (GBA) or the Java VM */
	const char *exts;     /* ";gb;gbc;" */
	uint32_t c1, c2;      /* card gradient */
	uint32_t badge;       /* badge colour */
} MyaSystem;

typedef struct {
	char path[512];
	char name[128];
	char key[160];        /* file name, used for saves / stats / thumbnails */
	int  sys;
	long last;            /* epoch seconds of the last session, 0 = never */
	long secs;            /* total play time */
	int  saved;           /* a save state was made */
} MyaGame;

/* MYA_JAVA_ONLY: the stand-alone "MYA Java" app - the same interface, Java games only, its own
   data folder (misc/j2me), no system tabs */
#ifdef MYA_JAVA_ONLY
#define MYA_DATA "j2me"
#define MYA_APP_NAME "MYA Java"
#define MYA_TABS 1
#define MYA_SYS_SHOWN(s) ((s) == SYS_JAVA)
#else
#define MYA_DATA "gbaemu"
#define MYA_APP_NAME "MYA Games"
#define MYA_TABS (SYS_COUNT + 1)
#define MYA_SYS_SHOWN(s) 1
#endif

extern const MyaSystem mya_systems[SYS_COUNT];

int      mya_lib_scan(void);                 /* returns the number of games */
int      mya_lib_count(void);
MyaGame *mya_lib_game(int i);
MyaGame *mya_lib_find(const char *path);
int      mya_lib_system_of(const char *path); /* by extension (and folder), -1 = unknown */
void     mya_lib_session(MyaGame *g, long secs, int saved);   /* add play time, update "last" */
void     mya_lib_mark_saved(MyaGame *g);
const char *mya_lib_dir(const char *what, int sys);        /* misc/gbaemu/<what>/<sys>, created */
void     mya_lib_save_thumb(const MyaGame *g, const uint16_t *px, int w, int h, int pitch_px);
const uint16_t *mya_lib_thumb(MyaGame *g, int *w, int *h); /* cached, NULL if none */
void     mya_lib_drop_thumb(MyaGame *g);
/* cover chosen by the player (shown instead of the screenshot), misc/gbaemu/covers/<sys> */
int      mya_lib_set_cover(MyaGame *g, const uint16_t *px, int w, int h);
void     mya_lib_clear_cover(MyaGame *g);

#endif
