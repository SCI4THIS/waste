public final class JavaExternalJniFaultProbe {
    static {
        System.load("/tmp/java-external-jni-fault.so.wasm");
    }

    private static native void crash();
    private static native int fault(int mode);

    private static void causeFault(int mode) {
        int result = fault(mode);
        System.out.println("after-external-jni-fault " + result);
        throw new AssertionError("fault injection returned " + result);
    }

    public static void main(String[] args) throws Exception {
        if (args.length > 0) {
            int mode = Integer.parseInt(args[0]);
            Object lock = new Object();
            Thread peer = new Thread(() -> {
                synchronized (lock) {
                    try { lock.wait(); }
                    catch (InterruptedException exception) { throw new AssertionError(exception); }
                }
            }, "fault-parked-peer");
            peer.setDaemon(true);
            peer.start();
            long deadline = System.nanoTime() + 10_000_000_000L;
            while (peer.getState() != Thread.State.WAITING) {
                if (System.nanoTime() >= deadline) throw new AssertionError("fault peer did not park");
                Thread.sleep(1);
            }
            Runtime.getRuntime().addShutdownHook(new Thread(
                    () -> System.out.println("unexpected-fatal-shutdown-hook")));
            System.out.println("before-external-jni-fault " + mode);
            System.out.flush();
            if (mode == 5 || mode == 6) {
                Thread worker = new Thread(() -> causeFault(mode), "fault-native-stack");
                worker.start(); worker.join();
                throw new AssertionError("fault worker returned");
            }
            causeFault(mode);
        }
        System.out.println("before-external-jni-fault");
        System.out.flush();
        crash();
        System.out.println("after-external-jni-fault");
    }
}
