/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.fs;

import java.io.IOException;
import java.nio.file.FileSystem;
import java.nio.file.FileSystemException;
import java.nio.file.FileStore;
import java.nio.file.Path;
import java.nio.file.attribute.FileAttributeView;
import java.nio.file.LinkOption;
import java.nio.file.spi.FileTypeDetector;

/** POSIX paths and file operations backed by the WASTE guest filesystem. */
public final class WasteFileSystemProvider extends UnixFileSystemProvider {
    public WasteFileSystemProvider() { super(); }

    @Override
    UnixFileSystem newFileSystem(String directory) {
        return new WasteFileSystem(this, directory);
    }

    @Override
    FileStore getFileStore(UnixPath path) throws IOException {
        throw new FileSystemException(path.toString(), null,
                "WASTE does not expose host file-store statistics");
    }

    @Override
    FileTypeDetector getFileTypeDetector() {
        return new AbstractFileTypeDetector() {
            @Override
            protected String implProbeContentType(Path path) { return null; }
        };
    }
}
