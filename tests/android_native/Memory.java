// 僅供 javac 核對方法原型。APK 不包含此類別。
package libcore.io;

public final class Memory {
    public static native long peekLong(long address, boolean swap);
    public static native byte peekByte(long address);
    public static native void pokeByte(long address, byte value);
}
