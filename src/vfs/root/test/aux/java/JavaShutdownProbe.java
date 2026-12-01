public final class JavaShutdownProbe {
    public static void main(String[] args) {
        if (args.length != 1) throw new IllegalArgumentException("expected one shutdown mode");
        switch (args[0]) {
            case "exit":
                Runtime.getRuntime().addShutdownHook(new Thread(() -> {
                    System.out.println("shutdown-hook");
                    System.out.flush();
                }, "shutdown-probe-hook"));
                System.out.println("main-before-exit");
                System.out.flush();
                System.exit(23);
                return;
            case "halt":
                Runtime.getRuntime().addShutdownHook(new Thread(() -> {
                    System.out.println("unexpected-shutdown-hook");
                    System.out.flush();
                }, "halt-probe-hook"));
                System.out.println("main-before-halt");
                System.out.flush();
                Runtime.getRuntime().halt(29);
                return;
            case "uncaught":
                throw new IllegalStateException("expected-uncaught-java-probe");
            default:
                throw new IllegalArgumentException("unknown shutdown mode: " + args[0]);
        }
    }
}
