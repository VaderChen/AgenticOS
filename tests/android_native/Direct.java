package org.example;

import android.app.Activity;
import android.os.Bundle;
import android.view.View;

// 不依賴 JNI 以外的測試通道，畫面顏色由 Java 和原生端共同驗證的資料決定。
public final class Direct extends Activity {
    private native int check(long[] values, Class<?> type);
    private static long expired;
    private static int sample(long address, int mode) {
        long child = libcore.io.Memory.peekLong(address, false);
        if (libcore.io.Memory.peekByte(child) != 37) return 0;
        if (mode == 1) libcore.io.Memory.pokeByte(address, (byte)0);
        if (mode == 2) return libcore.io.Memory.peekByte(address + 8);
        if (mode == 3) expired = address;
        if (mode == 4) expired = child;
        return 1;
    }
    private int[] combine(int n, long bias, long[] a, long[] b, boolean allow) {
        if (!allow || a != b || a[0] != bias || n != 7) return null;
        b[0] = 0x10203040fedcba98L;
        return new int[]{n, -5, n + 5};
    }
    private static boolean[] flags() { return new boolean[]{false, true}; }
    private static byte[] bytes() { return new byte[]{-123}; }
    private static char[] chars() { return new char[]{'語'}; }
    private static short[] shorts() { return new short[]{-30123}; }
    private static long[] longs() { return new long[]{-0x1070809012345678L}; }
    private static float[] floats() { return new float[]{-4.25f}; }
    private static double[] doubles() { return new double[]{0.125}; }
    private static int[] empty() { return new int[0]; }
    private static byte[][] nested(byte[][] input) {
        if (input.length != 2 || input[0][0] != 42 || input[1] != null) return null;
        return new byte[][]{new byte[]{-9}, input[0]};
    }
    private static byte[] absent() { return null; }
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        System.loadLibrary("pixel");
        long[] values = {0};
        int color = check(values, Direct.class);
        if (expired != 0) color = libcore.io.Memory.peekByte(expired);
        if (values[0] != 0x10203040fedcba98L) throw new AssertionError("陣列未同步");
        View view = new View(this);
        view.setBackgroundColor(color);
        setContentView(view);
    }
}
