import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicReference;

public class JavaLateTlsProbe {
    private static native int open();
    private static native int close(int handle);
    private static native int read(int handle);
    private static native int write(int handle, int value);
    private static volatile int handle;

    public static void main(String[] args) throws Exception {
        System.load("/tmp/late-tls-jni.so.wasm");
        CountDownLatch ready = new CountDownLatch(2);
        CountDownLatch loaded = new CountDownLatch(1);
        CountDownLatch written = new CountDownLatch(2);
        CountDownLatch inspect = new CountDownLatch(1);
        AtomicReference<Throwable> failure = new AtomicReference<>();
        Thread[] peers = new Thread[2];
        for (int i = 0; i < peers.length; i++) {
            final int id = i;
            peers[i] = new Thread(() -> {
                ready.countDown();
                try {
                    loaded.await();
                    if (read(handle) != 41 || write(handle, 100 + id) != 0)
                        throw new AssertionError("existing peer template " + id);
                } catch (Throwable error) { failure.compareAndSet(null, error); }
                finally { written.countDown(); }
                try {
                    inspect.await();
                    if (read(handle) != 100 + id)
                        throw new AssertionError("existing peer isolation " + id);
                } catch (Throwable error) { failure.compareAndSet(null, error); }
            }, "late-tls-" + id);
            peers[i].start();
        }
        ready.await();
        handle = open();
        boolean caller = handle > 0 && read(handle) == 41 && write(handle, 87) == 0;
        loaded.countDown();
        written.await();
        caller &= read(handle) == 87;
        inspect.countDown();
        for (Thread peer : peers) peer.join();
        if (!caller || failure.get() != null)
            throw new AssertionError("late TLS initialization/isolation", failure.get());
        Thread future = new Thread(() -> {
            try {
                if (read(handle) != 41 || write(handle, 123) != 0 || read(handle) != 123)
                    throw new AssertionError("new thread template");
            } catch (Throwable error) { failure.compareAndSet(null, error); }
        });
        future.start();
        future.join();
        if (failure.get() != null || read(handle) != 87 || close(handle) != 0)
            throw new AssertionError("new thread isolation/close", failure.get());
        int retired = handle;
        handle = open();
        if (handle <= 0 || handle == retired || read(handle) != 41 || close(handle) != 0)
            throw new AssertionError("fresh reload template");
        System.out.println("Java late TLS: existing peers isolated, new thread initialized, reload reset");
    }
}
