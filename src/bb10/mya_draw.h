#ifndef MYA_DRAW_H
#define MYA_DRAW_H
/* MYA Games: tiny software renderer for the MYA Comics-style UI (RGB565 canvases uploaded to GL).
   Rounded rects with anti-aliased corners, gradients, Be Vietnam Pro text (stb_truetype, UTF-8),
   PNG images (stb_image) and RGB565 thumbnails. Coordinates are canvas pixels. */
#include <stdint.h>

typedef struct { uint16_t *px; int w, h; } MyaCanvas;
typedef struct { uint8_t *rgba; int w, h; } MyaImage;

enum { MYA_LIGHT = 0, MYA_REGULAR = 1, MYA_SEMI = 2 };

#define MYA_RGB(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))

int  mya_draw_init(const char *font_dir);            /* loads the 3 TTF weights; 0 = ok */
void mya_canvas_alloc(MyaCanvas *c, int w, int h);
void mya_clear(MyaCanvas *c, uint32_t rgb);
void mya_rect(MyaCanvas *c, int x, int y, int w, int h, uint32_t rgb, int alpha);
void mya_round(MyaCanvas *c, int x, int y, int w, int h, int r, uint32_t rgb, int alpha);
void mya_round_vgrad(MyaCanvas *c, int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom);
void mya_shadow(MyaCanvas *c, int x, int y, int w, int h, int r, int spread, int alpha);
void mya_circle(MyaCanvas *c, int cx, int cy, int rad, uint32_t rgb, int alpha);
/* text: returns the advance width; size = pixel height of the em box */
int  mya_text(MyaCanvas *c, int weight, int size, int x, int y, const char *utf8, uint32_t rgb, int maxw);
int  mya_text_width(int weight, int size, const char *utf8);
void mya_text_center(MyaCanvas *c, int weight, int size, int cx, int y, const char *utf8, uint32_t rgb, int maxw);
/* images */
int  mya_image_load(MyaImage *img, const char *path);
void mya_image_draw(MyaCanvas *c, const MyaImage *img, int x, int y, int w, int h, int radius);
/* RGB565 picture (game screenshot) scaled to cover w x h, nearest neighbour, rounded corners */
void mya_blit565_cover(MyaCanvas *c, const uint16_t *src, int sw, int sh, int x, int y, int w, int h, int radius);
/* JPG / PNG file scaled to cover w x h (centre crop) as RGB565 (malloc, caller frees); NULL on failure */
uint16_t *mya_image_load565(const char *path, int w, int h);

#endif
