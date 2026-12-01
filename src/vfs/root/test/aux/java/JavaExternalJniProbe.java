import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicReference;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.locks.LockSupport;

public final class JavaExternalJniProbe {
    private static native int value();
    private static native int constructorRuns();
    private static native int parentRuns();

    private static void yieldingLoad(boolean dependency) throws Exception {
        Path ready = Path.of("/tmp/java-loader-yield.ready");
        Path release = Path.of("/tmp/java-loader-yield.release");
        Files.write(Path.of("/tmp/java-loader-yield.enable"), new byte[] {1});
        Files.write(ready, new byte[0]);
        Files.write(release, new byte[0]);
        if (Files.size(ready) != 0) throw new AssertionError("readiness file not empty");
        AtomicReference<Throwable> failure = new AtomicReference<>();
        CountDownLatch attempted = new CountDownLatch(1);
        CountDownLatch completed = new CountDownLatch(2);
        String library = dependency ? "/tmp/java-dependent-jni.so.wasm" : "/tmp/java-external-jni.so.wasm";
        Runnable load = () -> {
            try {
                System.load(library);
            } catch (Throwable error) {
                failure.compareAndSet(null, error);
            } finally {
                completed.countDown();
            }
        };
        Thread owner = new Thread(load, "yielding-library-owner");
        Thread peer = new Thread(() -> { attempted.countDown(); load.run(); }, "waiting-library-peer");
        boolean observedBlocked = false;
        owner.start();
        try {
            long deadline = System.nanoTime() + 30_000_000_000L;
            while (Files.size(ready) == 0 && failure.get() == null && System.nanoTime() < deadline)
                Thread.sleep(1);
            if (Files.size(ready) != 1 || failure.get() != null)
                throw new AssertionError("native constructor did not publish readiness", failure.get());
            peer.start();
            attempted.await();
            // NativeLibraries serializes each path with a ReentrantLock.
            while (peer.getState() != Thread.State.WAITING && completed.getCount() == 2 &&
                    System.nanoTime() < deadline) Thread.sleep(1);
            observedBlocked = peer.getState() == Thread.State.WAITING &&
                    LockSupport.getBlocker(peer) != null && completed.getCount() == 2;
        } finally {
            Files.write(release, new byte[] {'1'});
            owner.join();
            if (peer.getState() != Thread.State.NEW) peer.join();
        }
        if (!observedBlocked || failure.get() != null || constructorRuns() != 1 || value() != 73)
            throw new AssertionError("yielding constructor/competing load failed", failure.get());
        if (dependency && parentRuns() != 1) throw new AssertionError("parent initialized before provider");
        System.out.println(dependency ?
                "Java yielding dependency constructor: peer blocked, provider once, parent once, JNI 73" :
                "Java yielding library constructor: peer blocked, initializer once, JNI 73");
    }

    public static void main(String[] args) throws Exception {
        if (args.length > 0 && "dependency-scope".equals(args[0])) {
            System.load("/tmp/java-scope-jni.so.wasm");
            if (value() != 73 || constructorRuns() != 1)
                throw new AssertionError("JNI dependency lookup failed");
            System.out.println("Java dependency-scoped JNI: provider method 73, constructor once");
            return;
        }
        if (args.length > 0 && ("yield".equals(args[0]) || "dependency-yield".equals(args[0]))) {
            yieldingLoad("dependency-yield".equals(args[0])); return;
        }
        CountDownLatch ready = new CountDownLatch(2);
        CountDownLatch start = new CountDownLatch(1);
        AtomicReference<Throwable> failure = new AtomicReference<>();
        Thread[] loaders = new Thread[2];
        for (int i = 0; i < loaders.length; i++) {
            loaders[i] = new Thread(() -> {
                ready.countDown();
                try {
                    start.await();
                    System.load("/tmp/java-external-jni.so.wasm");
                } catch (Throwable error) {
                    failure.compareAndSet(null, error);
                }
            }, "guest-library-loader-" + i);
            loaders[i].start();
        }
        ready.await();
        start.countDown();
        for (Thread loader : loaders) loader.join();
        if (failure.get() != null) {
            throw new AssertionError("concurrent System.load failed", failure.get());
        }
        int result = value();
        if (result != 73) {
            throw new AssertionError("external JNI returned " + result);
        }
        System.out.println("Java concurrent external guest JNI: " + result);
    }
}
