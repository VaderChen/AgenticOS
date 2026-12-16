package android.net;

import android.os.Handler;
import android.os.Looper;
import java.util.IdentityHashMap;

// ATL 只公開目前網路。按網路識別碼核對後，沿用原有的連線資料。
public abstract class ConnectivityManager {
    public abstract Network getActiveNetwork();
    public abstract NetworkInfo getActiveNetworkInfo();

    public NetworkInfo getNetworkInfo(Network network) {
        if (network == null) return null;
        Network current = getActiveNetwork();
        if (current == null || current.getNetworkHandle() != network.getNetworkHandle()) return null;
        return getActiveNetworkInfo();
    }

    public abstract NetworkCapabilities getNetworkCapabilities(Network network);
    public abstract void registerNetworkCallback(NetworkRequest request, NetworkCallback callback);

    public static class NetworkCallback {
        public void onAvailable(Network network) {}
        public void onLost(Network network) {}
        public void onLosing(Network network, int ms) {}
        public void onUnavailable() {}
        public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {}
        public void onLinkPropertiesChanged(Network network, LinkProperties properties) {}
        public void onBlockedStatusChanged(Network network, boolean blocked) {}
    }

    // ATL 的 GNetworkMonitor 只通知連線狀態，回呼的 Network 可能是 null。
    // 共用一個原生訂閱，避免每次註冊都留下無法釋放的 JNI 參考。
    static final class Monitor extends NetworkCallback {
        static final Monitor INSTANCE = new Monitor();
        final IdentityHashMap<NetworkCallback, Watch> active = new IdentityHashMap<>();
        boolean connected;

        synchronized void add(Watch watch) {
            if (active.containsKey(watch.callback)) throw new IllegalArgumentException("重複註冊");
            if (!connected) {
                watch.manager.registerNetworkCallback(watch.request, this);
                connected = true;
            }
            active.put(watch.callback, watch);
            watch.refresh();
        }
        synchronized void refresh() {
            for (Watch watch : active.values()) watch.refresh();
        }
        public void onAvailable(Network unused) { refresh(); }
        public void onLost(Network unused) { refresh(); }
    }

    static final class Watch {
        final ConnectivityManager manager;
        final NetworkRequest request;
        final NetworkCallback callback;
        final Handler handler;
        Network current;
        volatile boolean cancelled;

        Watch(ConnectivityManager manager, NetworkRequest request, NetworkCallback callback, Handler handler) {
            this.manager = manager;
            this.request = request;
            this.callback = callback;
            this.handler = handler;
        }
        boolean matches(NetworkCapabilities caps) {
            if (caps == null) return false;
            for (int cap : request.getCapabilities()) if (!caps.hasCapability(cap)) return false;
            int[] transports = request.getTransportTypes();
            for (int t : transports) if (caps.hasTransport(t)) return true;
            return transports.length == 0;
        }
        void refresh() {
            final Network next = manager.getActiveNetwork();
            final NetworkCapabilities caps = next == null ? null : manager.getNetworkCapabilities(next);
            final Network old = current;
            if (next != null && matches(caps)) {
                if (old != null && old.getNetworkHandle() == next.getNetworkHandle()) return;
                current = next;
            } else {
                if (old == null) return;
                current = null;
            }
            final Network selected = current;
            handler.post(new Runnable() {
                public void run() {
                    if (!cancelled && old != null) callback.onLost(old);
                    if (!cancelled && selected != null) {
                        callback.onAvailable(selected);
                        if (!cancelled) callback.onCapabilitiesChanged(selected, caps);
                    }
                }
            });
        }
    }

    public void registerNetworkCallback(NetworkRequest request, NetworkCallback callback, Handler handler) {
        if (request == null || callback == null || handler == null) throw new NullPointerException();
        Monitor.INSTANCE.add(new Watch(this, request, callback, handler));
    }

    public void unregisterNetworkCallback(NetworkCallback callback) {
        synchronized (Monitor.INSTANCE) {
            Watch watch = Monitor.INSTANCE.active.remove(callback);
            if (watch != null) watch.cancelled = true;
        }
    }

    public interface OnNetworkActiveListener {
        void onNetworkActive();
    }

    // ATL 沒有行動網路的省電狀態，只能依目前連線狀態判斷。
    public boolean isDefaultNetworkActive() {
        NetworkInfo info = getActiveNetworkInfo();
        return info != null && info.getState() == NetworkInfo.State.CONNECTED;
    }

    public int getRestrictBackgroundStatus() {
        return 1; // RESTRICT_BACKGROUND_STATUS_DISABLED
    }

    static final class Listener extends NetworkCallback {
        static final IdentityHashMap<OnNetworkActiveListener, Listener> registered = new IdentityHashMap<>();
        final OnNetworkActiveListener sink;
        Listener(OnNetworkActiveListener sink) { this.sink = sink; }
        public void onAvailable(Network network) { sink.onNetworkActive(); }
    }

    public void addDefaultNetworkActiveListener(OnNetworkActiveListener listener) {
        if (listener == null) throw new NullPointerException();
        synchronized (Listener.registered) {
            if (Listener.registered.containsKey(listener)) return;
            Listener callback = new Listener(listener);
            registerNetworkCallback(new NetworkRequest.Builder().build(), callback,
                    new Handler(Looper.getMainLooper()));
            Listener.registered.put(listener, callback);
        }
    }

    public void removeDefaultNetworkActiveListener(OnNetworkActiveListener listener) {
        synchronized (Listener.registered) {
            Listener callback = Listener.registered.remove(listener);
            if (callback != null) unregisterNetworkCallback(callback);
        }
    }
}
