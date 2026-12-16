package android.net;

public abstract class NetworkInfo {
    public enum DetailedState {
        IDLE, SCANNING, CONNECTING, AUTHENTICATING, OBTAINING_IPADDR, CONNECTED,
        SUSPENDED, DISCONNECTING, DISCONNECTED, FAILED, BLOCKED, VERIFYING_POOR_LINK,
        CAPTIVE_PORTAL_CHECK
    }
    // State 與 getState 只供編譯，部署時沿用 ATL 的實際狀態。
    public enum State { CONNECTING, CONNECTED, SUSPENDED, DISCONNECTING, DISCONNECTED, UNKNOWN }
    public abstract State getState();
    public DetailedState getDetailedState() {
        State state = getState();
        if (state == null || state == State.UNKNOWN) return DetailedState.IDLE;
        return DetailedState.valueOf(state.name());
    }
}
