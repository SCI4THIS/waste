import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import net.sourceforge.plantuml.FileFormat;
import net.sourceforge.plantuml.FileFormatOption;
import net.sourceforge.plantuml.SourceStringReader;
import net.sourceforge.plantuml.core.DiagramDescription;

public final class PlantUmlSequenceProbe {
    public static void main(String[] args) throws Exception {
        String source = "@startuml\nAlice -> Bob : hello from PlantUML\n@enduml\n";
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        DiagramDescription result = new SourceStringReader(source).outputImage(
                output, new FileFormatOption(FileFormat.SVG));
        String svg = output.toString(StandardCharsets.UTF_8);
        if (result.getDescription() == null || !svg.contains("<svg")
                || !svg.contains("Alice") || !svg.contains("Bob")
                || !svg.contains("hello from PlantUML")) {
            throw new AssertionError("sequence SVG is incomplete: " + result + "\n" + svg);
        }
        System.out.print(svg);
    }
}
