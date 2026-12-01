/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.ch;

import java.io.IOException;
import java.nio.channels.spi.AbstractSelector;

/** Standard channels remain available; selection waits for a WASTE poll adapter. */
public final class DefaultSelectorProvider extends SelectorProviderImpl {
    private static final DefaultSelectorProvider INSTANCE = new DefaultSelectorProvider();

    private DefaultSelectorProvider() { }

    public static SelectorProviderImpl get() { return INSTANCE; }

    @Override
    public AbstractSelector openSelector() throws IOException {
        throw new UnsupportedOperationException("WASTE selector polling is unavailable");
    }
}
