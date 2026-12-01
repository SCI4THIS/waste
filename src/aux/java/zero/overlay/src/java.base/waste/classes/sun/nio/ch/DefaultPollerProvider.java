/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.ch;

import java.io.IOException;

/** Async channel polling is unavailable until the guest poll backend is added. */
final class DefaultPollerProvider extends PollerProvider {
    @Override
    Poller readPoller() throws IOException {
        throw new IOException("WASTE asynchronous channel polling is unavailable");
    }

    @Override
    Poller writePoller() throws IOException {
        throw new IOException("WASTE asynchronous channel polling is unavailable");
    }
}
