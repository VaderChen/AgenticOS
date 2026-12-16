package android.media;

// 合併後沿用 ATL 的欄位及 JNI。原生縮放固定假設雙聲道，改在此依實際聲道處理。
public class AudioTrack {
    int streamType, channels;
    private int playbackHeadPosition;
    private float volume;
    private native int native_write(byte[] data, int offset, int frames, float gain);
    private native int native_write(short[] data, int offset, int frames, float gain);

    static final class PCM {
        static final ThreadLocal<short[]> scratch = new ThreadLocal<>();
        static short[] buffer(int count) {
            short[] data = scratch.get();
            if (data == null || data.length < count) {
                data = new short[count];
                if (count <= 65536) scratch.set(data);
            }
            return data;
        }
    }

    private float gain() {
        return Math.min(1f, Math.max(0f, volume)) * AudioManager.Streams.level(streamType) / 100f;
    }

    private int completed(int frames, int stride) {
        if (frames <= 0) return frames;
        playbackHeadPosition += frames;
        return frames * stride;
    }

    public int write(byte[] data, int offset, int size) {
        if (data == null || offset < 0 || size < 0 || offset > data.length - size || channels <= 0) return -2;
        int frames = size / 2 / channels;
        if (frames == 0) return 0;
        float scale = gain();
        if (scale == 1f) return completed(native_write(data, offset, frames, 1f), channels * 2);
        int count = frames * channels;
        short[] out = PCM.buffer(count);
        for (int i = 0; i < count; ++i, offset += 2) {
            int value = (data[offset] & 255) | (data[offset + 1] << 8);
            out[i] = (short)(value * scale);
        }
        return completed(native_write(out, 0, frames, 1f), channels * 2);
    }

    public int write(short[] data, int offset, int size) {
        if (data == null || offset < 0 || size < 0 || offset > data.length - size || channels <= 0) return -2;
        int frames = size / channels;
        if (frames == 0) return 0;
        float scale = gain();
        if (scale == 1f) return completed(native_write(data, offset, frames, 1f), channels);
        int count = frames * channels;
        short[] out = PCM.buffer(count);
        for (int i = 0; i < count; ++i) out[i] = (short)(data[offset + i] * scale);
        return completed(native_write(out, 0, frames, 1f), channels);
    }
}
