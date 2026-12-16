package android.media;

// 僅影響這個 APK 內的 PCM 輸出，不經由主機的 ALSA 主音量。
public class AudioManager {
    static final class Streams {
        static final int[] levels = new int[16];
        static final boolean[] muted = new boolean[levels.length];
        static { java.util.Arrays.fill(levels, 100); }

        static int index(int type) {
            if (type == Integer.MIN_VALUE || type == -1) return 3;
            if (type < 0 || type >= levels.length) throw new IllegalArgumentException("未知音訊串流");
            return type;
        }

        static synchronized int level(int type) {
            int i = index(type);
            return muted[i] ? 0 : levels[i];
        }
    }

    public int getStreamMinVolume(int type) { return 0; }
    public int getStreamVolume(int type) { return Streams.level(type); }
    public boolean isStreamMute(int type) { return Streams.level(type) == 0; }

    public void setStreamMute(int type, boolean mute) {
        synchronized (Streams.class) {
            Streams.muted[Streams.index(type)] = mute;
        }
    }

    public void setStreamVolume(int type, int level, int flags) {
        synchronized (Streams.class) {
            Streams.levels[Streams.index(type)] = Math.max(0, Math.min(100, level));
        }
    }
}
