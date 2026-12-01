import java.awt.Font;
import java.awt.font.FontRenderContext;

public final class PlantUmlFontFallbackProbe {
    public static void main(String[] args) {
        int codePoint = 0x1f4a3;
        String symbol = new String(Character.toChars(codePoint));
        Font base = new Font("Noto Sans", Font.PLAIN, 24);
        Font fallback = new Font("Noto Sans Symbols 2", Font.PLAIN, 24);
        Font logical = new Font("SansSerif", Font.PLAIN, 24);
        FontRenderContext context = new FontRenderContext(null, false, false);

        if (base.canDisplay(codePoint)) {
            throw new AssertionError("primary Noto Sans unexpectedly contains U+1F4A3");
        }
        if (args.length != 0 && args[0].equals("host")) {
            System.out.println("Host AWT base font: U+1F4A3 missing");
            return;
        }
        if (!fallback.canDisplay(codePoint) || !logical.canDisplay(codePoint)) {
            throw new AssertionError("configured Noto Sans font fallback is unavailable");
        }
        int missingGlyph = base.createGlyphVector(context, symbol).getGlyphCode(0);
        int selectedGlyph = logical.createGlyphVector(context, symbol).getGlyphCode(0);
        if (missingGlyph != 0 || selectedGlyph == 0 || selectedGlyph == missingGlyph) {
            throw new AssertionError("logical SansSerif did not select the fallback glyph");
        }
        System.out.println("AWT font fallback: base=missing, face=present, "
                + "logical=present, glyph=selected");
    }
}
