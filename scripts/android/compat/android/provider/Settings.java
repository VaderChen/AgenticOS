package android.provider;

import android.content.ContentResolver;

public class Settings {
    public static class System {
        // 合併時只加入 getString，讀值沿用 ATL 已提供的設定來源。
        public static native float getFloat(ContentResolver resolver, String name, float fallback);
        public static native int getInt(ContentResolver resolver, String name, int fallback);

        public static String getString(ContentResolver resolver, String name) {
            if (name == null) return null;
            if ("font_scale".equals(name)) {
                float value = getFloat(resolver, name, Float.NaN);
                return Float.isNaN(value) ? null : Float.toString(value);
            }
            int value = getInt(resolver, name, Integer.MIN_VALUE);
            return value == Integer.MIN_VALUE ? null : Integer.toString(value);
        }
    }
}
