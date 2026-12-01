import java.util.ArrayList;
import java.util.List;

public final class JavaMemoryLimitProbe {
    public static void main(String[] args) {
        System.out.println("before-memory-limit");
        List<byte[]> retained = new ArrayList<>();
        while (true) retained.add(new byte[1024 * 1024]);
    }
}
