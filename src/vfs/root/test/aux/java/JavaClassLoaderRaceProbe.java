import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicInteger;

public final class JavaClassLoaderRaceProbe {
    private static final int WORKERS = 12;
    private static final CountDownLatch ready = new CountDownLatch(WORKERS);
    private static final CountDownLatch start = new CountDownLatch(1);
    private static final CountDownLatch lookups = new CountDownLatch(WORKERS);
    private static final AtomicInteger initializations = new AtomicInteger();
    private static volatile Class<?> loadedClass;
    private static volatile Throwable failure;

    public static void initialized() {
        initializations.incrementAndGet();
        try {
            lookups.await();
            Thread.sleep(25);
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new AssertionError("class initialization was interrupted", error);
        }
    }

    private static final class Loader extends Thread {
        Loader(int index) {
            super("class-loader-racer-" + index);
        }

        @Override
        public void run() {
            try {
                ready.countDown();
                start.await();
                lookups.countDown();
                Class<?> current = Class.forName("JavaClassLoaderRaceTarget", true,
                        ClassLoader.getSystemClassLoader());
                Class<?> previous = loadedClass;
                if (previous == null) {
                    loadedClass = current;
                } else if (previous != current) {
                    throw new AssertionError("system loader returned distinct Class objects");
                }
            } catch (Throwable error) {
                failure = error;
            }
        }
    }

    public static void main(String[] args) throws InterruptedException {
        Loader[] workers = new Loader[WORKERS];
        for (int i = 0; i < workers.length; i++) {
            workers[i] = new Loader(i);
            workers[i].start();
        }
        ready.await();
        start.countDown();
        for (Loader worker : workers) worker.join();
        if (failure != null) throw new AssertionError("concurrent class loading failed", failure);
        if (loadedClass == null || initializations.get() != 1) {
            throw new AssertionError("class initializer count=" + initializations.get() +
                    ", loaded class=" + loadedClass);
        }
        System.out.println("Java class-loader race: " + WORKERS +
                " threads, initializer once");
    }
}
