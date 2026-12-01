import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

public final class JavaLoaderUnloadProbe {
    private static native int openTarget();
    private static native int closeTarget(int handle);
    private static native int targetValue(int handle);

    public static void main(String[] args) throws Exception {
        boolean dependency = args.length == 1 && args[0].equals("dependency");
        Path ready = Path.of("/tmp/java-unload.ready");
        Path release = Path.of("/tmp/java-unload.release");
        Path attempt = Path.of("/tmp/java-unload.attempt");
        Path events = Path.of("/tmp/java-unload.events");
        Path plain = Path.of("/tmp/java-unload.plain");
        Path providerReady = Path.of("/tmp/java-provider-unload.ready");
        Path providerRelease = Path.of("/tmp/java-provider-unload.release");
        Path providerEvents = Path.of("/tmp/java-provider-unload.events");
        Path providerPlain = Path.of("/tmp/java-provider-unload.plain");
        if (dependency)
            for (Path file : new Path[] {providerReady, providerRelease, providerEvents, providerPlain})
                Files.write(file, new byte[0]);
        Files.deleteIfExists(attempt);
        for (Path file : new Path[] {ready, release, events, plain}) Files.write(file, new byte[0]);
        System.load("/tmp/java-jni-unload.so.wasm");
        int original = openTarget();
        if (original <= 0 || targetValue(original) != 73) throw new AssertionError("initial target load");
        Files.write(attempt, new byte[0]);
        AtomicReference<Throwable> failure = new AtomicReference<>();
        AtomicBoolean closeReturned = new AtomicBoolean(), openReturned = new AtomicBoolean();
        int[] results = {-99, 0};
        Thread closer = new Thread(() -> {
            try { results[0] = closeTarget(original); }
            catch (Throwable error) { failure.compareAndSet(null, error); }
            finally { closeReturned.set(true); }
        }, "jni-library-closer");
        Thread opener = new Thread(() -> {
            try { results[1] = openTarget(); }
            catch (Throwable error) { failure.compareAndSet(null, error); }
            finally { openReturned.set(true); }
        }, "jni-library-opener");
        closer.start();
        try {
            long deadline = System.nanoTime() + 30_000_000_000L;
            while (Files.size(ready) == 0 && !closeReturned.get() && System.nanoTime() < deadline)
                Thread.sleep(1);
            if (Files.size(ready) != 1 || closeReturned.get())
                throw new AssertionError("destructor did not suspend: close=" + results[0] +
                        ", returned=" + closeReturned.get(), failure.get());
            opener.start();
            while (Files.size(attempt) == 0 && !openReturned.get() && System.nanoTime() < deadline)
                Thread.sleep(1);
            if (Files.size(attempt) != 1 || closeReturned.get() || openReturned.get())
                throw new AssertionError("reopen did not overlap pending teardown", failure.get());
            if (dependency) {
                Files.write(release, new byte[] {'1'});
                while (Files.size(providerReady) == 0 && !closeReturned.get() && System.nanoTime() < deadline)
                    Thread.sleep(1);
                if (Files.size(providerReady) != 1 || closeReturned.get() || openReturned.get() ||
                        !Arrays.equals(Files.readAllBytes(events), new byte[] {'D'}) ||
                        !Arrays.equals(Files.readAllBytes(plain), new byte[] {'A'}) ||
                        Files.size(providerEvents) != 0 || Files.size(providerPlain) != 0)
                    throw new AssertionError("provider unwind did not retain pending close/reopen", failure.get());
            }
        } finally {
            Files.write(release, new byte[] {'1'});
            if (dependency) Files.write(providerRelease, new byte[] {'1'});
            closer.join();
            if (opener.getState() != Thread.State.NEW) opener.join();
        }
        if (failure.get() != null || results[0] != 0 || results[1] <= 0 || results[1] == original)
            throw new AssertionError("close/reopen failed", failure.get());
        if (!Arrays.equals(Files.readAllBytes(events), new byte[] {'D'}) ||
                !Arrays.equals(Files.readAllBytes(plain), new byte[] {'A'}) ||
                targetValue(original) != -1 || targetValue(results[1]) != 73)
            throw new AssertionError("retired handle, destructor count or fresh state");
        if (closeTarget(results[1]) != 0 ||
                !Arrays.equals(Files.readAllBytes(plain), new byte[] {'A', 'A'}) ||
                !Arrays.equals(Files.readAllBytes(events), new byte[] {'D', 'D'}))
            throw new AssertionError("reloaded target did not finalize once");
        if (dependency &&
                (!Arrays.equals(Files.readAllBytes(providerEvents), new byte[] {'D', 'D'}) ||
                 !Arrays.equals(Files.readAllBytes(providerPlain), new byte[] {'A', 'A'})))
            throw new AssertionError("provider did not initialize/finalize once per load");
        System.out.println("Java resumable " + (dependency ? "dependency " : "") +
                "native unload: destructor once, concurrent reopen, stale handle rejected, fresh value 73");
    }
}
