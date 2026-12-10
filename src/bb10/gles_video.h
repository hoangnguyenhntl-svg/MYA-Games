/*
 *
 * This file is based on Portable ZX-Spectrum emulator.
 * Copyright (C) 2001-2012 SMT, Dexus, Alone Coder, deathsoft, djdron, scor
 *
 * C++ to C code conversion by Pate
 *
 * Modified by DPR for gpsp for Raspberry Pi
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

void video_init(uint32_t width,uint32_t height,uint32_t filter);
void video_close();
#ifdef GBA_USE_RGBA8888
void video_draw(uint32_t *pixels);
#else
void video_draw(uint16_t *pixels);
#endif

#include <stdint.h>
/* GBA10 layout + UI drawing (see gles_video.c / gba10_ui.c) */
void video_set_screen(int w, int h);
void video_get_screen(int *w, int *h);
void video_begin_frame(void);
void video_draw_ui(const uint16_t *pixels, int w, int h, int upload, int fullscreen);
/* MYA Games: frame of a libretro core (RGB565, pitch in pixels), integer-scaled into the game area */
void video_draw_core(const uint16_t *pixels, int w, int h, int pitch_px);
void video_panel_size(int *w, int *h);
/* GPU layers: upload an RGB565 picture once, then draw it scaled anywhere (screen px, top-left) */
void video_layer_upload(int id, const uint16_t *pixels, int w, int h);
void video_layer_upload_rgba(int id, const uint8_t *rgba, int w, int h);   /* blended layer */
void video_layer_draw(int id, int x, int y, int w, int h);
/* 2.4: where the game goes - the frame's game area (frame mode), or the whole screen
   (mode 1 stretch, mode 2 zoom / crop); video_game_rect gives the rectangle for a w x h picture */
void video_set_game_area(int x, int y, int w, int h);
void video_set_view_mode(int m);
void video_game_rect(int w, int h, int *r);
