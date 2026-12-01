import java.nio.file.Files;
import java.nio.file.Path;

public final class JavaFilesProbe {
    public static void main(String[] args) throws Exception {
        Path path = Path.of("/tmp/java-files-probe.txt");
        String expected = "file I/O from Java\n";
        Files.writeString(path, expected);
        String actual = Files.readString(path);
        if (!expected.equals(actual)) {
            throw new AssertionError("file content mismatch: " + actual);
        }
        System.out.print(actual);
        Files.delete(path);
    }
}
