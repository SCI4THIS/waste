import java.io.IOException;
import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.AtomicReference;
import java.util.concurrent.TimeUnit;

public final class JavaGraphvizProcessProbe {
    public static void main(String[] args) throws IOException, InterruptedException {
        // Exercise a real layout child with enough input and combined SVG/
        // diagnostic output to exceed pipe capacity. Feed stdin while draining
        // the merged output so neither side can deadlock on a full pipe.
        final int graphNodes = 512;
        ByteArrayOutputStream graph = new ByteArrayOutputStream();
        graph.write("digraph stress {\n".getBytes(StandardCharsets.UTF_8));
        for (int i = 0; i < graphNodes; i++) {
            graph.write(("n" + i + " [label=\"Graphviz child node " + i + "\"];\n")
                    .getBytes(StandardCharsets.UTF_8));
        }
        graph.write("}\n".getBytes(StandardCharsets.UTF_8));
        if (graph.size() >= 64 * 1024) {
            throw new AssertionError("test graph must fit in the guest stdin pipe");
        }
        Process large = new ProcessBuilder("/usr/bin/dot", "-v", "-Tsvg").start();
        AtomicReference<Throwable> failure = new AtomicReference<>();
        AtomicReference<byte[]> svgBytes = new AtomicReference<>();
        AtomicReference<byte[]> errorBytes = new AtomicReference<>();
        large.getOutputStream().write(graph.toByteArray());
        large.getOutputStream().close();
        Thread outputReader = new Thread(() -> {
            try {
                svgBytes.set(large.getInputStream().readAllBytes());
            } catch (Throwable error) {
                failure.compareAndSet(null, error);
            }
        }, "graphviz-svg-reader");
        Thread errorReader = new Thread(() -> {
            try {
                errorBytes.set(large.getErrorStream().readAllBytes());
            } catch (Throwable error) {
                failure.compareAndSet(null, error);
            }
        }, "graphviz-stderr-reader");
        outputReader.start();
        errorReader.start();
        if (!large.waitFor(15, TimeUnit.SECONDS)) {
            large.destroyForcibly();
            large.waitFor(3, TimeUnit.SECONDS);
            throw new AssertionError("large Graphviz child exceeded its deadline");
        }
        outputReader.join();
        errorReader.join();
        byte[] largeSvgBytes = svgBytes.get();
        byte[] largeErrorBytes = errorBytes.get();
        String largeSvg = largeSvgBytes == null ? "" :
                new String(largeSvgBytes, StandardCharsets.UTF_8);
        String largeErrors = largeErrorBytes == null ? "" :
                new String(largeErrorBytes, StandardCharsets.UTF_8);
        if (failure.get() != null) {
            throw new AssertionError("large Graphviz pipe failed", failure.get());
        }
        if (large.exitValue() != 0 || largeSvgBytes == null ||
                largeSvgBytes.length < 64 * 1024 ||
                !largeSvg.contains("Graphviz child node 0") ||
                !largeSvg.contains("Graphviz child node 511") ||
                !largeSvg.contains("</svg>") || !largeSvg.startsWith("<?xml") ||
                largeErrorBytes == null || largeErrorBytes.length < 64 * 1024 ||
                !largeErrors.contains("network simplex:")) {
            throw new AssertionError("large Graphviz child status=" + large.exitValue() +
                    ", SVG bytes=" + (largeSvgBytes == null ? -1 : largeSvgBytes.length) +
                    ", stderr bytes=" + (largeErrorBytes == null ? -1 : largeErrorBytes.length) +
                    ", output prefix=" + largeSvg.substring(0, Math.min(200, largeSvg.length())));
        }
        System.out.println("Java Graphviz pipe: large graph " + graphNodes + " nodes, " +
                largeSvgBytes.length + " SVG bytes, " + largeErrorBytes.length + " stderr bytes");
    }
}
