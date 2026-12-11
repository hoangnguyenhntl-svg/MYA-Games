/*
 * MYA Games addition to MIDPath (GPL v2, like MIDPath itself).
 */
package org.thenesis.midpath.ui.toolkit.virtual;

/*
 * Pixel loops in C (j2me/midp/native/mya_blit.c, inside libsdljava.so) for the software toolkit:
 * our CVM is an interpreter, and MIDPath's per-pixel Java loops made paint() slower than a
 * game's frame. If the native side is missing, the same work is done by slow Java loops.
 */
public final class MyaBlit {

    public static final int ALPHA = 0, OPAQUE = 1;

    private static boolean nativeOk = true;
    private static boolean told;

    private MyaBlit() {
    }

    private static native void nblit(int[] src, int srcOff, int srcW, int sx, int sy, int w, int h, int transform,
            int[] dst, int dstW, int dx, int dy, int cx0, int cy0, int cx1, int cy1, int mode);

    private static native void nfill(int[] dst, int dstW, int x0, int y0, int x1, int y1, int color);

    private static native int nstat(int which);

    private static void fallback(Throwable t) {
        nativeOk = false;
        if (!told) {
            told = true;
            System.out.println("[mya] native drawing unavailable (" + t + "): slow Java loops");
        }
    }

    /**
     * Draws the region (sx, sy, w, h) of src onto dst at (dx, dy) through a Sprite transform,
     * clipped to [cx0, cx1) x [cy0, cy1).
     */
    public static void blit(int[] src, int srcOff, int srcW, int sx, int sy, int w, int h, int transform,
            int[] dst, int dstW, int dx, int dy, int cx0, int cy0, int cx1, int cy1, int mode) {
        if (nativeOk) {
            try {
                nblit(src, srcOff, srcW, sx, sy, w, h, transform, dst, dstW, dx, dy, cx0, cy0, cx1, cy1, mode);
                return;
            } catch (Throwable t) {
                fallback(t);
            }
        }
        if (w <= 0 || h <= 0 || srcW <= 0 || dstW <= 0 || sx < 0 || sy < 0 || srcOff < 0 || sx + w > srcW)
            return;
        if ((long) srcOff + (long) (sy + h - 1) * srcW + sx + w - 1 >= src.length)
            return;
        int dstH = dst.length / dstW;
        int dw = w, dh = h, i0 = 0, j0 = 0, iu = 0, ju = 0, iv = 0, jv = 0;
        switch (transform) {
        case 0: iu = 1; jv = 1; break;
        case 2: i0 = w - 1; iu = -1; jv = 1; break;
        case 3: i0 = w - 1; iu = -1; j0 = h - 1; jv = -1; break;
        case 1: iu = 1; j0 = h - 1; jv = -1; break;
        case 5: dw = h; dh = w; iv = 1; j0 = h - 1; ju = -1; break;
        case 6: dw = h; dh = w; i0 = w - 1; iv = -1; ju = 1; break;
        case 7: dw = h; dh = w; i0 = w - 1; iv = -1; j0 = h - 1; ju = -1; break;
        case 4: dw = h; dh = w; iv = 1; ju = 1; break;
        default: return;
        }
        if (cx0 < 0) cx0 = 0;
        if (cy0 < 0) cy0 = 0;
        if (cx1 > dstW) cx1 = dstW;
        if (cy1 > dstH) cy1 = dstH;
        int u0 = cx0 > dx ? cx0 - dx : 0, v0 = cy0 > dy ? cy0 - dy : 0;
        int u1 = dx + dw > cx1 ? cx1 - dx : dw, v1 = dy + dh > cy1 ? cy1 - dy : dh;
        if (u0 >= u1 || v0 >= v1)
            return;
        int base = srcOff + sy * srcW + sx, stepU = ju * srcW + iu;
        for (int v = v0; v < v1; v++) {
            int s = base + (j0 + u0 * ju + v * jv) * srcW + (i0 + u0 * iu + v * iv);
            int d = (dy + v) * dstW + dx + u0;
            for (int u = u0; u < u1; u++, s += stepU, d++) {
                int p = src[s];
                if (mode == OPAQUE)
                    dst[d] = p | 0xFF000000;
                else {
                    int a = p >>> 24;
                    if (a == 255)
                        dst[d] = p;
                    else if (a != 0) {
                        int q = dst[d], ia = 255 - a;
                        int r = (((p >> 16) & 0xFF) * a + ((q >> 16) & 0xFF) * ia) / 255;
                        int g = (((p >> 8) & 0xFF) * a + ((q >> 8) & 0xFF) * ia) / 255;
                        int b = ((p & 0xFF) * a + (q & 0xFF) * ia) / 255;
                        dst[d] = 0xFF000000 | (r << 16) | (g << 8) | b;
                    }
                }
            }
        }
    }

    /** Fills [x0, x1) x [y0, y1) of dst. */
    public static void fill(int[] dst, int dstW, int x0, int y0, int x1, int y1, int color) {
        if (nativeOk) {
            try {
                nfill(dst, dstW, x0, y0, x1, y1, color);
                return;
            } catch (Throwable t) {
                fallback(t);
            }
        }
        if (dstW <= 0)
            return;
        int dstH = dst.length / dstW;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > dstW) x1 = dstW;
        if (y1 > dstH) y1 = dstH;
        for (int y = y0; y < y1; y++)
            for (int x = y * dstW + x0, e = y * dstW + x1; x < e; x++)
                dst[x] = color;
    }

    /** 0 = ms spent in native drawing, 1 = calls, 2 = thousands of pixels; reading resets it. */
    public static int stat(int which) {
        if (nativeOk) {
            try {
                return nstat(which);
            } catch (Throwable t) {
                fallback(t);
            }
        }
        return -1;
    }
}
