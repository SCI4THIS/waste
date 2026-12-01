/*
 * Copyright (c) 2026, WASTE contributors. All rights reserved.
 * This code is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License version 2 only, as published by
 * the Free Software Foundation. OpenJDK's Classpath exception applies.
 */
package sun.nio.ch;

import java.io.IOException;
import java.nio.channels.AsynchronousChannelGroup;
import java.nio.channels.AsynchronousServerSocketChannel;
import java.nio.channels.AsynchronousSocketChannel;
import java.nio.channels.spi.AsynchronousChannelProvider;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.ThreadFactory;

/** Explicit failure for asynchronous channels without a guest poller. */
public final class DefaultAsynchronousChannelProvider extends AsynchronousChannelProvider {
    private DefaultAsynchronousChannelProvider() { }

    public static AsynchronousChannelProvider create() {
        return new DefaultAsynchronousChannelProvider();
    }

    private static UnsupportedOperationException unavailable() {
        return new UnsupportedOperationException("WASTE asynchronous channels are unavailable");
    }

    @Override
    public AsynchronousChannelGroup openAsynchronousChannelGroup(int threads,
            ThreadFactory factory) throws IOException { throw unavailable(); }

    @Override
    public AsynchronousChannelGroup openAsynchronousChannelGroup(ExecutorService executor,
            int initialSize) throws IOException { throw unavailable(); }

    @Override
    public AsynchronousServerSocketChannel openAsynchronousServerSocketChannel(
            AsynchronousChannelGroup group) throws IOException { throw unavailable(); }

    @Override
    public AsynchronousSocketChannel openAsynchronousSocketChannel(
            AsynchronousChannelGroup group) throws IOException { throw unavailable(); }
}
