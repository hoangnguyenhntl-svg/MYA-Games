/* MYA Games software renderer - see mya_draw.h. */
#include "mya_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG          /* Home background photos */
#define STBI_NO_STDIO_FAILURE_STRINGS
#include "stb_image.h"

/* ------------------------------------------------------------------ pixels */

static inline uint16_t pack565(int r, int g, int b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

static inline void blend(uint16_t *p, uint32_t rgb, int a)
{
	int r, g, b, dr, dg, db;
	if (a <= 0) return;
	r = (rgb >> 16) & 255; g = (rgb >> 8) & 255; b = rgb & 255;
	if (a >= 255) { *p = pack565(r, g, b); return; }
	dr = ((*p >> 11) & 31) << 3; dg = ((*p >> 5) & 63) << 2; db = (*p & 31) << 3;
	dr += ((r - dr) * a) >> 8; dg += ((g - dg) * a) >> 8; db += ((b - db) * a) >> 8;
	*p = pack565(dr, dg, db);
}

void mya_canvas_alloc(MyaCanvas *c, int w, int h)
{
	if (c->px && c->w == w && c->h == h) return;
	free(c->px);
	c->px = (uint16_t *)calloc((size_t)w * h, 2);
	if (!c->px) { c->w = c->h = 0; return; }   /* out of memory: draw nothing */
	c->w = w; c->h = h;
}

void mya_clear(MyaCanvas *c, uint32_t rgb)
{
	uint16_t v = pack565((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
	int i, n = c->w * c->h;
	for (i = 0; i < n; i++) c->px[i] = v;
}

void mya_rect(MyaCanvas *c, int x, int y, int w, int h, uint32_t rgb, int alpha)
{
	int i, j, x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
	int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->h ? c->h : y + h;
	for (j = y0; j < y1; j++)
		for (i = x0; i < x1; i++) blend(&c->px[j * c->w + i], rgb, alpha);
}

/* coverage (0..256) of pixel (i, j) in a rounded rect */
static inline int cover(int i, int j, int x, int y, int w, int h, int r)
{
	float px = i + 0.5f, py = j + 0.5f, cx, cy, d, cv;
	if (r <= 0) return 256;
	if (px < x + r) cx = (float)(x + r); else if (px > x + w - r) cx = (float)(x + w - r); else return 256;
	if (py < y + r) cy = (float)(y + r); else if (py > y + h - r) cy = (float)(y + h - r); else return 256;
	d = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
	cv = (float)r - d + 0.5f;
	if (cv <= 0) return 0;
	if (cv >= 1) return 256;
	return (int)(cv * 256);
}

void mya_round(MyaCanvas *c, int x, int y, int w, int h, int r, uint32_t rgb, int alpha)
{
	int i, j, x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
	int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->h ? c->h : y + h;
	if (r * 2 > h) r = h / 2;
	if (r * 2 > w) r = w / 2;
	for (j = y0; j < y1; j++)
		for (i = x0; i < x1; i++) {
			int cv = cover(i, j, x, y, w, h, r);
			if (cv) blend(&c->px[j * c->w + i], rgb, (alpha * cv) >> 8);
		}
}

void mya_round_vgrad(MyaCanvas *c, int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom)
{
	int i, j, x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
	int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->h ? c->h : y + h;
	if (r * 2 > h) r = h / 2;
	for (j = y0; j < y1; j++) {
		int t = h > 1 ? ((j - y) * 256) / (h - 1) : 0;
		int rr = (((top >> 16) & 255) * (256 - t) + ((bottom >> 16) & 255) * t) >> 8;
		int gg = (((top >> 8) & 255) * (256 - t) + ((bottom >> 8) & 255) * t) >> 8;
		int bb = ((top & 255) * (256 - t) + (bottom & 255) * t) >> 8;
		uint32_t col = MYA_RGB(rr, gg, bb);
		for (i = x0; i < x1; i++) {
			int cv = cover(i, j, x, y, w, h, r);
			if (cv) blend(&c->px[j * c->w + i], col, cv >= 256 ? 255 : cv);
		}
	}
}

void mya_shadow(MyaCanvas *c, int x, int y, int w, int h, int r, int spread, int alpha)
{
	int k;
	for (k = spread; k >= 1; k--)
		mya_round(c, x - k, y - k + spread / 2, w + 2 * k, h + 2 * k, r + k, 0, alpha / spread);
}

void mya_circle(MyaCanvas *c, int cx, int cy, int rad, uint32_t rgb, int alpha)
{
	mya_round(c, cx - rad, cy - rad, rad * 2, rad * 2, rad, rgb, alpha);
}

/* ------------------------------------------------------------------ text */

static stbtt_fontinfo fonts[3];
static unsigned char *font_data[3];
static int fonts_ok = 0;

typedef struct { int weight, size; unsigned cp; int w, h, xoff, yoff, adv; unsigned char *bmp; } Glyph;
#define GCACHE 4096
static Glyph gcache[GCACHE];

int mya_draw_init(const char *font_dir)
{
	static const char *names[3] = { "BeVietnamPro-Light.ttf", "BeVietnamPro-Regular.ttf", "BeVietnamPro-SemiBold.ttf" };
	int i;
	if (fonts_ok) return 0;
	for (i = 0; i < 3; i++) {
		char path[512];
		FILE *f;
		long n;
		snprintf(path, sizeof(path), "%s/%s", font_dir, names[i]);
		f = fopen(path, "rb");
		if (!f) return -1;
		fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
		font_data[i] = (unsigned char *)malloc(n > 0 ? n : 1);
		if (!font_data[i] || n <= 0) { fclose(f); return -1; }
		if (fread(font_data[i], 1, n, f) != (size_t)n) { fclose(f); return -1; }
		fclose(f);
		if (!stbtt_InitFont(&fonts[i], font_data[i], stbtt_GetFontOffsetForIndex(font_data[i], 0))) return -1;
	}
	fonts_ok = 1;
	return 0;
}

static Glyph *glyph(int weight, int size, unsigned cp)
{
	unsigned hsh = (cp * 2654435761u) ^ (unsigned)(size * 97) ^ (unsigned)(weight * 7919);
	int k;
	for (k = 0; k < 16; k++) {
		Glyph *g = &gcache[(hsh + k) % GCACHE];
		if (g->bmp && g->cp == cp && g->size == size && g->weight == weight) return g;
		if (!g->bmp || k == 15) {
			stbtt_fontinfo *f = &fonts[weight];
			float sc = stbtt_ScaleForMappingEmToPixels(f, (float)size);
			int adv, lsb;
			if (g->bmp && g->bmp != (unsigned char *)1) stbtt_FreeBitmap(g->bmp, 0);
			g->weight = weight; g->size = size; g->cp = cp;
			stbtt_GetCodepointHMetrics(f, (int)cp, &adv, &lsb);
			g->adv = (int)(adv * sc + 0.5f);
			g->bmp = stbtt_GetCodepointBitmap(f, 0, sc, (int)cp, &g->w, &g->h, &g->xoff, &g->yoff);
			if (!g->bmp) { g->bmp = (unsigned char *)1; g->w = g->h = 0; }   /* space etc. */
			return g;
		}
	}
	return 0;
}

static unsigned utf8_next(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	unsigned c = *p++;
	if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
	else if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
	else if (c >= 0xC0 && p[0]) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
	*s = (const char *)p;
	return c;
}

static int ascent_px(int weight, int size)
{
	int asc, desc, gap;
	stbtt_GetFontVMetrics(&fonts[weight], &asc, &desc, &gap);
	return (int)(asc * stbtt_ScaleForMappingEmToPixels(&fonts[weight], (float)size) + 0.5f);
}

int mya_text_width(int weight, int size, const char *s)
{
	int w = 0;
	if (!fonts_ok || !s) return 0;
	while (*s) { Glyph *g = glyph(weight, size, utf8_next(&s)); if (g) w += g->adv; }
	return w;
}

static int draw_run(MyaCanvas *c, int weight, int size, int x, int y, const char *s, const char *end, uint32_t rgb)
{
	int base = y + ascent_px(weight, size), pen = x;
	while (*s && (!end || s < end)) {
		Glyph *g = glyph(weight, size, utf8_next(&s));
		int i, j;
		if (!g) continue;
		if (g->bmp != (unsigned char *)1)
			for (j = 0; j < g->h; j++) {
				int yy = base + g->yoff + j;
				if (yy < 0 || yy >= c->h) continue;
				for (i = 0; i < g->w; i++) {
					int xx = pen + g->xoff + i;
					if (xx < 0 || xx >= c->w) continue;
					blend(&c->px[yy * c->w + xx], rgb, g->bmp[j * g->w + i]);
				}
			}
		pen += g->adv;
	}
	return pen - x;
}

int mya_text(MyaCanvas *c, int weight, int size, int x, int y, const char *s, uint32_t rgb, int maxw)
{
	if (!fonts_ok || !s) return 0;
	if (maxw > 0 && mya_text_width(weight, size, s) > maxw) {
		/* cut at a character boundary and add an ellipsis */
		int ell = mya_text_width(weight, size, "\xE2\x80\xA6"), w = 0;
		const char *p = s, *cut = s;
		while (*p) {
			const char *q = p;
			Glyph *g = glyph(weight, size, utf8_next(&q));
			if (g && w + g->adv + ell > maxw) break;
			if (g) w += g->adv;
			p = q; cut = p;
		}
		w = draw_run(c, weight, size, x, y, s, cut, rgb);
		return w + draw_run(c, weight, size, x + w, y, "\xE2\x80\xA6", 0, rgb);
	}
	return draw_run(c, weight, size, x, y, s, 0, rgb);
}

void mya_text_center(MyaCanvas *c, int weight, int size, int cx, int y, const char *s, uint32_t rgb, int maxw)
{
	int w = mya_text_width(weight, size, s);
	if (maxw > 0 && w > maxw) w = maxw;
	mya_text(c, weight, size, cx - w / 2, y, s, rgb, maxw);
}

/* ------------------------------------------------------------------ images */

int mya_image_load(MyaImage *img, const char *path)
{
	int n;
	img->rgba = stbi_load(path, &img->w, &img->h, &n, 4);
	return img->rgba ? 0 : -1;
}

void mya_image_draw(MyaCanvas *c, const MyaImage *img, int x, int y, int w, int h, int radius)
{
	int i, j;
	if (!img->rgba || w <= 0 || h <= 0) return;
	for (j = 0; j < h; j++) {
		int yy = y + j, sy0, sy1;
		if (yy < 0 || yy >= c->h) continue;
		sy0 = j * img->h / h; sy1 = (j + 1) * img->h / h; if (sy1 <= sy0) sy1 = sy0 + 1;
		for (i = 0; i < w; i++) {
			int xx = x + i, sx0, sx1, sx, sy, n = 0, r = 0, g = 0, b = 0, a = 0, cv;
			if (xx < 0 || xx >= c->w) continue;
			cv = cover(xx, yy, x, y, w, h, radius);
			if (!cv) continue;
			sx0 = i * img->w / w; sx1 = (i + 1) * img->w / w; if (sx1 <= sx0) sx1 = sx0 + 1;
			for (sy = sy0; sy < sy1; sy++)          /* box filter (the logo is shrunk a lot) */
				for (sx = sx0; sx < sx1; sx++) {
					const uint8_t *p = img->rgba + (sy * img->w + sx) * 4;
					r += p[0]; g += p[1]; b += p[2]; a += p[3]; n++;
				}
			blend(&c->px[yy * c->w + xx], MYA_RGB(r / n, g / n, b / n), ((a / n) * cv) >> 8);
		}
	}
}

void mya_blit565_cover(MyaCanvas *c, const uint16_t *src, int sw, int sh, int x, int y, int w, int h, int radius)
{
	int i, j;
	float s, ox, oy;
	if (!src || sw <= 0 || sh <= 0) return;
	s = (float)w / sw; if ((float)h / sh > s) s = (float)h / sh;
	ox = (sw - w / s) / 2; oy = (sh - h / s) / 2;
	for (j = 0; j < h; j++) {
		int yy = y + j, sy = (int)(oy + j / s);
		if (yy < 0 || yy >= c->h) continue;
		if (sy >= sh) sy = sh - 1;
		for (i = 0; i < w; i++) {
			int xx = x + i, sx = (int)(ox + i / s), cv;
			uint16_t p;
			if (xx < 0 || xx >= c->w) continue;
			if (sx >= sw) sx = sw - 1;
			cv = cover(xx, yy, x, y, w, h, radius);
			if (!cv) continue;
			p = src[sy * sw + sx];
			if (cv >= 256) c->px[yy * c->w + xx] = p;
			else blend(&c->px[yy * c->w + xx], MYA_RGB(((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3), cv);
		}
	}
}

/* JPG / PNG file -> w x h RGB565, scaled to cover (centre crop), averaged over up to 4x4 source
   pixels per output pixel (camera photos are shrunk 5-10x). NULL if unreadable / no memory. */
uint16_t *mya_image_load565(const char *path, int w, int h)
{
	int iw, ih, n, i, j;
	float s, cw, ch, ox, oy;
	uint8_t *rgb;
	uint16_t *out;
	if (w <= 0 || h <= 0) return 0;
	rgb = stbi_load(path, &iw, &ih, &n, 3);
	if (!rgb) return 0;
	out = (uint16_t *)malloc((size_t)w * h * 2);
	if (!out) { stbi_image_free(rgb); return 0; }
	s = (float)w / iw; if ((float)h / ih > s) s = (float)h / ih;
	cw = w / s; ch = h / s;
	ox = (iw - cw) / 2; oy = (ih - ch) / 2;
	for (j = 0; j < h; j++) {
		int y0 = (int)(oy + j * ch / h), y1 = (int)(oy + (j + 1) * ch / h), ys;
		if (y1 <= y0) y1 = y0 + 1;
		if (y1 > ih) y1 = ih;
		if (y0 >= ih) y0 = ih - 1;
		ys = (y1 - y0 + 3) / 4; if (ys < 1) ys = 1;
		for (i = 0; i < w; i++) {
			int x0 = (int)(ox + i * cw / w), x1 = (int)(ox + (i + 1) * cw / w), xs, sx, sy, r = 0, g = 0, b = 0, k = 0;
			if (x1 <= x0) x1 = x0 + 1;
			if (x1 > iw) x1 = iw;
			if (x0 >= iw) x0 = iw - 1;
			xs = (x1 - x0 + 3) / 4; if (xs < 1) xs = 1;
			for (sy = y0; sy < y1; sy += ys)
				for (sx = x0; sx < x1; sx += xs) {
					const uint8_t *p = rgb + ((size_t)sy * iw + sx) * 3;
					r += p[0]; g += p[1]; b += p[2]; k++;
				}
			if (!k) k = 1;
			out[(size_t)j * w + i] = pack565(r / k, g / k, b / k);
		}
	}
	stbi_image_free(rgb);
	return out;
}
