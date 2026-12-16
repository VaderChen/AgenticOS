package android.media;

import android.view.Display;
import java.util.IdentityHashMap;
import java.util.ArrayList;
import java.util.List;
import android.content.Context;
import android.graphics.drawable.Drawable;

// ATL 私有桌面只有一條固定的本機輸出，沒有投影螢幕或動態外接裝置。
public class MediaRouter {
    public static final int ROUTE_TYPE_LIVE_AUDIO = 1;
    public static final int ROUTE_TYPE_LIVE_VIDEO = 2;
    public static final int ROUTE_TYPE_USER = 0x800000;
    private final RouteInfo local = new RouteInfo();
    private RouteInfo selected = local;
    private final List<RouteInfo> routes = new ArrayList<>();
    private final List<RouteCategory> categories = new ArrayList<>();
    private final IdentityHashMap<Callback, int[]> callbacks = new IdentityHashMap<>();

    public MediaRouter() {
        local.category = new RouteCategory(this, "AgenticOS", false, local.getSupportedTypes());
        local.selected = true;
        routes.add(local);
        categories.add(local.category);
    }
    public RouteInfo getDefaultRoute() { return local; }
    public RouteInfo getSelectedRoute(int types) {
        return (selected.getSupportedTypes() & types) != 0 ? selected : local;
    }
    public int getRouteCount() { return routes.size(); }
    public RouteInfo getRouteAt(int index) { return routes.get(index); }
    public int getCategoryCount() { return categories.size(); }
    public RouteCategory getCategoryAt(int index) { return categories.get(index); }
    public RouteCategory createRouteCategory(CharSequence name, boolean groupable) {
        return new RouteCategory(this, name, groupable, ROUTE_TYPE_USER);
    }
    public UserRouteInfo createUserRoute(RouteCategory category) {
        if (category.owner != this || category.types != ROUTE_TYPE_USER) throw new IllegalArgumentException();
        return new UserRouteInfo(category);
    }
    private synchronized List<Callback> interested(RouteInfo route) {
        List<Callback> result = new ArrayList<>();
        for (Callback cb : callbacks.keySet()) {
            int[] entry = callbacks.get(cb);
            if ((entry[0] & route.getSupportedTypes()) != 0 || (entry[1] & 2) != 0) result.add(cb);
        }
        return result;
    }
    public void selectRoute(int types, RouteInfo route) {
        if (!routes.contains(route)) throw new IllegalArgumentException();
        if (route == selected || (types & route.getSupportedTypes()) == 0) return;
        RouteInfo old = selected;
        old.selected = false;
        selected = route;
        route.selected = true;
        for (Callback cb : interested(old)) cb.onRouteUnselected(this, old.getSupportedTypes(), old);
        for (Callback cb : interested(route)) cb.onRouteSelected(this, route.getSupportedTypes(), route);
    }
    public void addUserRoute(UserRouteInfo route) {
        if (route.category.owner != this) throw new IllegalArgumentException();
        if (routes.contains(route)) return;
        routes.add(route);
        if (!categories.contains(route.category)) categories.add(route.category);
        for (Callback cb : interested(route)) cb.onRouteAdded(this, route);
    }
    public void removeUserRoute(UserRouteInfo route) {
        if (!routes.remove(route)) return;
        if (selected == route) selectRoute(local.getSupportedTypes(), local);
        if (route.category.getRoutes(null).isEmpty()) categories.remove(route.category);
        for (Callback cb : interested(route)) cb.onRouteRemoved(this, route);
    }
    public void clearUserRoutes() {
        for (RouteInfo r : new ArrayList<>(routes)) if (r instanceof UserRouteInfo) removeUserRoute((UserRouteInfo)r);
    }

    public void addCallback(int types, Callback cb) { addCallback(types, cb, 0); }
    public synchronized void addCallback(int types, Callback cb, int flags) {
        if (cb == null) throw new IllegalArgumentException();
        int[] registration = callbacks.get(cb);
        if (registration == null) {
            registration = new int[2];
            callbacks.put(cb, registration);
        }
        registration[0] |= types;
        registration[1] |= flags;
    }
    public synchronized void removeCallback(Callback cb) { callbacks.remove(cb); }

    public static class RouteCategory {
        final MediaRouter owner;
        final CharSequence name;
        final boolean groupable;
        final int types;
        RouteCategory(MediaRouter owner, CharSequence name, boolean groupable, int types) {
            this.owner = owner;
            this.name = name;
            this.groupable = groupable;
            this.types = types;
        }
        public CharSequence getName() { return name; }
        public CharSequence getName(Context context) { return name; }
        public int getSupportedTypes() { return types; }
        public boolean isGroupable() { return groupable; }
        public List<RouteInfo> getRoutes(List<RouteInfo> list) {
            if (list == null) list = new ArrayList<>();
            else list.clear();
            for (RouteInfo r : owner.routes) if (r.category == this) list.add(r);
            return list;
        }
    }
    public static class RouteInfo {
        RouteCategory category;
        boolean selected;
        CharSequence name = "AgenticOS", description, status;
        Drawable icon;
        Object tag;
        int volume, maximum, handling, playback, stream = 3;
        public Display getPresentationDisplay() { return null; }
        public CharSequence getName() { return name; }
        public CharSequence getName(Context context) { return name; }
        public CharSequence getDescription() { return description; }
        public CharSequence getStatus() { return status; }
        public RouteCategory getCategory() { return category; }
        public RouteGroup getGroup() { return null; }
        public Drawable getIconDrawable() { return icon; }
        public void setTag(Object value) { tag = value; }
        public Object getTag() { return tag; }
        public int getDeviceType() { return 0; }
        public int getSupportedTypes() { return ROUTE_TYPE_LIVE_AUDIO | ROUTE_TYPE_LIVE_VIDEO; }
        public int getPlaybackType() { return playback; }
        public int getPlaybackStream() { return stream; }
        public int getVolume() { return volume; }
        public int getVolumeMax() { return maximum; }
        public int getVolumeHandling() { return handling; }
        public void requestSetVolume(int value) {}
        public void requestUpdateVolume(int delta) {}
        public boolean isEnabled() { return true; }
        public boolean isConnecting() { return false; }
        public boolean isSelected() { return selected; }
        public boolean isDefault() { return category != null && category.owner.local == this; }
    }
    public abstract static class VolumeCallback {
        public abstract void onVolumeUpdateRequest(RouteInfo route, int direction);
        public abstract void onVolumeSetRequest(RouteInfo route, int volume);
    }
    public static class UserRouteInfo extends RouteInfo {
        private VolumeCallback listener;
        UserRouteInfo(RouteCategory category) { this.category = category; playback = 1; }
        public int getSupportedTypes() { return ROUTE_TYPE_USER; }
        public void setName(CharSequence value) { name = value; }
        public void setDescription(CharSequence value) { description = value; }
        public void setStatus(CharSequence value) { status = value; }
        public void setIconDrawable(Drawable value) { icon = value; }
        public void setPlaybackType(int value) { playback = value; }
        public void setPlaybackStream(int value) { stream = value; }
        public void setVolumeHandling(int value) { handling = value; }
        public void setVolumeMax(int value) { maximum = Math.max(0, value); setVolume(volume); }
        private int clamp(int value) { return Math.max(0, Math.min(maximum, value)); }
        public void setVolume(int value) {
            if (volume == clamp(value)) return;
            volume = clamp(value);
            MediaRouter owner = category.owner;
            if (owner.routes.contains(this))
                for (Callback cb : owner.interested(this)) cb.onRouteVolumeChanged(owner, this);
        }
        public void setVolumeCallback(VolumeCallback value) { listener = value; }
        public void requestSetVolume(int value) {
            if (handling == 1 && listener != null) listener.onVolumeSetRequest(this, clamp(value));
        }
        public void requestUpdateVolume(int delta) {
            if (handling == 1 && listener != null) listener.onVolumeUpdateRequest(this, delta);
        }
    }
    public static class RouteGroup extends RouteInfo {}
    public abstract static class Callback {
        public abstract void onRouteSelected(MediaRouter r, int types, RouteInfo route);
        public abstract void onRouteUnselected(MediaRouter r, int types, RouteInfo route);
        public abstract void onRouteAdded(MediaRouter r, RouteInfo route);
        public abstract void onRouteRemoved(MediaRouter r, RouteInfo route);
        public abstract void onRouteChanged(MediaRouter r, RouteInfo route);
        public abstract void onRouteGrouped(MediaRouter r, RouteInfo route, RouteGroup group, int index);
        public abstract void onRouteUngrouped(MediaRouter r, RouteInfo route, RouteGroup group);
        public abstract void onRouteVolumeChanged(MediaRouter r, RouteInfo route);
        public void onRoutePresentationDisplayChanged(MediaRouter r, RouteInfo route) {}
    }
    public static class SimpleCallback extends Callback {
        public void onRouteSelected(MediaRouter r, int types, RouteInfo route) {}
        public void onRouteUnselected(MediaRouter r, int types, RouteInfo route) {}
        public void onRouteAdded(MediaRouter r, RouteInfo route) {}
        public void onRouteRemoved(MediaRouter r, RouteInfo route) {}
        public void onRouteChanged(MediaRouter r, RouteInfo route) {}
        public void onRouteGrouped(MediaRouter r, RouteInfo route, RouteGroup group, int index) {}
        public void onRouteUngrouped(MediaRouter r, RouteInfo route, RouteGroup group) {}
        public void onRouteVolumeChanged(MediaRouter r, RouteInfo route) {}
    }
}
