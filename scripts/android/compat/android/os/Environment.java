package android.os;

import java.io.File;

public class Environment {
    // 只供編譯，合併時沿用 ATL 既有的單一應用程式儲存區。
    public static native boolean isExternalStorageEmulated();

    public static boolean isExternalStorageEmulated(File path) {
        if (path == null) throw new NullPointerException("path");
        return isExternalStorageEmulated();
    }
}
