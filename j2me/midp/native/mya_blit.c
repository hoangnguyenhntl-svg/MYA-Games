/*
 * MYA Games: native pixel loops for MIDPath's software ("virtual") toolkit.
 *
 * MIDPath draws every image, region and filled rectangle with per-pixel Java loops. Our CVM has
 * no JIT (BB10 refuses writable + executable memory), so those loops ran in the interpreter and
 * a game's paint() alone took longer than its 70 ms frame. These functions do the same work in C.
 * Linked into libsdljava.so; called from org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.
 */
#include <jni.h>
#include <stdint.h>
#include <time.h>

static int64_t stat_ns, stat_calls, stat_pixels;

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/*
 * Draw the region (sx, sy, w, h) of src onto dst at (dx, dy), through a MIDP Sprite transform,
 * clipped to [cx0, cx1) x [cy0, cy1) in dst. mode 0: honour alpha (0 skip, 255 copy, else blend);
 * mode 1: every pixel opaque. Everything is range-checked here: a bad argument draws nothing.
 */
JNIEXPORT void JNICALL
Java_org_thenesis_midpath_ui_toolkit_virtual_MyaBlit_nblit(JNIEnv *env, jclass cls,
        jintArray jsrc, jint srcOff, jint srcW, jint sx, jint sy, jint w, jint h, jint transform,
        jintArray jdst, jint dstW, jint dx, jint dy, jint cx0, jint cy0, jint cx1, jint cy1, jint mode)
{
    if (!jsrc || !jdst || w <= 0 || h <= 0 || srcW <= 0 || dstW <= 0 || sx < 0 || sy < 0 || srcOff < 0)
        return;
    if (w > srcW || sx > srcW - w || w > 32767 || h > 32767 || dx < -65536 || dx > 65536 || dy < -65536 || dy > 65536)
        return;
    jint srcLen = (*env)->GetArrayLength(env, jsrc);
    jint dstLen = (*env)->GetArrayLength(env, jdst);
    /* last source pixel must be inside the array */
    int64_t last = (int64_t) srcOff + (int64_t) (sy + h - 1) * srcW + sx + w - 1;
    if (last >= srcLen)
        return;
    jint dstH = dstLen / dstW;

    /* source index of destination pixel (u, v): base + u * stepU + v * stepV */
    int dw = w, dh = h;
    int i0 = 0, j0 = 0, iu = 0, ju = 0, iv = 0, jv = 0;
    switch (transform) {
    case 0: iu = 1; jv = 1; break;                                    /* NONE */
    case 2: i0 = w - 1; iu = -1; jv = 1; break;                       /* MIRROR */
    case 3: i0 = w - 1; iu = -1; j0 = h - 1; jv = -1; break;          /* ROT180 */
    case 1: iu = 1; j0 = h - 1; jv = -1; break;                       /* MIRROR_ROT180 */
    case 5: dw = h; dh = w; iv = 1; j0 = h - 1; ju = -1; break;       /* ROT90 */
    case 6: dw = h; dh = w; i0 = w - 1; iv = -1; ju = 1; break;       /* ROT270 */
    case 7: dw = h; dh = w; i0 = w - 1; iv = -1; j0 = h - 1; ju = -1; break;   /* MIRROR_ROT90 */
    case 4: dw = h; dh = w; iv = 1; ju = 1; break;                    /* MIRROR_ROT270 */
    default: return;
    }

    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 > dstW) cx1 = dstW;
    if (cy1 > dstH) cy1 = dstH;
    int u0 = cx0 > dx ? cx0 - dx : 0;
    int v0 = cy0 > dy ? cy0 - dy : 0;
    int u1 = (int64_t) dx + dw > cx1 ? cx1 - dx : dw;
    int v1 = (int64_t) dy + dh > cy1 ? cy1 - dy : dh;
    if (u0 >= u1 || v0 >= v1)
        return;

    int64_t t0 = now_ns();
    uint32_t *dst = (uint32_t *) (*env)->GetPrimitiveArrayCritical(env, jdst, 0);
    if (!dst)
        return;
    uint32_t *src = (jsrc == jdst || (*env)->IsSameObject(env, jsrc, jdst))
        ? dst : (uint32_t *) (*env)->GetPrimitiveArrayCritical(env, jsrc, 0);
    if (src) {
        const uint32_t *sbase = src + srcOff + sy * srcW + sx;
        int stepU = ju * srcW + iu;
        int v, u;
        for (v = v0; v < v1; v++) {
            const uint32_t *s = sbase + (j0 + u0 * ju + v * jv) * srcW + (i0 + u0 * iu + v * iv);
            uint32_t *d = dst + (dy + v) * dstW + dx + u0;
            if (mode == 1) {
                for (u = u0; u < u1; u++, s += stepU)
                    *d++ = *s | 0xFF000000u;
            } else {
                for (u = u0; u < u1; u++, s += stepU, d++) {
                    uint32_t p = *s, a = p >> 24;
                    if (a == 255)
                        *d = p;
                    else if (a != 0) {
                        uint32_t q = *d, ia = 255 - a;
                        uint32_t rb = ((p & 0x00FF00FFu) * a + (q & 0x00FF00FFu) * ia + 0x00800080u) >> 8;
                        uint32_t g = ((p & 0x0000FF00u) * a + (q & 0x0000FF00u) * ia + 0x00008000u) >> 8;
                        *d = 0xFF000000u | (rb & 0x00FF00FFu) | (g & 0x0000FF00u);
                    }
                }
            }
        }
        if (src != dst)
            (*env)->ReleasePrimitiveArrayCritical(env, jsrc, src, JNI_ABORT);
    }
    (*env)->ReleasePrimitiveArrayCritical(env, jdst, dst, 0);
    stat_ns += now_ns() - t0;
    stat_calls++;
    stat_pixels += (int64_t) (u1 - u0) * (v1 - v0);
}

/* Fill [x0, x1) x [y0, y1) of dst (already clipped by the caller; checked again here). */
JNIEXPORT void JNICALL
Java_org_thenesis_midpath_ui_toolkit_virtual_MyaBlit_nfill(JNIEnv *env, jclass cls,
        jintArray jdst, jint dstW, jint x0, jint y0, jint x1, jint y1, jint color)
{
    if (!jdst || dstW <= 0)
        return;
    jint dstH = (*env)->GetArrayLength(env, jdst) / dstW;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > dstW) x1 = dstW;
    if (y1 > dstH) y1 = dstH;
    if (x0 >= x1 || y0 >= y1)
        return;
    int64_t t0 = now_ns();
    uint32_t *dst = (uint32_t *) (*env)->GetPrimitiveArrayCritical(env, jdst, 0);
    if (!dst)
        return;
    int x, y;
    for (y = y0; y < y1; y++) {
        uint32_t *d = dst + y * dstW + x0;
        for (x = x0; x < x1; x++)
            *d++ = (uint32_t) color;
    }
    (*env)->ReleasePrimitiveArrayCritical(env, jdst, dst, 0);
    stat_ns += now_ns() - t0;
    stat_calls++;
    stat_pixels += (int64_t) (x1 - x0) * (y1 - y0);
}

/* which: 0 = milliseconds spent drawing, 1 = calls, 2 = thousands of pixels; reading resets it */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_ui_toolkit_virtual_MyaBlit_nstat(JNIEnv *env, jclass cls, jint which)
{
    int64_t v = 0;
    switch (which) {
    case 0: v = stat_ns / 1000000; stat_ns = 0; break;
    case 1: v = stat_calls; stat_calls = 0; break;
    case 2: v = stat_pixels / 1000; stat_pixels = 0; break;
    }
    return (jint) v;
}
