#!/bin/sh
# 以單顯示器的測試物件核對 ATL 顯示器列舉方法，不需啟動桌面。
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for cls in BroadcastReceiver IntentFilter Intent; do
    echo "package android.content; public class $cls {}" > "$tmp/$cls.java"
done
echo 'package android.graphics.drawable; public class Drawable {}' > "$tmp/Drawable.java"
cat >"$tmp/Network.java" <<'JAVA'
package android.net;
public class Network {
    private final long id;
    public Network(long id) { this.id = id; }
    public long getNetworkHandle() { return id; }
}
JAVA

echo 'package android.os; public class Looper { public static Looper getMainLooper(){return new Looper();} }' >"$tmp/Looper.java"
cat >"$tmp/Handler.java" <<'JAVA'
package android.os;
public class Handler {
    public static Handler main;
    public Handler() {}
    public Handler(Looper l) { main=this; }
    final java.util.Queue<Runnable> queue = new java.util.ArrayDeque<>();
    public boolean post(Runnable task) { return queue.add(task); }
    public void drain() { while (!queue.isEmpty()) queue.remove().run(); }
}
JAVA
echo 'package android.net; public class LinkProperties {}' >"$tmp/LinkProperties.java"
cat >"$tmp/NetworkCapabilities.java" <<'JAVA'
package android.net;
public class NetworkCapabilities {
    public boolean hasCapability(int value) { return value >= 12 && value <= 15; }
    public boolean hasTransport(int value) { return value == 1; }
}
JAVA
cat >"$tmp/SystemProperties.java" <<'JAVA'
package android.os;
public class SystemProperties {
    public static String get(String key, String fallback) {
        return System.getProperty(key, fallback);
    }
}
JAVA
cat >"$tmp/Display.java" <<'JAVA'
package android.view;
public class Display { public static final int DEFAULT_DISPLAY=0; }
JAVA
cat >"$tmp/DisplaySmoke.java" <<'JAVA'
import android.hardware.display.DisplayManager;
import android.media.MediaRouter;
import android.net.NetworkRequest;
import android.net.Network;
import android.net.NetworkInfo;
import android.net.ConnectivityManager;
import android.view.Display;
import android.content.*;
class DisplaySmoke extends DisplayManager {
    Display primary = new Display();
    public Display getDisplay(int id) { return id == 0 ? primary : null; }
    public static void main(String[] args) {
        assert !android.app.ActivityManager.isRunningInTestHarness();
        System.setProperty("ro.test_harness", "1");
        assert android.app.ActivityManager.isRunningInTestHarness();
        assert !android.app.ActivityManager.isRunningInUserTestHarness();
        System.setProperty("persist.sys.test_harness", "true");
        assert android.app.ActivityManager.isRunningInUserTestHarness();
        boolean[] online = {false};
        ConnectivityManager.NetworkCallback[] signal = {null};
        ConnectivityManager cm = new ConnectivityManager() {
            public android.net.NetworkCapabilities getNetworkCapabilities(Network network) {
                return online[0] ? new android.net.NetworkCapabilities() : null;
            }
            public void registerNetworkCallback(NetworkRequest request, NetworkCallback callback) {
                assert signal[0] == null;
                signal[0] = callback;
            }
            public Network getActiveNetwork() { return new Network(5); }
            public NetworkInfo getActiveNetworkInfo() { return new NetworkInfo() { public State getState() { return State.DISCONNECTED; } }; }
        };
        android.os.Handler h = new android.os.Handler();
        Intent received = new Intent();
        Context context = new Context() {
            public String getPackageName() { return "test.local"; }
            public Intent registerReceiver(BroadcastReceiver r, IntentFilter f, String permission, android.os.Handler handler) {
                assert permission == null ? handler == null : permission.equals("test") && handler == h;
                return received;
            }
        };
        assert context.getOpPackageName().equals("test.local");
        assert context.registerReceiver(null,new IntentFilter(),4) == received;
        assert context.registerReceiver(null,new IntentFilter(),"test",h,2) == received;
        for (int flags : new int[]{5,6,7}) {
            try {
                context.registerReceiver(null,new IntentFilter(),flags);
                throw new AssertionError("應拒絕互斥旗標");
            } catch (IllegalArgumentException expected) {}
        }
        int[] change = {0};
        ConnectivityManager.NetworkCallback cb = new ConnectivityManager.NetworkCallback() {
            public void onAvailable(Network n) { assert n.getNetworkHandle()==5; change[0]++; }
            public void onLost(Network n) { assert n.getNetworkHandle()==5; change[0]--; }
        };
        NetworkRequest wifi = new NetworkRequest.Builder().addTransportType(1).build();
        cm.registerNetworkCallback(wifi, cb, h);
        h.drain(); assert change[0]==0;
        online[0]=true; signal[0].onAvailable(null); signal[0].onAvailable(null);
        assert change[0]==0;
        h.drain(); assert change[0]==1;
        online[0]=false; signal[0].onLost(null);
        h.drain(); assert change[0]==0;
        online[0]=true; signal[0].onAvailable(null);
        cm.unregisterNetworkCallback(cb);
        h.drain(); assert change[0]==0;
        cm.registerNetworkCallback(new NetworkRequest.Builder().addTransportType(0).build(),cb,h);
        h.drain(); assert change[0]==0;
        cm.unregisterNetworkCallback(cb);
        ConnectivityManager.OnNetworkActiveListener activeListener = () -> change[0]++;
        online[0]=false;
        assert !cm.isDefaultNetworkActive();
        cm.addDefaultNetworkActiveListener(activeListener);
        cm.addDefaultNetworkActiveListener(activeListener);
        online[0]=true; signal[0].onAvailable(null);
        android.os.Handler.main.drain(); assert change[0]==1;
        cm.removeDefaultNetworkActiveListener(activeListener);
        signal[0].onLost(null); signal[0].onAvailable(null);
        android.os.Handler.main.drain(); assert change[0]==1;
        assert cm.getNetworkInfo(null) == null;
        assert cm.getNetworkInfo(new Network(2)) == null;
        assert cm.getNetworkInfo(new Network(5)).getDetailedState() == NetworkInfo.DetailedState.DISCONNECTED;
        assert NetworkInfo.DetailedState.valueOf("BLOCKED") == NetworkInfo.DetailedState.BLOCKED;
        NetworkRequest.Builder builder = new NetworkRequest.Builder();
        NetworkRequest a = builder.addCapability(35).addTransportType(1).build();
        NetworkRequest b = builder.removeCapability(35).removeTransportType(1).build();
        assert a.hasCapability(35) && a.hasTransport(1);
        assert !b.hasCapability(35) && !b.hasTransport(1);
        assert new NetworkRequest.Builder(a).clearCapabilities().build().getCapabilities().length == 0;
        assert java.util.Arrays.equals(b.getCapabilities(), new int[]{13,14,15});
        assert !a.hasCapability(99);
        DisplaySmoke m = new DisplaySmoke();
        assert m.getDisplays().length == 1;
        assert m.getDisplays(null)[0] == m.primary;
        assert m.getDisplays("android.hardware.display.category.PRESENTATION").length == 0;
        assert m.getDisplays("unknown").length == 0;
        m.primary = null;
        assert m.getDisplays(null).length == 0;
        MediaRouter router = new MediaRouter();
        assert router.getRouteCount() == 1;
        assert router.getSelectedRoute(2) == router.getDefaultRoute();
        assert router.getRouteAt(0).getPresentationDisplay() == null;
        try { router.getRouteAt(1); throw new AssertionError(); }
        catch (IndexOutOfBoundsException expected) {}
        MediaRouter.Callback listener = new MediaRouter.SimpleCallback();
        router.addCallback(1,listener);
        router.addCallback(2,listener,1);
        router.removeCallback(listener);
        assert router.getSelectedRoute(1).isSelected();
        int[] events = new int[3];
        MediaRouter.Callback sink = new MediaRouter.SimpleCallback() {
            public void onRouteAdded(MediaRouter r, MediaRouter.RouteInfo route) { events[0]++; }
            public void onRouteVolumeChanged(MediaRouter r, MediaRouter.RouteInfo route) { events[1]++; }
            public void onRouteRemoved(MediaRouter r, MediaRouter.RouteInfo route) { events[2]++; }
        };
        router.addCallback(1, sink);
        router.addCallback(MediaRouter.ROUTE_TYPE_USER, sink);
        MediaRouter.RouteCategory cat = router.createRouteCategory("Test", false);
        MediaRouter.UserRouteInfo output = router.createUserRoute(cat);
        output.setVolumeMax(10);
        output.setVolumeHandling(1);
        output.setVolumeCallback(new MediaRouter.VolumeCallback() {
            public void onVolumeSetRequest(MediaRouter.RouteInfo r, int v) { output.setVolume(v); }
            public void onVolumeUpdateRequest(MediaRouter.RouteInfo r, int d) { output.setVolume(r.getVolume()+d); }
        });
        router.addUserRoute(output);
        router.addUserRoute(output);
        assert cat.getRoutes(null).size() == 1 && router.getCategoryCount() == 2;
        router.selectRoute(MediaRouter.ROUTE_TYPE_USER, output);
        assert output.isSelected() && !router.getDefaultRoute().isSelected();
        output.requestSetVolume(15);
        output.requestUpdateVolume(-1);
        assert output.getVolume() == 9;
        router.clearUserRoutes();
        assert router.getDefaultRoute().isSelected() && router.getCategoryCount() == 1;
        assert java.util.Arrays.equals(events, new int[]{1,2,1});
        router.removeCallback(sink);
        router.addUserRoute(output);
        assert events[0]==1;
        System.out.println("廣播旗標、網路回呼及取消、網路需求、系統測試屬性、單一顯示器、外接簡報、未知分類、無顯示器與媒體路由測試通過");
    }
}
JAVA
javac -d "$tmp" "$tmp/Looper.java" "$tmp/Handler.java" "$tmp/NetworkCapabilities.java" "$tmp/LinkProperties.java" "$tmp/Network.java" "$root/scripts/android/compat/android/net/NetworkInfo.java" "$root/scripts/android/compat/android/net/ConnectivityManager.java" "$tmp/SystemProperties.java" "$root/scripts/android/compat/android/app/ActivityManager.java" "$tmp/BroadcastReceiver.java" "$tmp/IntentFilter.java" "$tmp/Intent.java" "$root/scripts/android/compat/android/content/Context.java" "$tmp/Drawable.java" "$tmp/Display.java" "$tmp/DisplaySmoke.java" "$root/scripts/android/compat/android/hardware/display/DisplayManager.java" "$root/scripts/android/compat/android/media/MediaRouter.java" "$root/scripts/android/compat/android/net/NetworkRequest.java"
java -ea -cp "$tmp" DisplaySmoke
cat >"$tmp/JobSmoke.java" <<'JAVA'
package android.app.job;
public class JobSmoke {
    public static void main(String[] args) {
        JobInfo info = new JobInfo() { public int getId() { return 27; } };
        assert !info.isPeriodic();
        info.periodicMillis = 900000L;
        assert info.isPeriodic() && info.getIntervalMillis() == 900000L;
        JobParameters params = new JobParameters();
        params.jobInfo = info;
        assert params.getJobId() == 27 && params.getNetwork() == null && params.getStopReason() == 0;
        try {
            android.os.Environment.isExternalStorageEmulated(null);
            throw new AssertionError();
        } catch (NullPointerException expected) {}
    }
}
JAVA
javac -cp "$tmp" -d "$tmp" "$root"/scripts/android/compat/android/app/job/*.java \
    "$root/scripts/android/compat/android/os/Environment.java" "$tmp/JobSmoke.java"
java -ea -cp "$tmp" android.app.job.JobSmoke
