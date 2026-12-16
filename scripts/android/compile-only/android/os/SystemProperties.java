package android.os;

// 僅供 javac 解析非公開 SDK 型別。執行時沿用 ATL 自己的系統屬性。
public class SystemProperties {
    public static native String get(String key, String fallback);
}
