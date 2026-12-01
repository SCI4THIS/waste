import java.io.FileOutputStream;
import java.util.ArrayList;

public final class JavaHostFailureProbe {
    private static volatile long checksum;

    public static void main(String[] args) throws Exception {
        String mode = args[0];
        System.out.println("before-host-failure " + mode);
        System.out.flush();
        switch (mode) {
            case "filesystem":
                try (FileOutputStream output = new FileOutputStream("/tmp/java-quota-file")) {
                    byte[] block = new byte[65536];
                    while (true) output.write(block);
                }
            case "instructions":
                long value = 1;
                while (true) {
                    value = value * 2862933555777941757L + 3037000493L;
                    checksum = value;
                }
            case "processes":
                Process child = new ProcessBuilder("/usr/bin/echo", "quota-child").start();
                child.waitFor();
                break;
            case "heap-oom":
                ArrayList<byte[]> retained = new ArrayList<>();
                try {
                    while (true) retained.add(new byte[512 * 1024]);
                } catch (OutOfMemoryError expected) {
                    retained.clear();
                }
                System.gc();
                byte[] after = new byte[65536];
                after[0] = 73; after[after.length - 1] = 74;
                if (after[0] != 73 || after[after.length - 1] != 74)
                    throw new AssertionError("allocation after Java heap exhaustion");
                System.out.println("recovered-java-heap");
                break;
            default:
                throw new AssertionError("unknown failure mode " + mode);
        }
        System.out.println("after-host-failure " + mode);
    }
}
