/*
 * MYA Games addition to MIDPath (GPL v2, like MIDPath itself).
 */
package org.thenesis.midpath.mmedia;

import java.io.ByteArrayOutputStream;

import javax.microedition.media.Control;
import javax.microedition.media.MediaException;
import javax.microedition.media.PlayerListener;
import javax.microedition.media.control.VolumeControl;

/*
 * MMAPI Player for BlackBerry 10: hands the whole media file (MIDI, WAV, MP3, AMR ...) to the
 * system media renderer through j2me/midp/native/mya_sound.c (inside libsdljava.so). One renderer
 * context per Player, so music and effects can sound together.
 */
public class MyaPlayer extends BasicPlayer {

    private static native int nopen(byte[] data, int len, String ext);
    private static native int nstart(int h, int loop);
    private static native void npause(int h);
    private static native void nseek(int h, int ms);
    private static native void nvolume(int h, int level);
    private static native int nended(int h);
    private static native int nposition(int h);
    private static native void nclose(int h);

    private int handle = -1;
    private byte[] media;       // kept so that deallocate() can free the native player
    private String mediaExt;
    private int level = 100;
    private boolean muted;
    private Watcher watcher;

    public MyaPlayer() {
    }

    /* the renderer picks the decoder from the file name */
    private static String extension(byte[] d, int n) {
        if (n >= 4) {
            if (d[0] == 'M' && d[1] == 'T' && d[2] == 'h' && d[3] == 'd') return "mid";
            if (d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F') {
                if (n >= 12 && d[8] == 'R' && d[9] == 'M' && d[10] == 'I' && d[11] == 'D') return "rmi";
                return "wav";
            }
            if (d[0] == '#' && d[1] == '!' && d[2] == 'A' && d[3] == 'M') return "amr";
            if (d[0] == 'O' && d[1] == 'g' && d[2] == 'g' && d[3] == 'S') return "ogg";
            if (d[0] == 'I' && d[1] == 'D' && d[2] == '3') return "mp3";
            if ((d[0] & 0xFF) == 0xFF && (d[1] & 0xE0) == 0xE0) return "mp3";
            if (n >= 8 && d[4] == 'f' && d[5] == 't' && d[6] == 'y' && d[7] == 'p') return "m4a";
        }
        return "mid";
    }

    protected void doRealize() throws MediaException {
        if (handle >= 0)
            return;
        byte[] data;
        try {
            ByteArrayOutputStream baos = new ByteArrayOutputStream(16384);
            byte[] buffer = new byte[4096];
            int len;
            while ((len = stream.read(buffer, 0, buffer.length)) > 0)
                baos.write(buffer, 0, len);
            data = baos.toByteArray();
        } catch (Exception e) {
            throw new MediaException("reading the media: " + e);
        }
        if (data.length == 0)
            throw new MediaException("empty media");
        media = data;
        mediaExt = extension(data, data.length);
        if (!open())
            throw new MediaException("cannot play the " + mediaExt + " data");
    }

    private boolean open() {
        if (handle >= 0)
            return true;
        if (media == null)
            return false;
        try {
            handle = nopen(media, media.length, mediaExt);
        } catch (Throwable t) {
            System.out.println("[mya] sound: native side missing: " + t);
            handle = -1;
        }
        System.out.println("[mya] sound: player " + handle + " <- " + media.length + " bytes ." + mediaExt);
        return handle >= 0;
    }

    protected void doPrefetch() throws MediaException {
        if (!open())
            throw new MediaException("cannot play the " + mediaExt + " data");
    }

    protected boolean doStart() {
        if (!open())
            return false;
        // a piece set to repeat (for ever, or N times: games ask for 1000) repeats inside the
        // mixer, without the gap of an end-of-media round trip
        if (nstart(handle, loopCount != 1 ? 1 : 0) != 0)
            return false;
        nvolume(handle, muted ? 0 : level);
        if (watcher != null)
            watcher.running = false;
        watcher = new Watcher(handle);
        new Thread(watcher).start();
        return true;
    }

    protected void doStop() throws MediaException {
        if (watcher != null) {
            watcher.running = false;
            watcher = null;
        }
        if (handle >= 0)
            npause(handle);
    }

    protected void doDeallocate() {
        if (watcher != null) {
            watcher.running = false;
            watcher = null;
        }
        if (handle >= 0) {
            nclose(handle);
            handle = -1;
        }
    }

    protected void doClose() {
        media = null;
        if (watcher != null) {
            watcher.running = false;
            watcher = null;
        }
        if (handle >= 0) {
            nclose(handle);
            handle = -1;
        }
    }

    protected long doSetMediaTime(long now) throws MediaException {
        if (handle >= 0)
            nseek(handle, (int) (now / 1000));
        return now;
    }

    protected long doGetMediaTime() {
        if (handle < 0)
            return TIME_UNKNOWN;
        int ms = nposition(handle);
        return ms < 0 ? TIME_UNKNOWN : ms * 1000L;
    }

    protected long doGetDuration() {
        return TIME_UNKNOWN;
    }

    protected Control doGetControl(String type) {
        if (type.equals(pkgName + "VolumeControl"))
            return new Volume();
        return null;
    }

    /* tells MMAPI when the renderer reached the end; BasicPlayer then loops if asked to */
    private final class Watcher implements Runnable {
        volatile boolean running = true;
        private final int h;

        Watcher(int h) {
            this.h = h;
        }

        public void run() {
            try {
                while (running) {
                    Thread.sleep(60);
                    if (!running)
                        break;
                    if (nended(h) != 0) {
                        running = false;
                        sendEvent(PlayerListener.END_OF_MEDIA, new Long(0));
                        break;
                    }
                }
            } catch (Throwable t) {
                System.out.println("[mya] sound: watcher stopped: " + t);
            }
        }
    }

    private final class Volume implements VolumeControl {
        public int getLevel() {
            return level;
        }

        public boolean isMuted() {
            return muted;
        }

        public int setLevel(int l) {
            level = l < 0 ? 0 : (l > 100 ? 100 : l);
            if (handle >= 0 && !muted)
                nvolume(handle, level);
            return level;
        }

        public void setMute(boolean mute) {
            muted = mute;
            if (handle >= 0)
                nvolume(handle, muted ? 0 : level);
        }
    }
}
