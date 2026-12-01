public final class JavaTimeoutProbe {
    public static void main(String[] args) throws InterruptedException {
        System.out.println("before-java-timeout");
        System.out.flush();
        Thread.sleep(300_000);
        System.out.println("after-java-timeout");
    }
}
