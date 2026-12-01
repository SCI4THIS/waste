import java.io.InputStream;
import java.io.File;
import java.io.FileInputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashSet;
import java.util.Set;
import java.util.jar.Attributes;
import java.util.jar.JarEntry;
import java.util.jar.JarFile;
import java.util.jar.JarInputStream;
import java.util.jar.Manifest;
import java.util.stream.Stream;
import java.nio.charset.Charset;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

public final class JavaArchiveProbe {
    private static void require(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    private static String contents(InputStream input) throws Exception {
        try (input) {
            return new String(input.readAllBytes(), StandardCharsets.UTF_8);
        }
    }

    private static void checkUnicodeExtra(String path) throws Exception {
        try (java.util.zip.ZipFile zip = new java.util.zip.ZipFile(new File(path))) {
            java.util.zip.ZipEntry legacy = zip.getEntry("legacy.txt");
            require(legacy != null && zip.getEntry("π.txt") == null,
                    "Info-ZIP Unicode path extra does not override header name");
            byte[] extra = legacy.getExtra();
            require(extra != null && extra.length == 34 &&
                    (extra[0] & 0xff) == 0x75 && (extra[1] & 0xff) == 0x70 &&
                    (extra[15] & 0xff) == 0x75 && (extra[16] & 0xff) == 0x63 &&
                    legacy.getComment() == null,
                    "Info-ZIP Unicode path/comment extras remain raw and unselected");
        }
    }

    private static void writeArchive(Path path, String charsetName, String prefix) throws Exception {
        Charset charset = Charset.forName(charsetName);
        byte[] payload = "café 日本語 Привет 😀\n".repeat(128).getBytes(StandardCharsets.UTF_16LE);
        CRC32 crc = new CRC32(); crc.update(payload);
        try {
            try (ZipOutputStream output = new ZipOutputStream(Files.newOutputStream(path), charset)) {
                output.setComment(prefix + " archive");
                output.setLevel(9);
                for (int method : new int[] {ZipEntry.STORED, ZipEntry.DEFLATED}) {
                    ZipEntry entry = new ZipEntry(prefix + "/" + method + ".txt");
                    entry.setMethod(method);
                    entry.setComment(prefix + " entry");
                    if (method == ZipEntry.STORED) {
                        entry.setSize(payload.length); entry.setCompressedSize(payload.length);
                        entry.setCrc(crc.getValue());
                    }
                    output.putNextEntry(entry);
                    for (int offset = 0; offset < payload.length; offset += 257)
                        output.write(payload, offset, Math.min(257, payload.length - offset));
                    output.closeEntry();
                }
            }
            try (ZipFile zip = new ZipFile(path.toFile(), charset)) {
                require((prefix + " archive").equals(zip.getComment()), "encoded archive comment");
                for (int method : new int[] {ZipEntry.STORED, ZipEntry.DEFLATED}) {
                    ZipEntry entry = zip.getEntry(prefix + "/" + method + ".txt");
                    require(entry != null && entry.getMethod() == method && entry.getSize() == payload.length &&
                            entry.getCrc() == crc.getValue() && (prefix + " entry").equals(entry.getComment()),
                            "encoded name/comment and CRC: " + charsetName);
                    try (InputStream input = zip.getInputStream(entry)) {
                        require(Arrays.equals(payload, input.readAllBytes()), "written entry payload: " + charsetName);
                    }
                }
            }
            try (ZipInputStream input = new ZipInputStream(Files.newInputStream(path), charset)) {
                int entries = 0;
                ZipEntry entry;
                while ((entry = input.getNextEntry()) != null) {
                    require(entry.getName().equals(prefix + "/" + entry.getMethod() + ".txt") &&
                            Arrays.equals(payload, input.readAllBytes()), "streamed encoded ZIP: " + charsetName);
                    require(entry.getCrc() == crc.getValue(), "streamed CRC: " + charsetName);
                    entries++;
                }
                require(entries == 2, "written entry count");
            }
            if (charset.equals(StandardCharsets.UTF_8)) {
                try (ZipFile zip = new ZipFile(path.toFile(), Charset.forName("IBM437"))) {
                    require(zip.getEntry(prefix + "/0.txt") != null,
                            "UTF-8 entry flag overrides explicit legacy filename charset");
                }
            }
        } finally { Files.deleteIfExists(path); }
    }

    private static void archiveContents(String[] args) throws Exception {
        try (JarFile jar = new JarFile(new File(args[0]), true, java.util.zip.ZipFile.OPEN_READ,
                Runtime.Version.parse("21"))) {
            require("WASTE archive comment".equals(jar.getComment()),
                    "ZIP archive comment");
            Manifest manifest = jar.getManifest();
            require(manifest != null, "manifest missing");
            Attributes attributes = manifest.getMainAttributes();
            require("1.0".equals(attributes.getValue(Attributes.Name.MANIFEST_VERSION)) &&
                    "JavaArchiveProbe".equals(attributes.getValue("Main-Class")) &&
                    "WASTE archive acceptance".equals(attributes.getValue("X-Probe")),
                    "manifest attributes");

            JarEntry stored = jar.getJarEntry("stored.txt");
            JarEntry deflated = jar.getJarEntry("compressed/greek.txt");
            JarEntry unicode = jar.getJarEntry("unicode/π.txt");
            JarEntry directory = jar.getJarEntry("compressed/");
            require(stored != null && stored.getMethod() == JarEntry.STORED &&
                    stored.getSize() == 15 &&
                    "stored entry comment".equals(stored.getComment()),
                    "stored entry metadata and comment");
            require(deflated != null && deflated.getMethod() == JarEntry.DEFLATED &&
                    deflated.getCompressedSize() >= 0, "deflated entry metadata");
            require(unicode != null, "UTF-8 entry name");
            require("stored payload\n".equals(contents(jar.getInputStream(stored))),
                    "stored entry contents");
            require("γειά σου κόσμε\n".equals(contents(jar.getInputStream(deflated))),
                    "deflated UTF-8 entry contents");
            require("Unicode path\n".equals(contents(jar.getInputStream(unicode))),
                    "Unicode path contents");
            require(directory != null && directory.isDirectory(), "directory entry");
            require(stored.getAttributes() != null &&
                    "stored-section".equals(stored.getAttributes().getValue("X-Entry")),
                    "per-entry manifest attributes");
            JarEntry versioned = jar.getJarEntry("versioned.txt");
            require(versioned != null &&
                    "META-INF/versions/21/versioned.txt".equals(versioned.getRealName()) &&
                    "version 21\n".equals(contents(jar.getInputStream(versioned))),
                    "multi-release entry selection");
        }

        Set<String> streamed = new HashSet<>();
        try (JarInputStream input = new JarInputStream(
                new java.io.FileInputStream(args[0]), true)) {
            require(input.getManifest() != null, "stream manifest missing");
            JarEntry entry;
            while ((entry = input.getNextJarEntry()) != null) {
                if (!entry.isDirectory()) {
                    String text = new String(input.readAllBytes(), StandardCharsets.UTF_8);
                    require(!text.isEmpty(), "empty streamed entry " + entry.getName());
                    streamed.add(entry.getName());
                }
            }
        }
        require(streamed.contains("stored.txt") && streamed.contains("compressed/greek.txt") &&
                streamed.contains("unicode/π.txt") && streamed.contains("versioned.txt") &&
                streamed.contains("META-INF/versions/9/versioned.txt") &&
                streamed.contains("META-INF/versions/21/versioned.txt") && streamed.size() == 6,
                "sequential archive entry enumeration: " + streamed);
        try (JarInputStream input = new JarInputStream(new FileInputStream(args[1]), false)) {
            JarEntry entry = input.getNextJarEntry();
            require(entry != null && "descriptor.txt".equals(entry.getName()) &&
                    "streamed with data descriptor\n".equals(contents(input)),
                    "deflated ZIP data descriptor");
        }
    }

    private static void signedFile(String[] args) throws Exception {
        try (JarFile signed = new JarFile(new File(args[2]), true)) {
            JarEntry entry = signed.getJarEntry("stored.txt");
            require(entry != null && "stored payload\n".equals(
                    contents(signed.getInputStream(entry))) && entry.getCodeSigners() != null &&
                    entry.getCodeSigners().length == 1,
                    "signed-entry digest and signer verification");
        }
    }

    private static void signedStream(String[] args) throws Exception {
        boolean signedStreamVerified = false;
        try (JarInputStream signed = new JarInputStream(
                new FileInputStream(args[2]), true)) {
            JarEntry entry;
            while ((entry = signed.getNextJarEntry()) != null) {
                signed.readAllBytes();
                if ("stored.txt".equals(entry.getName()))
                    signedStreamVerified = entry.getCodeSigners() != null &&
                            entry.getCodeSigners().length == 1;
            }
        }
        require(signedStreamVerified,
                "signed JarInputStream digest and signer verification");
    }

    private static void archiveEdges(String[] args) throws Exception {
        try (java.util.zip.ZipFile cp437 = new java.util.zip.ZipFile(
                new File(args[3]), java.nio.charset.Charset.forName("IBM437"))) {
            java.util.zip.ZipEntry entry = cp437.getEntry("é.txt");
            require(entry != null && "CP437 entry name\n".equals(
                    contents(cp437.getInputStream(entry))), "explicit CP437 ZIP name decoding");
        }
        boolean defaultRejectedLegacyName = false;
        try (java.util.zip.ZipFile ignored = new java.util.zip.ZipFile(new File(args[3]))) {
            // The no-charset constructor uses UTF-8 and must reject this malformed name.
        } catch (java.util.zip.ZipException expected) {
            defaultRejectedLegacyName = true;
        }
        require(defaultRejectedLegacyName, "default UTF-8 rejects legacy ZIP name");
        try (JarFile zip64 = new JarFile(new File(args[4]), true,
                java.util.zip.ZipFile.OPEN_READ, Runtime.Version.parse("21"))) {
            JarEntry entry = zip64.getJarEntry("compressed/greek.txt");
            require(entry != null && "γειά σου κόσμε\n".equals(
                    contents(zip64.getInputStream(entry))), "ZIP64 central directory");
        }
        boolean corruptCrcRejected = false;
        try (java.util.zip.ZipInputStream corrupt =
                new java.util.zip.ZipInputStream(new FileInputStream(args[5]))) {
            java.util.zip.ZipEntry entry;
            while ((entry = corrupt.getNextEntry()) != null) {
                if ("stored.txt".equals(entry.getName())) {
                    corrupt.readAllBytes();
                    break;
                }
            }
        } catch (java.util.zip.ZipException expected) {
            corruptCrcRejected = true;
        }
        require(corruptCrcRejected, "ZipInputStream corrupt stored-entry CRC rejection");
        boolean corruptDescriptorRejected = false;
        try (java.util.zip.ZipInputStream corruptDescriptor =
                new java.util.zip.ZipInputStream(new FileInputStream(args[6]))) {
            java.util.zip.ZipEntry entry = corruptDescriptor.getNextEntry();
            if (entry != null) corruptDescriptor.readAllBytes();
        } catch (java.util.zip.ZipException expected) {
            corruptDescriptorRejected = true;
        }
        require(corruptDescriptorRejected,
                "ZipInputStream corrupt data-descriptor CRC rejection");
        checkUnicodeExtra(args[7]);
        checkUnicodeExtra(args[8]);
    }

    private static void tamperedSignature(String[] args) throws Exception {
        boolean tamperedSignatureRejected = false;
        try (JarFile tampered = new JarFile(new File(args[9]), true)) {
            contents(tampered.getInputStream(tampered.getJarEntry("stored.txt")));
        } catch (SecurityException expected) { tamperedSignatureRejected = true; }
        require(tamperedSignatureRejected, "tampered signed-entry digest rejection");
    }

    private static void writtenArchives(String[] args) throws Exception {
        Path generated = Path.of(args[0]).resolveSibling("JavaArchiveGenerated.zip");
        writeArchive(generated, "UTF-8", "π😀");
        writeArchive(generated, "Shift_JIS", "日本語");
        writeArchive(generated, "windows-1251", "Привет");
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 10 || args.length == 11, "archive path arguments");
        String section = args.length == 11 ? args[10] : "all";
        require(Set.of("all", "archives", "signed-file", "signed-stream", "tampered").contains(section),
                "unknown archive section");
        if (section.equals("all") || section.equals("archives")) {
            archiveContents(args); archiveEdges(args); writtenArchives(args);
        }
        if (section.equals("all") || section.equals("signed-file")) signedFile(args);
        if (section.equals("all") || section.equals("signed-stream")) signedStream(args);
        if (section.equals("all") || section.equals("tampered")) tamperedSignature(args);
        if (!section.equals("all")) {
            System.out.println("Java JAR section: " + section + " passed");
            return;
        }
        System.out.println("Java JAR streams: manifest sections, stored/deflated entries, CRC, " +
                "corrupt-CRC rejection, data descriptors, corrupt-descriptor rejection, " +
                "UTF-8 names, multi-release selection, " +
                "JarFile/JarInputStream signature verification, archive/entry comments, " +
                "directory, explicit CP437 names, default UTF-8 rejection, ZIP64 central " +
                "directory, ignored Info-ZIP Unicode path/comment extras, tampered signatures and " +
                "Java-written UTF-8/Shift_JIS/windows-1251 names/comments with UTF-16 payloads passed");
    }
}
