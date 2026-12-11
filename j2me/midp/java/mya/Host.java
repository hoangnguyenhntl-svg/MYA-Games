/*
 * MYA Games addition to MIDPath (GPL v2, like MIDPath itself).
 */
package mya;

/*
 * The link to the menu program (j2me/midp/native/mya_host.c, inside libsdljava.so).
 * "Pipe" mode (-Dmya.pipe=1): this VM is a child process without a window; the picture goes to a
 * memory-mapped file the menu program shows, keys and touches arrive on System.in.
 */
public final class Host {

    private Host() {
    }

    private static native int npresent(int[] argb, int w, int h);

    private static native void nleave();

    /** True when the menu program started this game as its child process. */
    public static boolean pipeMode() {
        return System.getProperty("mya.pipe") != null;
    }

    /** Publishes one finished picture. False when the shared picture is not available. */
    public static boolean present(int[] argb, int w, int h) {
        return npresent(argb, w, h) == 0;
    }

    /** Ends the game process. Does not return. */
    public static void leave() {
        try {
            nleave();
        } catch (Throwable t) {
            System.out.println("[mya] leave: " + t);
        }
        System.exit(0);
    }
}
