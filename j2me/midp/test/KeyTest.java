import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Font;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

/*
 * MYA J2ME step 2a test MIDlet: proves the picture (colour bars, moving box, text) and the keys
 * (shows the key code, its name and the game action of every key pressed). Not a game.
 */
public class KeyTest extends MIDlet {

    private TestCanvas canvas;

    protected void startApp() {
        if (canvas == null) {
            canvas = new TestCanvas();
            Display.getDisplay(this).setCurrent(canvas);
            new Thread(canvas).start();
        }
    }

    protected void pauseApp() {
    }

    protected void destroyApp(boolean unconditional) {
        if (canvas != null)
            canvas.running = false;
    }

    static class TestCanvas extends Canvas implements Runnable {
        volatile boolean running = true;
        int frames, fps, boxX, boxDir = 2, presses;
        long fpsT = System.currentTimeMillis();
        String last = "bam phim bat ky";
        String action = "";
        int px = -1, py = -1;

        public void run() {
            System.out.println("[keytest] canvas " + getWidth() + "x" + getHeight());
            while (running) {
                boxX += boxDir;
                if (boxX < 0 || boxX > getWidth() - 20) boxDir = -boxDir;
                repaint();
                serviceRepaints();
                try {
                    Thread.sleep(33);
                } catch (InterruptedException e) {
                }
            }
        }

        long paintMs; int paintN;

        protected void paint(Graphics g) {
            long p0 = System.currentTimeMillis();
            int w = getWidth(), h = getHeight();
            int[] cols = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x202020 };
            g.setColor(0x101820);
            g.fillRect(0, 0, w, h);
            for (int i = 0; i < 8; i++) {
                g.setColor(cols[i]);
                g.fillRect(i * w / 8, 0, w / 8 + 1, h / 5);
            }
            g.setColor(0xEE5223);
            g.fillRect(boxX, h / 5 + 6, 20, 20);
            g.setColor(0xFFFFFF);
            g.drawRect(0, 0, w - 1, h - 1);
            g.setFont(Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD, Font.SIZE_MEDIUM));
            int y = h / 5 + 34;
            g.drawString("MYA J2ME " + w + "x" + h, 6, y, Graphics.TOP | Graphics.LEFT);
            y += 20;
            g.drawString("fps " + fps + "  phim " + presses, 6, y, Graphics.TOP | Graphics.LEFT);
            y += 24;
            g.setColor(0xFFE08A);
            g.drawString(last, 6, y, Graphics.TOP | Graphics.LEFT);
            y += 20;
            g.drawString(action, 6, y, Graphics.TOP | Graphics.LEFT);
            if (px >= 0) {
                g.setColor(0x00FF00);
                g.drawLine(px - 8, py, px + 8, py);
                g.drawLine(px, py - 8, px, py + 8);
            }
            frames++;
            long now = System.currentTimeMillis();
            paintMs += now - p0;
            if (++paintN == 100) { System.out.println("[keytest] 100 paints: " + paintMs + " ms in paint(), fps " + fps); paintN = 0; paintMs = 0; }
            if (now - fpsT >= 1000) {
                fps = frames;
                frames = 0;
                fpsT = now;
            }
        }

        protected void keyPressed(int keyCode) {
            presses++;
            String name;
            try {
                name = getKeyName(keyCode);
            } catch (Exception e) {
                name = "?";
            }
            last = "ma " + keyCode + "  ten " + name;
            int ga = 0;
            try {
                ga = getGameAction(keyCode);
            } catch (Exception e) {
            }
            String[] names = { "-", "UP", "LEFT", "?", "?", "RIGHT", "DOWN", "?", "FIRE", "GAME_A", "GAME_B", "GAME_C", "GAME_D" };
            action = "hanh dong: " + (ga >= 0 && ga < names.length ? names[ga] : String.valueOf(ga));
            System.out.println("[keytest] key " + keyCode + " (" + name + ") action " + ga);
        }

        protected void pointerPressed(int x, int y) {
            px = x;
            py = y;
            last = "cham " + x + "," + y;
            System.out.println("[keytest] touch " + x + "," + y);
        }
    }
}
