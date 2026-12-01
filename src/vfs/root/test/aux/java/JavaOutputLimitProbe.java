public final class JavaOutputLimitProbe {
    public static void main(String[] args) throws java.io.IOException {
        System.out.println("before-output-limit");
        System.out.flush();
        System.out.write(new byte[1024 * 1024]);
        System.out.flush();
        System.out.println("after-output-limit");
    }
}
