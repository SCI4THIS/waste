/* WASTE has terminal descriptors but no POSIX pseudo-terminal device API. */
package jdk.internal.org.jline.terminal.impl.jna;

import java.io.IOException;
import jdk.internal.org.jline.terminal.Attributes;
import jdk.internal.org.jline.terminal.Size;
import jdk.internal.org.jline.terminal.spi.SystemStream;
import jdk.internal.org.jline.terminal.spi.TerminalProvider;

class JDKNativePty {

    static JnaNativePty current(TerminalProvider provider, SystemStream stream)
            throws IOException {
        throw new IOException("WASTE does not provide a POSIX pseudo-terminal");
    }

    static JnaNativePty open(TerminalProvider provider, Attributes attributes, Size size)
            throws IOException {
        throw new IOException("WASTE does not provide a POSIX pseudo-terminal");
    }

    static int isatty(int fd) {
        return 0;
    }

    static String ttyname(int fd) {
        return null;
    }
}
