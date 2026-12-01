/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.ch;

/** File operations use the shared POSIX dispatcher and guest libc. */
final class FileDispatcherImpl extends UnixFileDispatcherImpl {
    FileDispatcherImpl() { super(); }
}
