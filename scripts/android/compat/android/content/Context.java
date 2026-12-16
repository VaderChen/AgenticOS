package android.content;

import android.os.Handler;

// ATL 的廣播只在行程內傳遞。沿用原本登記表，讓取消註冊仍可找到接收者。
public abstract class Context {
    public abstract String getPackageName();
    public abstract Intent registerReceiver(BroadcastReceiver receiver, IntentFilter filter,
            String permission, Handler scheduler);

    public Intent registerReceiver(BroadcastReceiver receiver, IntentFilter filter, int flags) {
        return registerReceiver(receiver, filter, null, null, flags);
    }

    public Intent registerReceiver(BroadcastReceiver receiver, IntentFilter filter,
            String permission, Handler scheduler, int flags) {
        // RECEIVER_NOT_EXPORTED 不得和 EXPORTED 或 VISIBLE_TO_INSTANT_APPS 併用。
        if ((flags & 4) != 0 && (flags & 3) != 0) {
            throw new IllegalArgumentException("廣播接收者的公開選項互斥");
        }
        return registerReceiver(receiver, filter, permission, scheduler);
    }

    public String getOpPackageName() { return getPackageName(); }
}
