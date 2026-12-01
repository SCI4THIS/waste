import java.util.concurrent.locks.LockSupport;

public final class JavaThreadLimitProbe {
    public static void main(String[] args) {
        System.out.println("before-thread-limit");
        for (int i = 0; i < 64; i++) {
            new Thread(() -> {
                while (true) LockSupport.park();
            }, "quota-worker-" + i).start();
        }
        System.out.println("after-thread-limit");
    }
}
