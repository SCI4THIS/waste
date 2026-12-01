import java.util.List;
import java.util.function.Function;
import java.util.stream.Collectors;

public final class JavaLambdaProbe {
    public static void main(String[] args) {
        Function<String, String> trim = String::trim;
        String result = List.of("  waste", "java  ").stream()
                .map(trim)
                .collect(Collectors.joining("/"));
        if (!"waste/java".equals(result)) {
            throw new AssertionError("unexpected lambda/stream result: " + result);
        }
        System.out.println("Java lambda and streams: " + result);
    }
}
