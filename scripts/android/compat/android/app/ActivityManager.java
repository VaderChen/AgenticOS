package android.app;

import android.os.SystemProperties;

public class ActivityManager {
    private static boolean harnessEnabled(String key) {
        String value = SystemProperties.get(key, "0");
        return "1".equals(value) || "true".equalsIgnoreCase(value) || "on".equalsIgnoreCase(value)
                || "y".equalsIgnoreCase(value) || "yes".equalsIgnoreCase(value);
    }

    public static boolean isRunningInTestHarness() {
        return harnessEnabled("ro.test_harness");
    }

    public static boolean isRunningInUserTestHarness() {
        return harnessEnabled("persist.sys.test_harness");
    }
}
