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
package org.thenesis.microbackend.ui.sdl;

import java.io.IOException;

import org.thenesis.microbackend.ui.BackendEventListener;
import org.thenesis.microbackend.ui.Configuration;
import org.thenesis.microbackend.ui.KeyConstants;
import org.thenesis.microbackend.ui.Logging;
import org.thenesis.microbackend.ui.NullBackendEventListener;
import org.thenesis.microbackend.ui.UIBackend;

import sdljava.SDLException;
import sdljava.SDLMain;
import sdljava.event.SDLEvent;
import sdljava.event.SDLKey;
import sdljava.event.SDLKeyboardEvent;
import sdljava.event.SDLMouseButtonEvent;
import sdljava.event.SDLMouseMotionEvent;
import sdljava.event.SDLQuitEvent;
import sdljava.video.SDLSurface;
import sdljava.video.SDLVideo;
import sdljava.x.swig.SDLPressedState;

/*
 * MYA Games (BlackBerry 10) version of the MIDPath SDL backend. Replaces the class of the same
 * name in microbackend.jar (this one comes first on the boot class path).
 *
 * Differences from the BittBoy version:
 *  - BB10 delivers BPS events (keys, touch, navigator) only to the thread that initialised them,
 *    so SDL is initialised and the video mode is set ON the event thread; open() waits for it.
 *  - Phone keypad on the Q20 / Passport keyboard (see convertKey): the digits sit where the
 *    keyboard prints them (W E R = 1 2 3, S D F = 4 5 6, Z X C = 7 8 9, 0 = 0), A = *, Q = #,
 *    I J K L = up left down right, Space / Enter = fire, T / Y = left / right soft key,
 *    M = back to the MYA Games menu.
 */
public class SDLBackend implements UIBackend {

    public static final String VIDEO_MODE_SOFTWARE = "SW";
    public static final String VIDEO_MODE_HARDWARE = "HW";

    public static final int BITS_PER_PIXEL_32 = 32;
    public static final int BITS_PER_PIXEL_16 = 16;

    private SDLSurface screenSurface;
    private SDLSurface rootARGBSurface;
    private SDLEventThread eventThread;

    private int canvasWidth;
    private int canvasHeight;
    private int bitsPerPixel;
    private String videoMode;

    private final Object openLock = new Object();
    private boolean opened;
    private Throwable openError;
    private int statFrames;
    private long statCopy, statBlit, statPost, statSince = System.currentTimeMillis();

    private BackendEventListener listener = new NullBackendEventListener();

    public SDLBackend(int w, int h, int bitsPerPixel, String videoMode) {
        canvasWidth = w;
        canvasHeight = h;
        this.bitsPerPixel = bitsPerPixel;
        this.videoMode = videoMode;
    }

    public SDLBackend() {

    }

    /* UIBackend interface */

    public void configure(Configuration conf, int width, int height) {
        canvasWidth = width;
        canvasHeight = height;

        bitsPerPixel = conf.getIntParameter("org.thenesis.microbackend.ui.sdl.bitsPerPixel", 32);
        videoMode = conf.getParameterDefault("org.thenesis.microbackend.ui.sdl.videoMode", "SW");

    }

    public void setBackendEventListener(BackendEventListener listener) {
        this.listener = listener;
    }

    public void updateARGBPixels(int[] argbPixels, int x, int y, int widht, int heigth) {

        if (PIPE) {   // child process of the menu program: it shows the picture
            mya.Host.present(argbPixels, canvasWidth, canvasHeight);
            if (++statFrames == 500) {
                long now = System.currentTimeMillis();
                System.out.println("[mya] 500 frames in " + (now - statSince) + " ms, draw " + org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.stat(0) + " ms");
                org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.stat(1); org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.stat(2);
                statFrames = 0; statSince = now;
            }
            return;
        }

        if (rootARGBSurface == null || screenSurface == null)
            return;

        long t0 = System.currentTimeMillis();
        // Draw rgb field on the surface
        rootARGBSurface.setPixelData32(argbPixels);
        long t1 = System.currentTimeMillis();

        try {
            rootARGBSurface.blitSurface(screenSurface);
            long t2 = System.currentTimeMillis();
            screenSurface.updateRect(x, y, widht, heigth);
            long t3 = System.currentTimeMillis();
            // where a frame goes: copy from Java, blit, post to the screen (printed every 100 frames)
            statCopy += t1 - t0; statBlit += t2 - t1; statPost += t3 - t2;
            if (++statFrames == 100) {
                long now = System.currentTimeMillis();
                // draw = time inside the native image / fill loops, with their call and pixel counts
                System.out.println("[mya] 100 frames in " + (now - statSince) + " ms: copy " + statCopy + " blit " + statBlit + " post " + statPost
                    + " ms, draw " + org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.stat(0) + " ms / "
                    + org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.stat(1) + " calls / "
                    + org.thenesis.midpath.ui.toolkit.virtual.MyaBlit.stat(2) + " kpx");
                statFrames = 0; statCopy = statBlit = statPost = 0; statSince = now;
            }
        } catch (SDLException e) {
            e.printStackTrace();
        }

    }

    public int getWidth() {
        return canvasWidth;
    }

    public int getHeight() {
        return canvasHeight;
    }

    public void close() {
        if (PIPE)
            return;
        if (eventThread != null)
            eventThread.stop();
        SDLMain.quitSubSystem(SDLMain.SDL_INIT_VIDEO);
    }

    public void open() throws IOException {

        if (PIPE) {
            // no SDL window here; our natives still live in libsdljava.so, which only the sdljava
            // classes used to load
            com.sun.cldchi.jvm.JVM.loadLibrary("libsdljava.so");
            System.out.println("[mya] pipe backend " + canvasWidth + "x" + canvasHeight);
            new Thread(new PipeInput()).start();
            return;
        }

        System.out.println("[mya] SDLBackend.open " + canvasWidth + "x" + canvasHeight + " " + bitsPerPixel + " bpp");
        eventThread = new SDLEventThread();
        eventThread.start();
        synchronized (openLock) {
            long end = System.currentTimeMillis() + 15000;
            while (!opened && openError == null) {
                long left = end - System.currentTimeMillis();
                if (left <= 0)
                    break;
                try {
                    openLock.wait(left);
                } catch (InterruptedException e) {
                }
            }
        }
        if (openError != null)
            throw new IOException("SDL: " + openError);
        if (!opened)
            throw new IOException("SDL: video did not open in 15 s");
        System.out.println("[mya] SDLBackend.open done");
    }

    /* Internals */

    public class SDLEventThread implements Runnable {

        private volatile Thread thread;

        public void start() {
            thread = new Thread(this);
            thread.start();
        }

        public void stop() {
            thread = null;
        }

        /* video + events live on this thread (BPS events are per thread on BB10) */
        private void openVideo() throws SDLException {
            long flags = videoMode.equalsIgnoreCase("HW") ? SDLVideo.SDL_HWSURFACE : SDLVideo.SDL_SWSURFACE;
            SDLMain.init(SDLMain.SDL_INIT_VIDEO);
            SDLVideo.showCursor(SDLVideo.SDL_DISABLE);
            screenSurface = SDLVideo.setVideoMode(canvasWidth, canvasHeight, bitsPerPixel, flags);
            rootARGBSurface = SDLVideo.createRGBSurface(SDLVideo.SDL_SWSURFACE, canvasWidth, canvasHeight, 32, 0x00ff0000L, 0x0000ff00L,
                0x000000ffL, 0L);   // no alpha mask: a plain copy, not a per-pixel blend (0.2.1: 18 fps)
            SDLEvent.enableUNICODE(1);
        }

        /**
         * The main event pump loop. Events are pumped into the system event
         * queue.
         */
        public void run() {

            try {
                openVideo();
                synchronized (openLock) {
                    opened = true;
                    openLock.notifyAll();
                }
            } catch (Throwable t) {
                t.printStackTrace();
                synchronized (openLock) {
                    openError = t;
                    openLock.notifyAll();
                }
                return;
            }

            try {
                while (Thread.currentThread() == thread) {
                    processEvent(SDLEvent.waitEvent(true));
                }
            } catch (Throwable t) {
                System.out.println("[mya] event thread stopped: " + t);
                t.printStackTrace();
            }
        }

        public void processEvent(SDLEvent event) {

            if (event instanceof SDLMouseButtonEvent)
                processEvent((SDLMouseButtonEvent) event);
            else if (event instanceof SDLMouseMotionEvent)
                processEvent((SDLMouseMotionEvent) event);
            else if (event instanceof SDLQuitEvent)
                processEvent((SDLQuitEvent) event);
            else if (event instanceof SDLKeyboardEvent)
                processEvent((SDLKeyboardEvent) event);
        }

        public void processEvent(SDLMouseButtonEvent event) {

            if (event.getState() == SDLPressedState.PRESSED) {
                listener.mousePressed(event.getX(), event.getY(), 0);
            } else {
                listener.mouseReleased(event.getX(), event.getY(), 0);
            }

        }

        public void processEvent(SDLMouseMotionEvent event) {
            listener.mouseMoved(event.getX(), event.getY(), 0);
        }

        public void processEvent(SDLKeyboardEvent event) {

            int keyCode = event.getSym();
            int vk = convertKey(keyCode);
            char ch = convertChar(vk);

            if (Logging.TRACE_ENABLED || MYA_KEY_LOG)
                System.out.println("[mya] key sym " + keyCode + " -> vk " + vk + (event.getState() == SDLPressedState.PRESSED ? " down" : " up"));
            if (vk == KeyConstants.VK_UNDEFINED)
                return;
            if (event.getState() == SDLPressedState.PRESSED) {
                listener.keyPressed(vk, ch, 0);
            } else if (event.getState() == SDLPressedState.RELEASED) {
                listener.keyReleased(vk, ch, 0);
            }
        }

        public void processEvent(SDLQuitEvent event) {
            System.out.println("[mya] SDL quit");
            listener.windowClosed();
            mya.Host.leave();
        }

    }

    /** True when the menu program runs this VM as its child (see mya.Host). */
    static final boolean PIPE = mya.Host.pipeMode();

    /*
     * Input from the menu program: records of four ints on System.in -
     * type (1 key down, 2 key up, 3 touch down, 4 touch up, 5 touch move, 6 quit), then
     * the SDL key code, or x and y in game pixels. The pipe closing also ends the game.
     */
    private final class PipeInput implements Runnable {
        public void run() {
            try {
                java.io.DataInputStream in = new java.io.DataInputStream(new java.io.FileInputStream(java.io.FileDescriptor.in));   // (CLDC has no System.in; CVM has files)
                while (true) {
                    int type = in.readInt(), a = in.readInt(), b = in.readInt();
                    in.readInt();
                    if (type == 6)
                        break;
                    if (type == 1 || type == 2) {
                        int vk = convertKey(a);
                        if (MYA_KEY_LOG)
                            System.out.println("[mya] key sym " + a + " -> vk " + vk + (type == 1 ? " down" : " up"));
                        if (vk == KeyConstants.VK_UNDEFINED)
                            continue;
                        if (type == 1)
                            listener.keyPressed(vk, convertChar(vk), 0);
                        else
                            listener.keyReleased(vk, convertChar(vk), 0);
                    } else if (type == 3)
                        listener.mousePressed(a, b, 0);
                    else if (type == 4)
                        listener.mouseReleased(a, b, 0);
                    else if (type == 5)
                        listener.mouseMoved(a, b, 0);
                }
            } catch (Throwable t) {
                // end of the pipe: the menu program went away
            }
            mya.Host.leave();
        }
    }

    /** -Dmya.keylog=1 prints every key (finding the codes of unusual keys) */
    static final boolean MYA_KEY_LOG = System.getProperty("mya.keylog") != null;

    /**
     * Q20 / Passport keyboard -> phone keypad (KeyConstants codes; GenericEventMapper turns the
     * arrows, ENTER, F1 / F2, '*' and '#' into game actions and soft keys from configuration.cfg).
     */
    public static int convertKey(int keyCode) {
        switch (keyCode) {
        // direction: I J K L (and real arrow keys)
        case SDLKey.SDLK_UP:
        case SDLKey.SDLK_i:
            return KeyConstants.VK_UP;
        case SDLKey.SDLK_DOWN:
        case SDLKey.SDLK_k:
            return KeyConstants.VK_DOWN;
        case SDLKey.SDLK_LEFT:
        case SDLKey.SDLK_j:
            return KeyConstants.VK_LEFT;
        case SDLKey.SDLK_RIGHT:
        case SDLKey.SDLK_l:
            return KeyConstants.VK_RIGHT;
        // fire / select
        case SDLKey.SDLK_RETURN:
        case SDLKey.SDLK_SPACE:
            return KeyConstants.VK_ENTER;
        // soft keys
        case SDLKey.SDLK_t:
        case SDLKey.SDLK_F1:
            return KeyConstants.VK_F1;
        case SDLKey.SDLK_y:
        case SDLKey.SDLK_F2:
        case SDLKey.SDLK_BACKSPACE:
            return KeyConstants.VK_F2;
        // the number pad printed on the keyboard
        case SDLKey.SDLK_w:
        case SDLKey.SDLK_1:
            return KeyConstants.VK_1;
        case SDLKey.SDLK_e:
        case SDLKey.SDLK_2:
            return KeyConstants.VK_2;
        case SDLKey.SDLK_r:
        case SDLKey.SDLK_3:
            return KeyConstants.VK_3;
        case SDLKey.SDLK_s:
        case SDLKey.SDLK_4:
            return KeyConstants.VK_4;
        case SDLKey.SDLK_d:
        case SDLKey.SDLK_5:
            return KeyConstants.VK_5;
        case SDLKey.SDLK_f:
        case SDLKey.SDLK_6:
            return KeyConstants.VK_6;
        case SDLKey.SDLK_z:
        case SDLKey.SDLK_7:
            return KeyConstants.VK_7;
        case SDLKey.SDLK_x:
        case SDLKey.SDLK_8:
            return KeyConstants.VK_8;
        case SDLKey.SDLK_c:
        case SDLKey.SDLK_9:
            return KeyConstants.VK_9;
        case SDLKey.SDLK_0:
            return KeyConstants.VK_0;
        case SDLKey.SDLK_a:
        case SDLKey.SDLK_ASTERISK:
            return KeyConstants.VK_ASTERISK;
        case SDLKey.SDLK_q:
        case SDLKey.SDLK_HASH:
            return KeyConstants.VK_NUMBER_SIGN;
        default:
            return KeyConstants.VK_UNDEFINED;
        }
    }

    public static char convertChar(int vk) {
        if (vk >= KeyConstants.VK_0 && vk <= KeyConstants.VK_9)
            return (char) vk;
        if (vk == KeyConstants.VK_ASTERISK)
            return '*';
        if (vk == KeyConstants.VK_NUMBER_SIGN)
            return '#';
        return KeyConstants.CHAR_UNDEFINED;
    }

}
