import java.lang.ref.WeakReference;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;

public final class JavaClassLoaderUnloadProbe {
    private static final class Loader extends ClassLoader {
        Loader() { super(null); }
        Class<?> define(byte[] bytes) {
            return defineClass("JavaUnloadLibraryOwner", bytes, 0, bytes.length);
        }
    }

    // All strong owner/loader/reflection references leave the interpreted frame.
    private static WeakReference<?>[] loadOwner(byte[] bytes) throws Exception {
        Loader loader = new Loader();
        Class<?> owner = loader.define(bytes);
        if (((Integer)owner.getMethod("value").invoke(null)).intValue() != 73)
            throw new AssertionError("new loader did not receive fresh native state");
        return new WeakReference<?>[] {new WeakReference<>(loader), new WeakReference<>(owner)};
    }

    private static void collectUntil(Path file, long size) throws Exception {
        long deadline = System.nanoTime() + 60_000_000_000L;
        while (Files.size(file) < size && System.nanoTime() < deadline) {
            System.gc();
            Thread.sleep(10);
        }
        if (Files.size(file) != size) throw new AssertionError("unload did not reach " + file);
    }

    private static void requireCollected(WeakReference<?>[] references) {
        if (references[0].get() != null || references[1].get() != null)
            throw new AssertionError("native owner or its defining loader remained reachable");
    }

    private static void rejectUnadapted(byte[] bytes) throws Exception {
        try {
            loadOwner(bytes);
        } catch (Throwable error) {
            for (Throwable cause = error; cause != null; cause = cause.getCause())
                if (cause instanceof UnsatisfiedLinkError) return;
            throw new AssertionError("unexpected raw library rejection", error);
        }
        throw new AssertionError("library without compiler finalization hook was admitted");
    }

    public static void main(String[] args) throws Exception {
        Path ready = Path.of("/tmp/java-unload.ready");
        Path release = Path.of("/tmp/java-unload.release");
        Path events = Path.of("/tmp/java-unload.events");
        Path onunload = Path.of("/tmp/java-unload.onunload");
        Path plain = Path.of("/tmp/java-unload.plain");
        for (Path file : new Path[] {ready, release, events, onunload, plain}) Files.write(file, new byte[0]);
        byte[] bytes = Files.readAllBytes(Path.of("/tmp/JavaUnloadLibraryOwner.class"));
        boolean rejectedRaw = args.length > 0 && "--reject-unadapted".equals(args[0]);
        if (rejectedRaw) {
            Path target = Path.of("/tmp/java-unload-target.so.wasm");
            byte[] adapted = Files.readAllBytes(target);
            Files.write(target, Files.readAllBytes(Path.of("/tmp/java-unload-unadapted.so.wasm")));
            rejectUnadapted(bytes);
            if (Files.size(ready) != 0 || Files.size(events) != 0 || Files.size(onunload) != 0 || Files.size(plain) != 0)
                throw new AssertionError("rejected object ran lifecycle callbacks");
            Files.write(target, adapted);
        }
        WeakReference<?>[] first = loadOwner(bytes);
        try {
            collectUntil(ready, 1);
            requireCollected(first);
            if (!Arrays.equals(Files.readAllBytes(onunload), new byte[] {'U'}) || Files.size(events) != 0 || Files.size(plain) != 0)
                throw new AssertionError("JNI_OnUnload order or premature destructor completion");
        } finally {
            Files.write(release, new byte[] {'1'});
        }
        collectUntil(events, 1);
        collectUntil(plain, 1);
        Files.write(ready, new byte[0]);
        Files.write(release, new byte[0]);
        WeakReference<?>[] second = loadOwner(bytes);
        try {
            collectUntil(ready, 1);
            requireCollected(second);
            if (!Arrays.equals(Files.readAllBytes(onunload), new byte[] {'U', 'U'}) || Files.size(events) != 1 || Files.size(plain) != 1)
                throw new AssertionError("reloaded library did not suspend its own destructor");
        } finally {
            Files.write(release, new byte[] {'1'});
        }
        collectUntil(events, 2);
        collectUntil(plain, 2);
        requireCollected(second);
        if (!Arrays.equals(Files.readAllBytes(onunload), new byte[] {'U', 'U'}) ||
                !Arrays.equals(Files.readAllBytes(plain), new byte[] {'A', 'A'}) ||
                !Arrays.equals(Files.readAllBytes(events), new byte[] {'D', 'D'}))
            throw new AssertionError("duplicate or missing unload callbacks");
        System.out.println("Java class-loader unload: " + (rejectedRaw ? "unadapted rejected, " : "") +
                "two loaders collected, JNI_OnUnload twice, yielding destructors twice, reload value 73");
    }
}
