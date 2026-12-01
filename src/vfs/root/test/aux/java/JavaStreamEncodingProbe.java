import java.io.BufferedReader;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FilterInputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.StringReader;
import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.Charset;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Map;
import java.util.TreeSet;
import java.util.HexFormat;
import java.security.MessageDigest;

public final class JavaStreamEncodingProbe {
    private static void require(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    private static void streamVector(Charset charset, String text) throws Exception {
        byte[] encoded = text.getBytes(charset);
        ByteArrayOutputStream target = new ByteArrayOutputStream();
        try (OutputStreamWriter writer = new OutputStreamWriter(target, charset)) {
            for (int i = 0; i < text.length(); i++) {
                writer.write(text.charAt(i));
                writer.flush();
            }
        }
        require(Arrays.equals(target.toByteArray(), encoded), "stateful split writes: " + charset);
        ByteArrayInputStream input = new ByteArrayInputStream(encoded) {
            @Override public synchronized int read(byte[] bytes, int offset, int length) {
                return super.read(bytes, offset, Math.min(length, 1));
            }
        };
        try (InputStreamReader reader = new InputStreamReader(input, charset)) {
            StringBuilder decoded = new StringBuilder();
            char[] one = new char[1]; int count;
            while ((count = reader.read(one)) != -1) decoded.append(one, 0, count);
            require(text.equals(decoded.toString()), "stateful split reads: " + charset);
        }
    }

    private static String inventory(Map<String, Charset> providers) throws Exception {
        StringBuilder records = new StringBuilder();
        for (Map.Entry<String, Charset> entry : providers.entrySet()) {
            Charset charset = entry.getValue();
            require(entry.getKey().equals(charset.name()) && Charset.forName(charset.name()).equals(charset),
                    "canonical charset lookup: " + entry.getKey());
            TreeSet<String> aliases = new TreeSet<>(charset.aliases());
            for (String alias : aliases)
                require(Charset.forName(alias).equals(charset), "charset alias: " + alias);
            records.append(charset.name()).append(':').append(String.join(",", aliases)).append(':');
            if (charset.canEncode()) {
                boolean checked = false;
                for (String sample : new String[] {"A", "日", "가", "Ω", "é", "\u02d8", "\u4e02", " ", "\u2701"}) {
                    if (!charset.newEncoder().canEncode(sample)) continue;
                    ByteBuffer encoded = charset.newEncoder().encode(CharBuffer.wrap(sample));
                    byte[] bytes = new byte[encoded.remaining()]; encoded.get(bytes);
                    String decoded = charset.newDecoder().decode(ByteBuffer.wrap(bytes)).toString();
                    if (!sample.equals(decoded)) continue;
                    records.append(Integer.toHexString(sample.codePointAt(0))).append(':')
                            .append(HexFormat.of().formatHex(bytes));
                    checked = true; break;
                }
                require(checked, "no reversible provider vector: " + charset);
            } else {
                require("A".equals(charset.newDecoder().decode(ByteBuffer.wrap(new byte[] {65})).toString()),
                        "decode-only provider: " + charset);
                records.append("decode-only:41");
            }
            records.append('\n');
        }
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256")
                .digest(records.toString().getBytes(StandardCharsets.UTF_8)));
    }

    public static void main(String[] args) throws Exception {
        ByteArrayInputStream bytes = new ByteArrayInputStream(
                new byte[] {10, 20, 30, 40, 50});
        require(bytes.available() == 5 && bytes.read() == 10, "initial read/available");
        bytes.mark(8);
        require(Arrays.equals(bytes.readNBytes(2), new byte[] {20, 30}), "readNBytes");
        require(bytes.skip(1) == 1 && bytes.read() == 50, "skip and tail");
        bytes.reset();
        require(bytes.available() == 4 && bytes.read() == 20, "mark/reset position");

        ByteArrayOutputStream encoded = new ByteArrayOutputStream();
        try (DataOutputStream output = new DataOutputStream(encoded)) {
            output.writeInt(0x12345678);
            output.writeUTF("nul:\u0000 / pair:\ud83d\ude03");
            output.writeLong(0x1020304050607080L);
        }
        try (DataInputStream input = new DataInputStream(
                new ByteArrayInputStream(encoded.toByteArray()))) {
            require(input.readInt() == 0x12345678, "data stream integer");
            require(input.readUTF().equals("nul:\u0000 / pair:\ud83d\ude03"),
                    "modified UTF round trip");
            require(input.readLong() == 0x1020304050607080L && input.read() == -1,
                    "data stream long/end");
        }

        String text = "ASCII / Ελληνικά / 😀";
        byte[] utf8 = text.getBytes(StandardCharsets.UTF_8);
        ByteArrayInputStream shortReads = new ByteArrayInputStream(utf8) {
            @Override public synchronized int read(byte[] target, int offset, int length) {
                return super.read(target, offset, Math.min(length, 2));
            }
        };
        try (InputStreamReader reader = new InputStreamReader(shortReads, StandardCharsets.UTF_8)) {
            StringBuilder decoded = new StringBuilder();
            char[] chunk = new char[3];
            int count;
            while ((count = reader.read(chunk)) != -1) decoded.append(chunk, 0, count);
            require(decoded.toString().equals(text), "incremental UTF-8 decode");
        }

        String wide = "A\u03a9\u4e2d";
        byte[] utf16 = wide.getBytes(StandardCharsets.UTF_16LE);
        require(new String(utf16, StandardCharsets.UTF_16LE).equals(wide), "UTF-16LE round trip");
        byte[] latin = "caf\u00e9".getBytes(StandardCharsets.ISO_8859_1);
        require(latin.length == 4 && (latin[3] & 255) == 0xe9 &&
                new String(latin, StandardCharsets.ISO_8859_1).equals("caf\u00e9"),
                "ISO-8859-1 round trip");

        Charset ascii = Charset.forName("US-ASCII");
        require(Arrays.equals("ASCII".getBytes(ascii),
                new byte[] {0x41, 0x53, 0x43, 0x49, 0x49}) &&
                new String(new byte[] {0x41, 0x53, 0x43, 0x49, 0x49}, ascii).equals("ASCII"),
                "US-ASCII round trip");
        Charset utf16Charset = Charset.forName("UTF-16");
        byte[] utf16Bom = wide.getBytes(utf16Charset);
        require(utf16Bom.length == 8 && (utf16Bom[0] & 255) == 0xfe &&
                (utf16Bom[1] & 255) == 0xff && new String(utf16Bom, utf16Charset).equals(wide),
                "UTF-16 BOM round trip");
        Charset latin9 = Charset.forName("ISO-8859-15");
        require(Arrays.equals("€".getBytes(latin9), new byte[] {(byte) 0xa4}) &&
                new String(new byte[] {(byte) 0xa4}, latin9).equals("€"),
                "ISO-8859-15 euro mapping");
        Charset gb18030 = Charset.forName("GB18030");
        require(Arrays.equals("中文".getBytes(gb18030),
                new byte[] {(byte) 0xd6, (byte) 0xd0, (byte) 0xce, (byte) 0xc4}) &&
                new String("中文".getBytes(gb18030), gb18030).equals("中文"),
                "GB18030 round trip");
        Charset eucJp = Charset.forName("EUC-JP");
        require(Arrays.equals("日本語".getBytes(eucJp), new byte[] {(byte) 0xc6,
                (byte) 0xfc, (byte) 0xcb, (byte) 0xdc, (byte) 0xb8, (byte) 0xec}) &&
                new String("日本語".getBytes(eucJp), eucJp).equals("日本語"),
                "EUC-JP round trip");
        Charset big5 = Charset.forName("Big5");
        require(Arrays.equals("中文".getBytes(big5),
                new byte[] {(byte) 0xa4, (byte) 0xa4, (byte) 0xa4, (byte) 0xe5}) &&
                new String("中文".getBytes(big5), big5).equals("中文"),
                "Big5 round trip");

        Charset latin2 = Charset.forName("ISO-8859-2");
        require(Arrays.equals("Łódź".getBytes(latin2),
                new byte[] {(byte) 0xa3, (byte) 0xf3, 0x64, (byte) 0xbc}) &&
                new String("Łódź".getBytes(latin2), latin2).equals("Łódź"),
                "ISO-8859-2 Central European mapping");
        Charset windows1251 = Charset.forName("windows-1251");
        require(Arrays.equals("Привет".getBytes(windows1251),
                new byte[] {(byte) 0xcf, (byte) 0xf0, (byte) 0xe8, (byte) 0xe2,
                        (byte) 0xe5, (byte) 0xf2}) &&
                new String("Привет".getBytes(windows1251), windows1251).equals("Привет"),
                "Windows-1251 Cyrillic mapping");
        Charset koi8r = Charset.forName("KOI8-R");
        require(Arrays.equals("Привет".getBytes(koi8r),
                new byte[] {(byte) 0xf0, (byte) 0xd2, (byte) 0xc9, (byte) 0xd7,
                        (byte) 0xc5, (byte) 0xd4}) &&
                new String("Привет".getBytes(koi8r), koi8r).equals("Привет"),
                "KOI8-R Cyrillic mapping");
        Charset eucKr = Charset.forName("EUC-KR");
        require(Arrays.equals("한글".getBytes(eucKr),
                new byte[] {(byte) 0xc7, (byte) 0xd1, (byte) 0xb1, (byte) 0xdb}) &&
                new String("한글".getBytes(eucKr), eucKr).equals("한글"),
                "EUC-KR Korean mapping");

        Charset gbk = Charset.forName("GBK");
        require(Arrays.equals("中文".getBytes(gbk),
                new byte[] {(byte) 0xd6, (byte) 0xd0, (byte) 0xce, (byte) 0xc4}) &&
                new String("中文".getBytes(gbk), gbk).equals("中文"), "GBK mapping");
        Charset iso2022jp = Charset.forName("ISO-2022-JP");
        byte[] iso2022 = "日本語".getBytes(iso2022jp);
        require(Arrays.equals(iso2022, new byte[] {0x1b, 0x24, 0x42, 0x46, 0x7c,
                0x4b, 0x5c, 0x38, 0x6c, 0x1b, 0x28, 0x42}) &&
                new String(iso2022, iso2022jp).equals("日本語"), "ISO-2022-JP mapping");
        Charset ebcdic = Charset.forName("IBM037");
        require(Arrays.equals("WASTE".getBytes(ebcdic),
                new byte[] {(byte) 0xe6, (byte) 0xc1, (byte) 0xe2, (byte) 0xe3,
                        (byte) 0xc5}) &&
                new String("WASTE".getBytes(ebcdic), ebcdic).equals("WASTE"),
                "IBM037 EBCDIC mapping");

        streamVector(iso2022jp, "A日本語B");
        streamVector(Charset.forName("Shift_JIS"), "A日本語B");
        streamVector(StandardCharsets.UTF_8, "A😀ΩB");
        streamVector(StandardCharsets.UTF_16, "A😀ΩB");
        boolean truncatedRead = false, truncatedWrite = false;
        try (InputStreamReader reader = new InputStreamReader(new ByteArrayInputStream(
                new byte[] {(byte)0xe2, (byte)0x82}), StandardCharsets.UTF_8.newDecoder()
                    .onMalformedInput(CodingErrorAction.REPORT))) {
            reader.read();
        } catch (java.nio.charset.MalformedInputException expected) { truncatedRead = true; }
        try (OutputStreamWriter writer = new OutputStreamWriter(new ByteArrayOutputStream(),
                StandardCharsets.UTF_8.newEncoder().onMalformedInput(CodingErrorAction.REPORT))) {
            writer.write('\ud83d');
        } catch (java.nio.charset.MalformedInputException expected) { truncatedWrite = true; }
        require(truncatedRead && truncatedWrite, "incomplete decoder/encoder input at EOF/close");

        int providerCount = 0;
        boolean providerInventory = args.length > 0 && "--provider-inventory".equals(args[0]);
        if (providerInventory) {
            Map<String, Charset> providers = Charset.availableCharsets();
            providerCount = providers.size();
            require(providerCount >= 100 &&
                    providers.get("UTF-8").equals(StandardCharsets.UTF_8) &&
                    providers.get("ISO-2022-JP").equals(iso2022jp) &&
                    Charset.forName("windows-31j").equals(Charset.forName("MS932")),
                    "charset provider inventory and aliases: " + providerCount);
            System.out.println("Java charset inventory SHA-256: " + inventory(providers));
        }

        Charset windows = Charset.forName("windows-1252");
        byte[] euro = "€".getBytes(windows);
        require(euro.length == 1 && (euro[0] & 255) == 0x80 &&
                new String(euro, windows).equals("€"), "Windows-1252 extension mapping");
        Charset shiftJis = Charset.forName("Shift_JIS");
        byte[] japanese = "日本語".getBytes(shiftJis);
        require(Arrays.equals(japanese, new byte[] {(byte) 0x93, (byte) 0xfa,
                (byte) 0x96, 0x7b, (byte) 0x8c, (byte) 0xea}) &&
                new String(japanese, shiftJis).equals("日本語"), "Shift_JIS round trip");
        boolean malformedReported = false;
        try {
            StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                    .decode(ByteBuffer.wrap(new byte[] {(byte) 0xc3, 0x28}));
        } catch (CharacterCodingException expected) {
            malformedReported = true;
        }
        require(malformedReported && "�(".equals(new String(
                new byte[] {(byte) 0xc3, 0x28}, StandardCharsets.UTF_8)),
                "decoder error and replacement actions");

        ByteArrayOutputStream writerBytes = new ByteArrayOutputStream();
        try (OutputStreamWriter writer = new OutputStreamWriter(writerBytes, StandardCharsets.UTF_8)) {
            writer.write(text);
        }
        require(Arrays.equals(writerBytes.toByteArray(), utf8), "OutputStreamWriter flush/close");

        try (BufferedReader reader = new BufferedReader(new StringReader("one\r\ntwo\nthree"))) {
            require("one".equals(reader.readLine()) && "two".equals(reader.readLine()) &&
                    "three".equals(reader.readLine()) && reader.readLine() == null,
                    "line endings and final unterminated line");
        }
        System.out.println("Java streams and encodings: mark/reset, data streams, incremental/stateful streams, UTF-8/UTF-16, ASCII, ISO-8859-1/2/15, Windows-1251/1252, KOI8-R, Shift_JIS, GBK/GB18030, EUC-JP/EUC-KR, ISO-2022-JP, Big5, IBM037 and " +
                (providerInventory ? providerCount + " charset providers passed" :
                        "charset mappings passed"));
    }
}
