import java.nio.ByteBuffer;
import java.nio.MappedByteBuffer;
import java.nio.ReadOnlyBufferException;
import java.nio.channels.FileChannel;
import java.nio.channels.NonWritableChannelException;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;

public final class JavaMappedBufferProbe {
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    private static int readByte(FileChannel channel, long offset) throws Exception {
        ByteBuffer byteBuffer = ByteBuffer.allocate(1);
        check(channel.read(byteBuffer, offset) == 1, "positional byte read");
        return byteBuffer.get(0) & 255;
    }

    public static void main(String[] args) throws Exception {
        final int page = 65536;
        Path path = Path.of("/tmp/java-mapped-buffer.dat");
        MappedByteBuffer shared;
        MappedByteBuffer readonly;
        MappedByteBuffer privateCopy;
        try (FileChannel channel = FileChannel.open(path, StandardOpenOption.CREATE,
                StandardOpenOption.TRUNCATE_EXISTING, StandardOpenOption.READ,
                StandardOpenOption.WRITE)) {
            byte[] initial = new byte[3 * page + 23];
            for (int i = 0; i < initial.length; i++) initial[i] = (byte)(i * 17 + 31);
            ByteBuffer source = ByteBuffer.wrap(initial);
            while (source.hasRemaining()) channel.write(source);
            shared = channel.map(FileChannel.MapMode.READ_WRITE, 123, 2 * page + 19);
            readonly = channel.map(FileChannel.MapMode.READ_ONLY, 0, initial.length);
            check(shared.capacity() == 2 * page + 19 && shared.get(0) == initial[123] &&
                    shared.get(shared.capacity() - 1) == initial[2 * page + 141],
                    "unaligned offset and final mapping byte");
            shared.put(0, (byte)81);
            shared.put(page + 5, (byte)82);
            check(readonly.get(123) == 81 && readonly.get(page + 128) == 82 &&
                    readByte(channel, 123) == 81, "shared aliases and descriptor read before force");
            check(channel.write(ByteBuffer.wrap(new byte[]{83}), 124) == 1 &&
                    shared.get(1) == 83 && readonly.get(124) == 83,
                    "descriptor write visible to existing mappings");
            privateCopy = channel.map(FileChannel.MapMode.PRIVATE, 123, page + 16);
            check(privateCopy.get(0) == 81 && privateCopy.get(1) == 83,
                    "private map starts with current shared bytes");
            privateCopy.put(0, (byte)91);
            privateCopy.force();
            check(privateCopy.get(0) == 91 && shared.get(0) == 81 &&
                    readByte(channel, 123) == 81, "private writes and force preserve the file");
            check(shared.force() == shared && shared.force(page, 16) == shared,
                    "whole and subrange force");
            check(shared.load() == shared && shared.isLoaded() && shared.get(0) == 81,
                    "load and resident shared file pages");
            try {
                readonly.put(123, (byte)92);
                throw new AssertionError("readonly mapping accepted a write");
            } catch (ReadOnlyBufferException expected) { }
            try (FileChannel input = FileChannel.open(path, StandardOpenOption.READ)) {
                check(input.map(FileChannel.MapMode.READ_ONLY, 123, 7).get(0) == 81,
                        "mapping from readonly channel");
                try {
                    input.map(FileChannel.MapMode.READ_WRITE, 0, 1);
                    throw new AssertionError("readonly channel accepted writable mapping");
                } catch (NonWritableChannelException expected) { }
                try {
                    input.map(FileChannel.MapMode.READ_ONLY, channel.size(), page);
                    throw new AssertionError("readonly mapping extended the file");
                } catch (IOException expected) { }
            }
            try {
                channel.map(FileChannel.MapMode.READ_ONLY, -1, 1);
                throw new AssertionError("mapping accepted negative offset");
            } catch (IllegalArgumentException expected) { }
            try {
                channel.map(FileChannel.MapMode.READ_ONLY, 0, -1);
                throw new AssertionError("mapping accepted negative length");
            } catch (IllegalArgumentException expected) { }
            try {
                shared.force(shared.capacity(), 1);
                throw new AssertionError("force accepted out-of-range length");
            } catch (IndexOutOfBoundsException expected) { }
            Thread writer = new Thread(() -> shared.put(7, (byte)84), "mapped-writer");
            writer.start(); writer.join();
            check(readonly.get(130) == 84 && readByte(channel, 130) == 84,
                    "Java thread writes share mapped backing");
            MappedByteBuffer empty = channel.map(FileChannel.MapMode.READ_ONLY, 0, 0);
            check(empty.capacity() == 0 && empty.load() == empty && empty.force() == empty,
                    "zero-length mapping operations");
            MappedByteBuffer extended = channel.map(FileChannel.MapMode.READ_WRITE, 5 * page + 11, 97);
            check(channel.size() == 5 * page + 108 && extended.get(0) == 0 &&
                    extended.get(96) == 0 && readByte(channel, 4 * page) == 0,
                    "writable map extends file and zeroes the gap");
            extended.put(96, (byte)85);
            extended.force(96, 1);
            check(readByte(channel, 5 * page + 107) == 85 && shared.get(0) == 81,
                    "extended map force preserves original aliases");
        }
        check(shared.get(0) == 81 && readonly.get(123) == 81 && privateCopy.get(0) == 91,
                "mapping bytes survive channel close");
        shared.put(2, (byte)86);
        check(shared.force() == shared && readonly.get(125) == 86,
                "shared force after channel close");
        Files.delete(path);
        shared.put(3, (byte)87);
        check(shared.force(3, 1) == shared && readonly.get(126) == 87 &&
                privateCopy.get(0) == 91 && !Files.exists(path),
                "closed and unlinked backing remains mapped");
        try (FileChannel emptyFile = FileChannel.open(path, StandardOpenOption.CREATE_NEW,
                StandardOpenOption.READ, StandardOpenOption.WRITE)) {
            MappedByteBuffer empty = emptyFile.map(FileChannel.MapMode.READ_WRITE, 0, 0);
            check(empty.capacity() == 0 && emptyFile.size() == 0 && empty.force() == empty,
                    "mapping an empty file does not allocate file bytes");
        }
        Files.delete(path);
        System.out.println("Java mapped buffers: offsets, shared/private/readonly coherence, force/load, " +
                "resize, threads, closed/unlinked lifetime and zero length passed");
    }
}
