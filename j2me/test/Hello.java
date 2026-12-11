// Step 1 smoke test for the CVM port: prints VM properties and exercises threads, file I/O,
// floating point and a short CPU benchmark. Java 1.4 language level (CDC Foundation).
import java.io.*;

public class Hello {
    static void p(String s) { System.out.println(s); }

    static void prop(String k) { p("  " + k + " = " + System.getProperty(k)); }

    public static void main(String[] args) throws Exception {
        p("Hello from Java on BlackBerry 10!");
        p("[props]");
        String[] keys = { "java.vm.name", "java.vm.version", "java.version", "java.vendor",
                "java.home", "java.class.path", "os.name", "os.arch", "os.version",
                "user.dir", "file.encoding", "microedition.configuration",
                "microedition.profiles" };
        for (int i = 0; i < keys.length; i++) prop(keys[i]);
        Runtime rt = Runtime.getRuntime();
        p("  memory free/total/max KB = " + rt.freeMemory() / 1024 + " / "
                + rt.totalMemory() / 1024 + " / " + rt.maxMemory() / 1024);

        // threads + synchronisation
        p("[threads]");
        final int[] counter = new int[1];
        Thread[] ts = new Thread[4];
        for (int i = 0; i < ts.length; i++) {
            ts[i] = new Thread() {
                public void run() {
                    for (int j = 0; j < 100000; j++) synchronized (counter) { counter[0]++; }
                }
            };
            ts[i].start();
        }
        for (int i = 0; i < ts.length; i++) ts[i].join();
        p("  4 threads x 100000 = " + counter[0] + (counter[0] == 400000 ? "  OK" : "  WRONG"));
        Thread.sleep(50);
        p("  sleep OK");

        // file I/O
        p("[file]");
        try {
            File f = new File("/accounts/1000/shared/misc/j2me_hello.txt");
            FileOutputStream out = new FileOutputStream(f);
            out.write("xin chao".getBytes());
            out.close();
            DataInputStream in = new DataInputStream(new FileInputStream(f));
            byte[] b = new byte[(int) f.length()];
            in.readFully(b);
            in.close();
            p("  wrote+read " + f + " -> \"" + new String(b) + "\"" + (f.delete() ? " (deleted)" : ""));
        } catch (Throwable t) {
            p("  file test failed: " + t);
        }

        // floating point / StrictMath (fdlibm)
        p("[math]");
        p("  sqrt(2) = " + Math.sqrt(2.0) + ", sin(1) = " + Math.sin(1.0) + ", 1.5f*3 = " + (1.5f * 3));

        // CPU benchmark: count primes below 200000
        p("[bench]");
        long t0 = System.currentTimeMillis();
        int primes = 0;
        for (int n = 2; n < 200000; n++) {
            boolean isP = true;
            for (int d = 2; d * d <= n; d++) if (n % d == 0) { isP = false; break; }
            if (isP) primes++;
        }
        long t1 = System.currentTimeMillis();
        p("  primes < 200000 = " + primes + " (expect 17984) in " + (t1 - t0) + " ms");

        // exceptions + strings
        try {
            Object o = null;
            o.toString();
        } catch (NullPointerException e) {
            p("[exceptions] NPE caught OK");
        }
        p("DONE");
    }
}
