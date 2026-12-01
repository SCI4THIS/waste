import java.lang.reflect.Method;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.locks.LockSupport;

public final class JavaThreadSemanticsProbe {
    private static final Object monitor = new Object();
    private static volatile int publication;
    private static volatile boolean monitorReady;
    private static volatile boolean releaseMonitor;
    private static volatile boolean parkReady;
    private static volatile boolean parkReturned;
    private static volatile boolean sleepInterrupted;
    private static volatile boolean failed;
    private static int completed;
    private static int recursiveDepth;
    private static final AtomicInteger atomicPublication = new AtomicInteger();

    private static StackTraceElement[] stackTraceLeaf() {
        return new Throwable().getStackTrace();
    }

    private static StackTraceElement[] stackTraceMiddle() {
        return stackTraceLeaf();
    }

    private static StackTraceElement[] stackTraceTop() {
        return stackTraceMiddle();
    }

    private static int frameIndex(StackTraceElement[] trace, String className,
                                  String methodName) {
        for (int i = 0; i < trace.length; i++) {
            if (className.equals(trace[i].getClassName()) &&
                    methodName.equals(trace[i].getMethodName())) return i;
        }
        return -1;
    }

    private static synchronized void completeOne() {
        completed++;
    }

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static void recurse() {
        recursiveDepth++;
        recurse();
    }

    private static void waitForState(Thread thread, Thread.State expected)
            throws InterruptedException {
        for (int attempt = 0; attempt < 100000; attempt++) {
            if (thread.getState() == expected) {
                return;
            }
            Thread.yield();
        }
        throw new AssertionError(thread.getName() + " did not enter " + expected +
                "; state=" + thread.getState());
    }

    private static final class MonitorWorker extends Thread {
        MonitorWorker() {
            super("java-monitor-worker");
        }

        @Override
        public void run() {
            synchronized (monitor) {
                monitorReady = true;
                monitor.notifyAll();
                while (!releaseMonitor) {
                    try {
                        monitor.wait();
                    } catch (InterruptedException error) {
                        failed = true;
                        return;
                    }
                }
            }
            if (publication != 77) {
                failed = true;
            }
            atomicPublication.incrementAndGet();
            completeOne();
        }
    }

    private static final class Parker extends Thread {
        Parker() {
            super("java-parker");
        }

        @Override
        public void run() {
            parkReady = true;
            LockSupport.park();
            if (publication != 77) {
                failed = true;
            }
            parkReturned = true;
            atomicPublication.incrementAndGet();
            completeOne();
        }
    }

    private static final class InterruptibleSleeper extends Thread {
        InterruptibleSleeper() {
            super("java-interruptible-sleeper");
        }

        @Override
        public void run() {
            try {
                Thread.sleep(60000);
                failed = true;
            } catch (InterruptedException expected) {
                sleepInterrupted = !Thread.currentThread().isInterrupted();
            }
        }
    }

    public static void main(String[] args) throws Exception {
        MonitorWorker monitorWorker = new MonitorWorker();
        Parker parker = new Parker();
        InterruptibleSleeper sleeper = new InterruptibleSleeper();
        monitorWorker.start();
        parker.start();
        sleeper.start();

        synchronized (monitor) {
            while (!monitorReady) {
                monitor.wait();
            }
        }
        while (!parkReady) {
            Thread.yield();
        }
        waitForState(parker, Thread.State.WAITING);
        waitForState(sleeper, Thread.State.TIMED_WAITING);

        StackTraceElement[] currentTrace = stackTraceTop();
        int leaf = frameIndex(currentTrace, JavaThreadSemanticsProbe.class.getName(),
                "stackTraceLeaf");
        int middle = frameIndex(currentTrace, JavaThreadSemanticsProbe.class.getName(),
                "stackTraceMiddle");
        int top = frameIndex(currentTrace, JavaThreadSemanticsProbe.class.getName(),
                "stackTraceTop");
        int main = frameIndex(currentTrace, JavaThreadSemanticsProbe.class.getName(), "main");
        require(leaf >= 0 && leaf < middle && middle < top && top < main,
                "Throwable stack walk lost or reordered interpreted frames");
        require("JavaThreadSemanticsProbe.java".equals(currentTrace[leaf].getFileName()) &&
                currentTrace[leaf].getLineNumber() > 0,
                "interpreted frame source location is missing");
        StackTraceElement[] parkedMonitorTrace = monitorWorker.getStackTrace();
        require(frameIndex(parkedMonitorTrace,
                JavaThreadSemanticsProbe.MonitorWorker.class.getName(), "run") >= 0,
                "stack walk missed a Java thread parked in Object.wait");
        StackTraceElement[] parkedThreadTrace = parker.getStackTrace();
        require(frameIndex(parkedThreadTrace, JavaThreadSemanticsProbe.Parker.class.getName(),
                "run") >= 0,
                "stack walk missed a Java thread parked in LockSupport.park");

        publication = 77;
        synchronized (monitor) {
            releaseMonitor = true;
            monitor.notifyAll();
        }
        LockSupport.unpark(parker);
        sleeper.interrupt();

        monitorWorker.join();
        parker.join();
        sleeper.join();
        require(!failed, "worker failed during wait, publication or park");
        require(parkReturned, "unpark did not release the parked thread");
        require(sleepInterrupted, "sleep interruption did not clear interrupt status");
        require(completed == 2, "worker completions were not published");
        require(atomicPublication.get() == 2, "atomic publication count is incorrect");

        boolean stackOverflowCaught = false;
        try {
            recurse();
        } catch (StackOverflowError expected) {
            stackOverflowCaught = recursiveDepth > 0;
        }
        require(stackOverflowCaught, "Java stack overflow was not delivered as an Error");

        String exception = "missing";
        try {
            throw new IllegalArgumentException("expected");
        } catch (IllegalArgumentException expected) {
            exception = expected.getMessage();
        }
        Method length = String.class.getMethod("length");
        Object reflectedLength = length.invoke("waste");
        require("expected".equals(exception), "Java exception handling failed");
        require(Integer.valueOf(5).equals(reflectedLength), "reflection invocation failed");
        System.out.println("Java thread semantics: wait/notify, volatile/atomic publication, " +
                "park/unpark, interruption, interpreted stack walking, stack overflow, " +
                "exceptions and reflection passed");
    }
}
