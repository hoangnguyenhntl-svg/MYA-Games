import java.awt.Font;
import java.awt.FontMetrics;
import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileOutputStream;

/*
 * Build-time tool (runs on the host JDK, not on the phone): rasterises a TrueType font into the
 * glyph table that our RawFontPeer draws with. MIDPath's own "raw" font has 256 unaccented
 * characters, so Vietnamese text came out wrong.
 *
 *   java FontGen <regular.ttf> <bold.ttf> <out.bin>
 *
 * File: "MYAF", faces (byte); per face: px size (byte), ascent (byte), line height (byte),
 * glyph count (short); per glyph: char (short), advance (byte), w (byte), h (byte),
 * x offset (signed byte), y offset from the line top (byte), then w*h alpha bytes.
 * Faces are stored as small/medium/large plain, then small/medium/large bold.
 */
public class FontGen {
    static final int[] SIZES = { 10, 12, 15 };   // line heights ~15 / 18 / 23 (MIDPath raw font was 17)

    static boolean wanted(int c) {
        return (c >= 0x20 && c <= 0x7E) || (c >= 0xA0 && c <= 0x17F) || (c >= 0x1A0 && c <= 0x1B0)
            || (c >= 0x1EA0 && c <= 0x1EF9) || (c >= 0x2010 && c <= 0x2026) || c == 0x20AB || c == 0x2022
            || c == 0x2190 || c == 0x2191 || c == 0x2192 || c == 0x2193 || c == 0xA9 || c == 0xAE;
    }

    public static void main(String[] a) throws Exception {
        System.setProperty("java.awt.headless", "true");
        Font[] base = { Font.createFont(Font.TRUETYPE_FONT, new File(a[0])), Font.createFont(Font.TRUETYPE_FONT, new File(a[1])) };
        DataOutputStream out = new DataOutputStream(new FileOutputStream(a[2]));
        out.writeBytes("MYAF");
        out.writeByte(SIZES.length * 2);
        for (int style = 0; style < 2; style++) {
            for (int s = 0; s < SIZES.length; s++) {
                Font f = base[style].deriveFont((float) SIZES[s]);
                BufferedImage img = new BufferedImage(64, 64, BufferedImage.TYPE_BYTE_GRAY);
                Graphics2D g = img.createGraphics();
                g.setRenderingHint(RenderingHints.KEY_TEXT_ANTIALIASING, RenderingHints.VALUE_TEXT_ANTIALIAS_ON);
                g.setRenderingHint(RenderingHints.KEY_FRACTIONALMETRICS, RenderingHints.VALUE_FRACTIONALMETRICS_OFF);
                g.setFont(f);
                FontMetrics fm = g.getFontMetrics();
                // Vietnamese stacks two accents above capitals: measure real extents
                int top = 64, bottom = 0;
                int count = 0;
                for (int c = 0x20; c < 0x2200; c++) if (wanted(c) && f.canDisplay((char) c)) count++;
                int ascent = fm.getMaxAscent(), originY = 40;
                java.io.ByteArrayOutputStream glyphs = new java.io.ByteArrayOutputStream();
                DataOutputStream go = new DataOutputStream(glyphs);
                int[][] boxes = new int[count][];
                byte[][] alphas = new byte[count][];
                int[] codes = new int[count], adv = new int[count];
                int n = 0;
                for (int c = 0x20; c < 0x2200; c++) {
                    if (!wanted(c) || !f.canDisplay((char) c)) continue;
                    g.setColor(java.awt.Color.BLACK);
                    g.fillRect(0, 0, 64, 64);
                    g.setColor(java.awt.Color.WHITE);
                    g.drawString(String.valueOf((char) c), 16, originY);
                    int x0 = 64, y0 = 64, x1 = -1, y1 = -1;
                    for (int y = 0; y < 64; y++)
                        for (int x = 0; x < 64; x++)
                            if ((img.getRaster().getSample(x, y, 0)) > 12) {
                                if (x < x0) x0 = x; if (x > x1) x1 = x;
                                if (y < y0) y0 = y; if (y > y1) y1 = y;
                            }
                    codes[n] = c;
                    adv[n] = fm.charWidth((char) c);
                    if (x1 < 0) { boxes[n] = new int[] { 0, 0, 0, 0 }; alphas[n] = new byte[0]; }
                    else {
                        int w = x1 - x0 + 1, h = y1 - y0 + 1;
                        boxes[n] = new int[] { x0 - 16, y0, w, h };
                        alphas[n] = new byte[w * h];
                        for (int y = 0; y < h; y++)
                            for (int x = 0; x < w; x++)
                                alphas[n][y * w + x] = (byte) img.getRaster().getSample(x0 + x, y0 + y, 0);
                        // the line box follows single-accent capitals and descenders; double-accent
                        // capitals rise a little above it (signed y offset) so lines stay compact
                        if ((c == 0xC2 || c == 0xCA || c == 0xD4 || c == 0xC1 || c == 0xC0) && y0 < top) top = y0;   // Â Ê Ô Á À
                        if ("gjpqy".indexOf(c) >= 0 && y1 > bottom) bottom = y1;
                    }
                    n++;
                }
                int lineTop = top, lineH = bottom - top + 1;
                out.writeByte(SIZES[s]);
                out.writeByte(originY - lineTop);      // ascent: line top -> baseline
                out.writeByte(lineH);
                out.writeShort(n);
                for (int i = 0; i < n; i++) {
                    out.writeShort(codes[i]);
                    out.writeByte(adv[i]);
                    out.writeByte(boxes[i][2]);
                    out.writeByte(boxes[i][3]);
                    out.writeByte(boxes[i][0]);
                    out.writeByte(boxes[i][3] == 0 ? 0 : boxes[i][1] - lineTop);
                    out.write(alphas[i]);
                }
                System.out.println("face " + (style == 0 ? "plain " : "bold ") + SIZES[s] + " px: " + n + " glyphs, line " + lineH + ", ascent " + (originY - lineTop) + ", max ascent " + ascent);
                g.dispose();
            }
        }
        out.close();
        System.out.println("wrote " + a[2] + " (" + new File(a[2]).length() + " bytes)");
    }
}
