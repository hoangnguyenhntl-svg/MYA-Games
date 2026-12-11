/*
 * MIDPath - Copyright (C) 2006-2008 Guillaume Legris, Mathieu Legris
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version
 * 2 only, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License version 2 for more details.
 *
 * You should have received a copy of the GNU General Public License
 * version 2 along with this work; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA
 * 02110-1301 USA
 */
package org.thenesis.midpath.ui.toolkit.virtual;

import java.io.DataInputStream;
import java.io.InputStream;

import javax.microedition.lcdui.Font;
import javax.microedition.lcdui.FontPeer;
import javax.microedition.lcdui.Graphics;

/*
 * MYA Games replacement for MIDPath's "raw" font (an 8x16 table of 256 unaccented characters:
 * Vietnamese text was unreadable). Draws anti-aliased, proportional glyphs from /mya/font.bin,
 * which j2me/midp/tools/FontGen.java rasterises from Be Vietnam Pro at build time: Latin,
 * Latin-1, Latin Extended-A and the whole Vietnamese block, in three sizes, plain and bold.
 * Same class name as the original, loaded first from mya-patch.jar.
 */
public class RawFontPeer implements FontPeer {

    /* one rasterised face */
    static final class Face {
        int px, ascent, height;
        char[] codes;          // sorted
        byte[] advance, w, h, xoff, yoff;
        int[] start;           // offset of the glyph's alpha bytes in alpha[]
        byte[] alpha;

        int find(char c) {
            int lo = 0, hi = codes.length - 1;
            while (lo <= hi) {
                int mid = (lo + hi) >>> 1;
                if (codes[mid] < c) lo = mid + 1;
                else if (codes[mid] > c) hi = mid - 1;
                else return mid;
            }
            return -1;
        }
    }

    private static Face[] faces;       // small, medium, large plain; then bold
    private static boolean loadTried;

    private static synchronized void load(Class owner) {
        if (loadTried) return;
        loadTried = true;
        try {
            InputStream is = owner.getResourceAsStream("/mya/font.bin");
            if (is == null) { System.out.println("[mya] font: /mya/font.bin missing"); return; }
            DataInputStream in = new DataInputStream(is);
            if (in.readInt() != 0x4D594146) { System.out.println("[mya] font: bad header"); return; }
            int n = in.readUnsignedByte();
            Face[] fs = new Face[n];
            for (int f = 0; f < n; f++) {
                Face face = new Face();
                face.px = in.readUnsignedByte();
                face.ascent = in.readUnsignedByte();
                face.height = in.readUnsignedByte();
                int count = in.readUnsignedShort();
                face.codes = new char[count];
                face.advance = new byte[count]; face.w = new byte[count]; face.h = new byte[count];
                face.xoff = new byte[count]; face.yoff = new byte[count];
                face.start = new int[count];
                java.io.ByteArrayOutputStream all = new java.io.ByteArrayOutputStream(count * 64);
                byte[] buf = new byte[4096];
                int pos = 0;
                for (int i = 0; i < count; i++) {
                    face.codes[i] = in.readChar();
                    face.advance[i] = in.readByte();
                    face.w[i] = in.readByte();
                    face.h[i] = in.readByte();
                    face.xoff[i] = in.readByte();
                    face.yoff[i] = in.readByte();
                    int len = (face.w[i] & 0xFF) * (face.h[i] & 0xFF);
                    face.start[i] = pos;
                    if (len > buf.length) buf = new byte[len];
                    in.readFully(buf, 0, len);
                    all.write(buf, 0, len);
                    pos += len;
                }
                face.alpha = all.toByteArray();
                fs[f] = face;
            }
            in.close();
            faces = fs;
            System.out.println("[mya] font: " + n + " faces loaded");
        } catch (Throwable t) {
            System.out.println("[mya] font: " + t);
        }
    }

    private final int size, style;
    private final Face face;

    RawFontPeer(int faceId, int style, int size) {
        load(getClass());   // (no class literal: javac -target 1.4 needs NoClassDefFoundError.initCause, absent from CLDC)
        this.size = size;
        this.style = style;
        Face f = null;
        if (faces != null) {
            int idx = size == Font.SIZE_SMALL ? 0 : (size == Font.SIZE_LARGE ? 2 : 1);
            if ((style & Font.STYLE_BOLD) != 0 && faces.length >= 6) idx += 3;
            if (idx < faces.length) f = faces[idx];
        }
        this.face = f;
    }

    private int adv(char c) {
        if (face == null) return 8;
        int i = face.find(c);
        if (i < 0) i = face.find('?');
        return i < 0 ? face.px / 2 : face.advance[i] & 0xFF;
    }

    public int charWidth(char ch) { return adv(ch); }

    public int charsWidth(char[] ch, int offset, int length) {
        int w = 0;
        for (int i = 0; i < length; i++) w += adv(ch[offset + i]);
        return w;
    }

    public int getBaselinePosition() { return face == null ? 13 : face.ascent; }
    public int getFace() { return Font.FACE_PROPORTIONAL; }
    public int getHeight() { return face == null ? 16 : face.height; }
    public int getSize() { return size; }
    public int getStyle() { return style; }
    public boolean isBold() { return (style & Font.STYLE_BOLD) != 0; }
    public boolean isItalic() { return (style & Font.STYLE_ITALIC) != 0; }
    public boolean isPlain() { return style == Font.STYLE_PLAIN; }
    public boolean isUnderlined() { return (style & Font.STYLE_UNDERLINED) != 0; }

    public int stringWidth(String str) {
        int w = 0;
        for (int i = 0, n = str.length(); i < n; i++) w += adv(str.charAt(i));
        return w;
    }

    public int substringWidth(String str, int offset, int len) {
        int w = 0;
        for (int i = 0; i < len; i++) w += adv(str.charAt(offset + i));
        return w;
    }

    public void render(Graphics g, String str, int x, int y, int anchor) {
        if (face == null || str == null) return;
        x += g.getTranslateX();
        y += g.getTranslateY();

        if ((anchor & Graphics.BOTTOM) == Graphics.BOTTOM) y -= face.height;
        else if ((anchor & Graphics.BASELINE) == Graphics.BASELINE) y -= face.ascent;
        if ((anchor & Graphics.RIGHT) == Graphics.RIGHT) x -= stringWidth(str);
        else if ((anchor & Graphics.HCENTER) == Graphics.HCENTER) x -= stringWidth(str) / 2;

        VirtualGraphics vg = (VirtualGraphics) g;
        VirtualSurface surface = vg.getSurface();
        Rectangle r = vg.clipRectangle;
        int color = vg.getInternalColor();
        int cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
        int pw = surface.getWidth(), ph = surface.getHeight();
        int[] data = surface.data;
        int penX = x;
        int startX = x;

        for (int i = 0, n = str.length(); i < n; i++) {
            char c = str.charAt(i);
            int gi = face.find(c);
            if (gi < 0) gi = face.find('?');
            if (gi < 0) { penX += face.px / 2; continue; }
            int gw = face.w[gi] & 0xFF, gh = face.h[gi] & 0xFF;
            int gx = penX + face.xoff[gi], gy = y + face.yoff[gi];   // signed: tall accents rise above the line box
            int src = face.start[gi];
            penX += face.advance[gi] & 0xFF;
            if (gw == 0 || gx > r.xmax || gx > pw) continue;

            for (int row = 0; row < gh; row++) {
                int py = gy + row;
                if (py < r.ymin || py > r.ymax || py < 0 || py >= ph) continue;
                int line = py * pw;
                int srow = src + row * gw;
                for (int col = 0; col < gw; col++) {
                    int a = face.alpha[srow + col] & 0xFF;
                    if (a < 16) continue;
                    int px = gx + col;
                    if (px < r.xmin || px > r.xmax || px < 0 || px >= pw) continue;
                    if (a >= 240) { data[line + px] = color; continue; }
                    int d = data[line + px];
                    int ia = 255 - a;
                    int nr = (cr * a + ((d >> 16) & 0xFF) * ia) / 255;
                    int ng = (cg * a + ((d >> 8) & 0xFF) * ia) / 255;
                    int nb = (cb * a + (d & 0xFF) * ia) / 255;
                    data[line + px] = (d & 0xFF000000) | (color & 0xFF000000) | (nr << 16) | (ng << 8) | nb;
                }
            }
        }

        if ((style & Font.STYLE_UNDERLINED) != 0) {
            int uy = y + face.ascent + 1;
            if (uy >= r.ymin && uy <= r.ymax && uy >= 0 && uy < ph)
                for (int px = startX; px < penX; px++)
                    if (px >= r.xmin && px <= r.xmax && px >= 0 && px < pw) data[uy * pw + px] = color;
        }
    }
}
