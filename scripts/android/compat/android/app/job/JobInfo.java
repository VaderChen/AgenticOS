package android.app.job;

public class JobInfo {
    long periodicMillis;
    public native int getId(); // 沿用 ATL 原實作
    public long getIntervalMillis() { return periodicMillis; }
    public boolean isPeriodic() { return periodicMillis > 0; }
}
