import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicReference;
import java.util.concurrent.TimeUnit;

public final class JavaProcessBuilderProbe {
    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length == 1 && args[0].equals("--wait-for-child")) {
            Process child = new ProcessBuilder("/usr/bin/sleep", "120").start();
            System.out.println("Java child is running; parent is waiting");
            System.out.flush();
            child.waitFor();
            throw new AssertionError("long-running child exited before cancellation");
        }

        Process first = new ProcessBuilder("/usr/bin/echo", "child output")
                .redirectErrorStream(true)
                .start();
        Process second = new ProcessBuilder("/usr/bin/echo", "second child")
                .start();
        String output = new String(first.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        String secondOutput = new String(second.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        int status = first.waitFor();
        int secondStatus = second.waitFor();
        if (status != 0 || secondStatus != 0 || !output.equals("child output\n") ||
                !secondOutput.equals("second child\n")) {
            throw new AssertionError("child statuses=" + status + "," + secondStatus +
                    ", output=" + output + "," + secondOutput);
        }

        AtomicReference<Throwable> launchFailure = new AtomicReference<>();
        Thread[] launchers = new Thread[4];
        for (int i = 0; i < launchers.length; i++) {
            final int childIndex = i;
            launchers[i] = new Thread(() -> {
                try {
                    Process child = new ProcessBuilder("/usr/bin/echo",
                            "parallel-" + childIndex).start();
                    String childOutput = new String(child.getInputStream().readAllBytes(),
                            StandardCharsets.UTF_8);
                    int childStatus = child.waitFor();
                    if (childStatus != 0 ||
                            !childOutput.equals("parallel-" + childIndex + "\n")) {
                        throw new IOException("parallel child " + childIndex +
                                " status=" + childStatus + ", output=" + childOutput);
                    }
                } catch (Throwable error) {
                    launchFailure.compareAndSet(null, error);
                }
            }, "process-launcher-" + i);
            launchers[i].start();
        }
        for (Thread launcher : launchers) launcher.join();
        if (launchFailure.get() != null) {
            throw new AssertionError("concurrent ProcessBuilder launch failed",
                    launchFailure.get());
        }

        final int burstWaves = 2;
        final int childrenPerWave = 16;
        for (int wave = 0; wave < burstWaves; wave++) {
            Process[] burst = new Process[childrenPerWave];
            for (int i = 0; i < burst.length; i++) {
                burst[i] = new ProcessBuilder("/usr/bin/echo", "burst-" + wave + "-" + i)
                        .start();
            }
            for (int i = 0; i < burst.length; i++) {
                String expected = "burst-" + wave + "-" + i + "\n";
                String burstOutput = new String(burst[i].getInputStream().readAllBytes(),
                        StandardCharsets.UTF_8);
                int burstStatus = burst[i].waitFor();
                if (burstStatus != 0 || !burstOutput.equals(expected)) {
                    throw new AssertionError("burst wave " + wave + " child " + i +
                            " status=" + burstStatus + ", output=" + burstOutput);
                }
            }
        }

        Process input = new ProcessBuilder("/usr/bin/cat").start();
        input.getOutputStream().write("pipe input\n".getBytes(StandardCharsets.UTF_8));
        input.getOutputStream().close();
        String echoedInput = new String(input.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        if (input.waitFor() != 0 || !echoedInput.equals("pipe input\n")) {
            throw new AssertionError("stdin pipe output=" + echoedInput);
        }

        Process backpressure = new ProcessBuilder("/usr/bin/cat").start();
        byte[] payload = new byte[256 * 1024];
        for (int i = 0; i < payload.length; i++) payload[i] = (byte) (i * 31 + 7);
        AtomicReference<IOException> writeFailure = new AtomicReference<>();
        Thread writer = new Thread(() -> {
            try (OutputStream sink = backpressure.getOutputStream()) {
                sink.write(payload);
            } catch (IOException error) {
                writeFailure.set(error);
            }
        }, "process-pipe-writer");
        writer.start();
        byte[] echoedPayload = backpressure.getInputStream().readAllBytes();
        writer.join();
        int backpressureStatus = backpressure.waitFor();
        if (writeFailure.get() != null) throw writeFailure.get();
        if (backpressureStatus != 0 || !Arrays.equals(payload, echoedPayload)) {
            throw new AssertionError("backpressure child status=" + backpressureStatus +
                    ", input bytes=" + payload.length + ", output bytes=" +
                    echoedPayload.length);
        }

        Process errors = new ProcessBuilder("/usr/bin/bash", "-c",
                "echo child stderr >&2; exit 7").start();
        String errorOutput = new String(errors.getErrorStream().readAllBytes(),
                StandardCharsets.UTF_8);
        int errorStatus = errors.waitFor();
        if (errorStatus != 7 || !errorOutput.equals("child stderr\n")) {
            throw new AssertionError("stderr child status=" + errorStatus +
                    ", output=" + errorOutput);
        }

        Process timed = new ProcessBuilder("/usr/bin/sleep", "5").start();
        if (timed.waitFor(100, TimeUnit.MILLISECONDS)) {
            throw new AssertionError("sleep child exited before its timeout");
        }
        timed.destroy();
        if (!timed.waitFor(3, TimeUnit.SECONDS)) {
            timed.destroyForcibly();
            if (!timed.waitFor(3, TimeUnit.SECONDS)) {
                throw new AssertionError("terminated child was not reaped");
            }
            throw new AssertionError("destroy did not terminate the child");
        }

        Process forced = new ProcessBuilder("/usr/bin/sleep", "5").start();
        if (forced.waitFor(100, TimeUnit.MILLISECONDS)) {
            throw new AssertionError("force-kill child exited before its timeout");
        }
        forced.destroyForcibly();
        if (!forced.waitFor(3, TimeUnit.SECONDS) || forced.exitValue() == 0) {
            throw new AssertionError("forced termination did not exit and reap child");
        }

        System.out.print("Java ProcessBuilder and pipe: " + output);
    }
}
