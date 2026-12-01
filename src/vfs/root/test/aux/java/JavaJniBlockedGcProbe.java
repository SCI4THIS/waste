import java.lang.ref.WeakReference;
import java.util.concurrent.atomic.AtomicReference;

public final class JavaJniBlockedGcProbe {
    private static final Object gate = new Object();
    private static boolean entered;
    private static boolean releaseCallback;

    static {
        System.load("/tmp/java-external-jni.so.wasm");
    }

    private static native int hold(byte[] localValue, byte[] globalValue);
    private static native int handles(int worker);
    private static native int nested(int worker);
    private static native int nativeParked();
    private static native void releaseNative();
    private static final Object handlesGate = new Object();
    private static final WeakReference<?>[][] handlesWeak = new WeakReference<?>[3][192];
    private static int handlesEntered;
    private static boolean handlesRelease;
    private static final IllegalStateException[] handlesErrors = new IllegalStateException[3];
    private static final int[] exceptionPaths = new int[3];
    private int nullField;

    private static void nullChecks() {
        Runnable[] operations = {
            () -> { JavaJniBlockedGcProbe value = null; int field = value.nullField; },
            () -> { JavaJniBlockedGcProbe value = null; value.nullField = 1; },
            () -> { Object value = null; value.hashCode(); },
            () -> { Runnable value = null; value.run(); },
            () -> { int[] value = null; int length = value.length; },
            () -> { int[] value = null; int element = value[0]; },
            () -> { int[] value = null; value[0] = 1; },
            () -> { Object value = null; synchronized (value) {} },
            () -> { throw (RuntimeException)null; }
        };
        int caught = 0;
        for (Runnable operation : operations) {
            try { operation.run(); }
            catch (NullPointerException expected) { caught++; }
        }
        if (caught != operations.length) throw new AssertionError("explicit Java null checks " + caught);
    }

    private static void handlesEntered(int worker, Object[] values) throws InterruptedException {
        for (int i = 0; i < values.length; i++) {
            handlesWeak[worker][i] = new WeakReference<>(values[i]);
            values[i] = null;
        }
        try {
            if (nested(worker) != worker + 1) throw new AssertionError("nested JNI callback " + worker);
            if (worker == 1) {
                if (handlesErrors[worker] == null) throw new AssertionError("missing cleared JNI exception");
                exceptionPaths[worker] = 1;
            } else if (worker == 2) throw new AssertionError("missing propagated JNI exception");
        } catch (IllegalStateException expected) {
            if (worker != 2 || expected != handlesErrors[worker])
                throw new AssertionError("JNI exception identity", expected);
            exceptionPaths[worker] = 2;
        } finally {
            handlesErrors[worker] = null;
        }
    }

    private static void handlesParked(int worker) throws InterruptedException {
        if (worker < 0 || worker >= 3) throw new AssertionError("worker identity");
        synchronized (handlesGate) {
            handlesEntered++;
            handlesGate.notifyAll();
            while (!handlesRelease) handlesGate.wait();
        }
        if (worker > 0) {
            handlesErrors[worker] = new IllegalStateException("nested JNI callback " + worker);
            throw handlesErrors[worker];
        }
    }

    private static void handleTables() throws InterruptedException {
        nullChecks();
        AtomicReference<Throwable> failure = new AtomicReference<>();
        Thread[] workers = new Thread[3];
        for (int i = 0; i < workers.length; i++) {
            final int worker = i;
            workers[i] = new Thread(() -> {
                try {
                    if (handles(worker) != 192) throw new AssertionError("JNI handle contents " + worker);
                } catch (Throwable error) {
                    failure.compareAndSet(null, error);
                    synchronized (handlesGate) { handlesGate.notifyAll(); }
                }
            }, "jni-handle-table-" + i);
            workers[i].start();
        }
        try {
            synchronized (handlesGate) {
                while (handlesEntered != workers.length && failure.get() == null) handlesGate.wait();
            }
            if (failure.get() != null) throw new AssertionError("JNI setup failed", failure.get());
            for (int attempt = 0; attempt < 4; attempt++) {
                System.gc();
                Thread.sleep(10);
            }
            for (int worker = 0; worker < workers.length; worker++) {
                for (int i = 0; i < 192; i++) {
                    boolean alive = handlesWeak[worker][i].get() != null;
                    if (alive != (i % 3 != 2))
                        throw new AssertionError("JNI handle liveness " + worker + ":" + i + "=" + alive);
                }
            }
            synchronized (handlesGate) { handlesRelease = true; handlesGate.notifyAll(); }
            while (nativeParked() != 7 && failure.get() == null) Thread.sleep(1);
            if (failure.get() != null) throw new AssertionError("JNI native parking failed", failure.get());
            for (int attempt = 0; attempt < 4; attempt++) { System.gc(); Thread.sleep(10); }
            for (int worker = 0; worker < workers.length; worker++) {
                for (int i = 0; i < 192; i++) {
                    if ((handlesWeak[worker][i].get() != null) != (i % 3 != 2))
                        throw new AssertionError("native-state JNI liveness " + worker + ":" + i);
                }
            }
        } finally {
            synchronized (handlesGate) { handlesRelease = true; handlesGate.notifyAll(); }
            releaseNative();
            for (Thread worker : workers) worker.join();
        }
        if (failure.get() != null) throw new AssertionError("JNI worker failed", failure.get());
        if (exceptionPaths[0] != 0 || exceptionPaths[1] != 1 || exceptionPaths[2] != 2)
            throw new AssertionError("JNI exception paths did not finish");
        for (int attempt = 0; attempt < 4; attempt++) { System.gc(); Thread.sleep(10); }
        for (WeakReference<?>[] row : handlesWeak)
            for (WeakReference<?> reference : row)
                if (reference.get() != null) throw new AssertionError("JNI handle leaked after native return");
        System.out.println("Java JNI handle-table GC: 3 workers, 576 objects, Java/native safepoints, exceptions and 9 null checks verified");
    }

    private static void entered() {
        synchronized (gate) {
            entered = true;
            gate.notifyAll();
            while (!releaseCallback) {
                try {
                    gate.wait();
                } catch (InterruptedException error) {
                    throw new AssertionError("JNI callback was interrupted", error);
                }
            }
        }
    }

    public static void main(String[] args) throws InterruptedException {
        if (args.length > 0 && "handles".equals(args[0])) { handleTables(); return; }
        byte[][] box = {new byte[2 * 1024 * 1024], new byte[2 * 1024 * 1024]};
        box[0][0] = 41;
        box[0][box[0].length - 1] = 79;
        box[1][0] = 29;
        box[1][box[1].length - 1] = 61;
        WeakReference<byte[]> localWeak = new WeakReference<>(box[0]);
        WeakReference<byte[]> globalWeak = new WeakReference<>(box[1]);
        WeakReference<byte[]> unrelated = new WeakReference<>(new byte[256 * 1024]);
        int[] nativeResult = {0};
        Thread nativeWorker = new Thread(
                () -> nativeResult[0] = hold(box[0], box[1]), "jni-blocked-gc");
        nativeWorker.start();

        synchronized (gate) {
            while (!entered) {
                gate.wait();
            }
        }
        box[0] = null;
        box[1] = null;
        for (int attempt = 0; attempt < 4; attempt++) {
            System.gc();
            Thread.sleep(25);
        }
        if (unrelated.get() != null) {
            throw new AssertionError("GC did not reclaim the unrelated control object");
        }
        boolean localAlive = localWeak.get() != null;
        boolean globalAlive = globalWeak.get() != null;
        if (!localAlive || !globalAlive) {
            throw new AssertionError("JNI roots during Java callback: local=" + localAlive +
                    ", global=" + globalAlive);
        }
        synchronized (gate) {
            releaseCallback = true;
            gate.notifyAll();
        }
        nativeWorker.join();
        if (nativeResult[0] != 2 * 1024 * 1024) {
            throw new AssertionError("JNI references did not retain readable arrays");
        }
        for (int attempt = 0; attempt < 4; attempt++) {
            System.gc();
            Thread.sleep(25);
        }
        if (localWeak.get() != null || globalWeak.get() != null) {
            throw new AssertionError("JNI references remained live after native return");
        }
        System.out.println("Java JNI blocked-call GC: object retained");
    }
}
