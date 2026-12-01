import java.lang.ref.WeakReference;
import java.lang.ref.Reference;
import java.lang.ref.ReferenceQueue;

public final class JavaGcThreadProbe {
    private static final Object gate = new Object();
    private static int ready;
    private static boolean release;
    private static int completed;
    private static volatile boolean failed;
    private static volatile boolean runnableReady;
    private static volatile boolean releaseRunnable;
    private static volatile boolean releaseSleeper;

    private static synchronized void completeOne() {
        completed++;
    }

    private static final class Worker extends Thread {
        private final int id;

        Worker(int id) {
            super("gc-root-worker-" + id);
            this.id = id;
        }

        @Override
        public void run() {
            byte[] liveRoot = new byte[1024 * 1024];
            liveRoot[0] = (byte)(id + 31);
            liveRoot[liveRoot.length - 1] = (byte)(id ^ 93);
            synchronized (gate) {
                ready++;
                gate.notifyAll();
                while (!release) {
                    try {
                        gate.wait();
                    } catch (InterruptedException error) {
                        failed = true;
                        return;
                    }
                }
            }
            if (liveRoot[0] != (byte)(id + 31) ||
                    liveRoot[liveRoot.length - 1] != (byte)(id ^ 93)) {
                failed = true;
            }
            completeOne();
        }
    }

    private static final class SleepWorker extends Thread {
        SleepWorker() {
            super("gc-root-sleep-worker");
        }

        @Override
        public void run() {
            byte[] liveRoot = new byte[1024 * 1024];
            liveRoot[0] = 117;
            liveRoot[liveRoot.length - 1] = 91;
            while (!releaseSleeper) {
                try {
                    Thread.sleep(10);
                } catch (InterruptedException error) {
                    failed = true;
                    return;
                }
            }
            if (liveRoot[0] != 117 || liveRoot[liveRoot.length - 1] != 91) {
                failed = true;
            }
            completeOne();
        }
    }

    private static final class RunnableWorker extends Thread {
        RunnableWorker() {
            super("gc-root-runnable-worker");
        }

        @Override
        public void run() {
            byte[] liveRoot = new byte[1024 * 1024];
            liveRoot[0] = 83;
            liveRoot[liveRoot.length - 1] = 109;
            int work = 0;
            runnableReady = true;
            while (!releaseRunnable) {
                work++;
                if ((work & 0x3fff) == 0 &&
                        (liveRoot[0] != 83 || liveRoot[liveRoot.length - 1] != 109)) {
                    failed = true;
                }
            }
            if (work == 0 || liveRoot[0] != 83 || liveRoot[liveRoot.length - 1] != 109) {
                failed = true;
            }
            completeOne();
        }
    }

    private static WeakReference<byte[]> makeWeakReference(ReferenceQueue<byte[]> queue) {
        return new WeakReference<>(new byte[128 * 1024], queue);
    }

    public static void main(String[] args) throws InterruptedException {
        Thread[] workers = new Thread[4];
        for (int id = 0; id < workers.length; id++) {
            workers[id] = new Worker(id);
            workers[id].start();
        }
        Thread sleepWorker = new SleepWorker();
        sleepWorker.start();
        Thread runnableWorker = new RunnableWorker();
        runnableWorker.start();
        synchronized (gate) {
            while (ready != workers.length) {
                gate.wait();
            }
        }
        while (sleepWorker.getState() != Thread.State.TIMED_WAITING) {
            Thread.yield();
        }
        while (!runnableReady) {
            Thread.yield();
        }

        ReferenceQueue<byte[]> queue = new ReferenceQueue<>();
        WeakReference<byte[]> reclaimable = makeWeakReference(queue);
        long allocated = 0;
        for (int round = 0; round < 40; round++) {
            for (int slot = 0; slot < 16; slot++) {
                byte[] value = new byte[128 * 1024];
                value[0] = (byte)(round + slot);
                allocated += value.length;
            }
            if ((round & 3) == 3) {
                System.gc();
            }
        }
        for (int attempt = 0; attempt < 4 && reclaimable.get() != null; attempt++) {
            System.gc();
        }
        if (reclaimable.get() != null) {
            throw new AssertionError("explicit collection did not clear weak reference");
        }
        Reference<? extends byte[]> enqueued = queue.remove(5000);
        if (enqueued != reclaimable) {
            throw new AssertionError("reference handler did not enqueue the collected weak reference");
        }

        releaseRunnable = true;
        runnableWorker.join();
        synchronized (gate) {
            release = true;
            gate.notifyAll();
        }
        releaseSleeper = true;
        for (Thread worker : workers) {
            worker.join();
        }
        sleepWorker.join();
        if (failed || completed != workers.length + 2) {
            throw new AssertionError("a parked, runnable or sleeping worker lost its root or failed to resume");
        }
        System.out.println("Java GC safepoint: 4 parked roots, runnable root and sleeping VM-transition root preserved, " +
                allocated + " bytes allocated");
    }
}
