package android.net;

// 描述請求的篩選條件，實際網路狀態由 ATL 的 ConnectivityManager 提供。
public final class NetworkRequest {
    private final long capabilities;
    private final long transports;
    private static final long DEFAULTS = (1L << 13) | (1L << 14) | (1L << 15);

    public NetworkRequest() { this(DEFAULTS, 0); }
    private NetworkRequest(long capabilities, long transports) {
        this.capabilities = capabilities;
        this.transports = transports;
    }
    public boolean hasCapability(int id) { return contains(capabilities, id); }
    public boolean hasTransport(int id) { return contains(transports, id); }
    private static boolean contains(long mask, int id) {
        return id >= 0 && id < 64 && (mask & (1L << id)) != 0;
    }
    private static int[] indices(long mask) {
        int[] values = new int[Long.bitCount(mask)];
        for (int i = 0; mask != 0; mask &= mask - 1) values[i++] = Long.numberOfTrailingZeros(mask);
        return values;
    }
    public int[] getCapabilities() { return indices(capabilities); }
    public int[] getTransportTypes() { return indices(transports); }

    public static class Builder {
        private long capabilities = DEFAULTS;
        private long transports;
        public Builder() {}
        public Builder(NetworkRequest request) {
            capabilities = request.capabilities;
            transports = request.transports;
        }
        private static long bit(int id, int max) {
            if (id < 0 || id > max) throw new IllegalArgumentException();
            return 1L << id;
        }
        public Builder addCapability(int id) { capabilities |= bit(id, 35); return this; }
        public Builder removeCapability(int id) { capabilities &= ~bit(id, 35); return this; }
        public Builder clearCapabilities() { capabilities = 0; return this; }
        public Builder addTransportType(int id) { transports |= bit(id, 9); return this; }
        public Builder removeTransportType(int id) { transports &= ~bit(id, 9); return this; }
        public NetworkRequest build() { return new NetworkRequest(capabilities, transports); }
    }
}
