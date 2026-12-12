#ifndef GBA10_UI_H
#define GBA10_UI_H

/* GBA10 (Q20) interface: info panel, game picker, save slots - see gba10_ui.c */
void gba10_panel_set_game(const char *path);
void gba10_panel_message(const char *msg);
void gba10_panel_refresh(void);
void gba10_panel_draw(void);
void gba10_set_slot(int slot);
void gba10_next_slot(void);
int  gba10_rom_count(void);
int  gba10_pick_rom(char *out, int in_game);
int  gba10_panel_tap(int screen_x, int screen_y);   /* returns SDLK_0 / SDLK_z / SDLK_x or 0 */
/* 2.4 in-game screen: the frame under the game, the guide sheet (pauses; returns a key as above),
   the running game's picture size (cores: base geometry) */
void gba10_frame_under(void);
int  gba10_guide(void);
extern void (*gba10_guide_hook)(int open);   /* called when the guide opens (1) and closes (0) */
void gba10_panel_game_size(int w, int h);

#endif