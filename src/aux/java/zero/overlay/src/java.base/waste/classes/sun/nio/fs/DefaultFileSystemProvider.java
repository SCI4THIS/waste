/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.fs;

import java.nio.file.FileSystem;

/** Default POSIX file provider over WASTE's guest VFS. */
public final class DefaultFileSystemProvider {
    private static final WasteFileSystemProvider INSTANCE = new WasteFileSystemProvider();

    private DefaultFileSystemProvider() { }

    public static WasteFileSystemProvider instance() { return INSTANCE; }

    public static FileSystem theFileSystem() { return INSTANCE.theFileSystem(); }
}
