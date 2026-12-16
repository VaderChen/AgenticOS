package android.app.job;

import android.net.Network;

public class JobParameters {
    JobInfo jobInfo;
    public int getJobId() { return jobInfo.getId(); }
    // ATL 排程器未替工作指定專用網路，也未記錄停止原因。
    public Network getNetwork() { return null; }
    public int getStopReason() { return 0; }
}
