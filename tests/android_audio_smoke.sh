#!/bin/sh
# 用記憶體接收器取代 JNI，核對 PCM 資料與回傳單位。
set -eu
src=$(cd "$(dirname "$0")/../scripts/android/compat/android/media" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -e 's/private float volume;/float volume = 1f; short[] result;/' \
    -e 's/private native int native_write(byte\[\].*/private int native_write(byte[] data, int offset, int frames, float gain) { assert gain == 1f; return frames; }/' \
    -e 's/private native int native_write(short\[\].*/private int native_write(short[] data, int offset, int frames, float gain) { assert gain == 1f; result = java.util.Arrays.copyOfRange(data, offset, offset + frames * channels); return frames; }/' \
    "$src/AudioTrack.java" >"$tmp/AudioTrack.java"
cat >"$tmp/AudioSmoke.java" <<'JAVA'
package android.media;
import java.util.Arrays;
public class AudioSmoke {
    public static void main(String[] args) {
        AudioManager m = new AudioManager();
        AudioTrack t = new AudioTrack();
        t.channels = 1;
        t.streamType = 3;
        short[] data = {7, -500, 1000};
        m.setStreamVolume(3, 50, 0);
        m.setStreamMute(3, true);
        assert m.isStreamMute(3) && m.getStreamVolume(3) == 0 && !m.isStreamMute(4);
        assert t.write(data, 1, 2) == 2 && Arrays.equals(t.result, new short[]{0,0});
        m.setStreamMute(3, false);
        assert m.getStreamVolume(3) == 50;
        t.volume = 0.5f;
        assert t.write(data, 1, 2) == 2 && Arrays.equals(t.result, new short[]{-125,250});
        assert Arrays.equals(data, new short[]{7,-500,1000});
        t.channels = 2;
        assert t.write(new byte[]{7,0,-128,0,64,1},1,5) == 4;
        assert Arrays.equals(t.result,new short[]{-8192,4096});
        t.channels = 6;
        assert t.write(new short[]{4,8,12,16,20,24,28},0,7) == 6;
        assert Arrays.equals(t.result,new short[]{1,2,3,4,5,6});
        assert t.write(data,1,Integer.MAX_VALUE) == -2;
        assert t.write(data,0,3) == 0;
        t.streamType = 4;
        t.volume = 1f;
        assert t.write(new byte[12], 0, 12) == 12;
    }
}
JAVA
javac -d "$tmp" "$src/AudioManager.java" "$tmp/AudioTrack.java" "$tmp/AudioSmoke.java"
java -ea -cp "$tmp" android.media.AudioSmoke
