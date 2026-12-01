import java.io.InputStream;

public final class JavaResourceProbe {
    public static void main(String[] args) throws Exception {
        try (InputStream input = JavaResourceProbe.class.getResourceAsStream("/greeting.txt")) {
            if (input == null) {
                throw new AssertionError("missing /greeting.txt");
            }
            System.out.print(new String(input.readAllBytes(), java.nio.charset.StandardCharsets.UTF_8));
        }
    }
}
