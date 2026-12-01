public final class JavaThreadsProbe {
    private static int completed;

    private static synchronized void markCompleted() {
        completed++;
    }

    public static void main(String[] args) throws Exception {
        Thread[] workers = new Thread[4];
        for (int i = 0; i < workers.length; i++) {
            workers[i] = new Thread(new Runnable() {
                @Override
                public void run() {
                    markCompleted();
                }
            });
            workers[i].start();
        }
        for (Thread worker : workers) {
            worker.join();
        }
        if (completed != workers.length) {
            throw new AssertionError("expected four completed workers, got " + completed);
        }
        System.out.println("Java threads and monitors: " + completed);
    }
}
