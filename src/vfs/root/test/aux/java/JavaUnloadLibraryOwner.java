public final class JavaUnloadLibraryOwner {
    static { System.load("/tmp/java-unload-target.so.wasm"); }
    public static native int value();
}
