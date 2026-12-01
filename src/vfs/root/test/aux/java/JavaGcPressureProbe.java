import java.lang.ref.WeakReference;
import java.lang.ref.Reference;
import java.lang.ref.ReferenceQueue;

public final class JavaGcPressureProbe {
    private static WeakReference<byte[]> makeWeakReference(ReferenceQueue<byte[]> queue) {
        byte[] value = new byte[128 * 1024];
        value[0] = 73;
        return new WeakReference<>(value, queue);
    }

    public static void main(String[] args) throws InterruptedException {
        ReferenceQueue<byte[]> queue = new ReferenceQueue<>();
        WeakReference<byte[]> reclaimable = makeWeakReference(queue);
        byte[][] liveRoots = new byte[16][];
        long allocated = 0;

        for (int round = 0; round < 40; round++) {
            for (int slot = 0; slot < liveRoots.length; slot++) {
                byte[] value = new byte[128 * 1024];
                value[0] = (byte)(round + slot);
                value[value.length - 1] = (byte)(slot ^ round);
                liveRoots[slot] = value;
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
        for (int slot = 0; slot < liveRoots.length; slot++) {
            byte[] value = liveRoots[slot];
            if (value == null || value[0] != (byte)(39 + slot) ||
                    value[value.length - 1] != (byte)(slot ^ 39)) {
                throw new AssertionError("collector lost live root " + slot);
            }
        }
        System.out.println("Java GC pressure: weak reference cleared, 16 live roots preserved, " +
                allocated + " bytes allocated");
    }
}
