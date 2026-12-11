/*
 * MYA Games addition to MIDPath (GPL v2, like MIDPath itself).
 */
package mya;

/* The link back to MYA Games (j2me/midp/native/mya_host.c, inside libsdljava.so). */
public final class Host {

    private Host() {
    }

    private static native void nleave(String host);

    /** True when MYA Games started this game (then key M goes back to its menu). */
    public static boolean hasMenu() {
        return System.getProperty("mya.host") != null;
    }

    /** Ends the game. toMenu: start MYA Games again; otherwise the app closes. Does not return. */
    public static void leave(boolean toMenu) {
        try {
            nleave(toMenu ? System.getProperty("mya.host") : null);
        } catch (Throwable t) {
            System.out.println("[mya] leave: " + t);
        }
        System.exit(0);
    }
}
