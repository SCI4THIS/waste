/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.fs;

import java.io.IOException;
import java.nio.file.FileStore;
import java.nio.file.WatchService;
import java.util.Set;
import java.util.List;

/** WASTE VFS view with no host mount-table or watch-service projection. */
final class WasteFileSystem extends UnixFileSystem {
    WasteFileSystem(UnixFileSystemProvider provider, String directory) {
        super(provider, directory);
    }

    @Override
    Iterable<UnixMountEntry> getMountEntries() { return List.of(); }

    @Override
    FileStore getFileStore(UnixMountEntry entry) throws IOException {
        throw new IOException("WASTE does not expose host file-store statistics");
    }

    @Override
    public WatchService newWatchService() throws IOException {
        throw new UnsupportedOperationException("WASTE file watching is unavailable");
    }

    @Override
    public Set<String> supportedFileAttributeViews() {
        return Set.copyOf(standardFileAttributeViews());
    }
}
