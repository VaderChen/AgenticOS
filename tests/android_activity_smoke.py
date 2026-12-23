#!/usr/bin/env python3
"""只在產生測試 APK 時使用 Android 建置工具，執行測試只呼叫 AgenticOS。"""
import argparse
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


def build(sdk, tmp):
    tools = sorted((sdk / "build-tools").glob("*/d8"))[-1].parent
    android = sdk / "platforms/android-36/android.jar"
    legacy = android.parent / "optional/org.apache.http.legacy.jar"
    manifest = tmp / "AndroidManifest.xml"
    manifest.write_text("""<manifest package="org.example.navigation" android:versionCode="1"
        xmlns:android="http://schemas.android.com/apk/res/android">
      <uses-sdk android:minSdkVersion="28" android:targetSdkVersion="28"/>
      <uses-permission android:name="android.permission.WAKE_LOCK"/>
      <permission android:name="org.example.navigation.PRIVATE" android:protectionLevel="signature"/>
      <uses-permission android:name="org.example.navigation.PRIVATE"/>
      <permission android:name="org.example.navigation.UNUSED" android:protectionLevel="signature"/>
      <permission android:name="org.example.navigation.DANGER" android:protectionLevel="dangerous"/>
      <uses-permission android:name="org.example.navigation.DANGER"/>
      <uses-permission android:name="org.example.navigation.UNKNOWN"/>
      <uses-permission android:name="android.permission.ACCESS_WIFI_STATE"/>
      <uses-permission android:name="android.permission.ACCESS_NETWORK_STATE" android:maxSdkVersion="27"/>
      <application android:theme="@style/Main" android:label="Navigation">
        <uses-library android:name="org.apache.http.legacy" android:required="false"/>
        <meta-data android:name="example" android:value="17"/>
        <meta-data android:name="title" android:value="sample"/>
        <activity android:name=".First" android:screenOrientation="landscape" android:label="Home" android:exported="true">
          <meta-data android:name="example" android:value="25"/>
          <intent-filter><action android:name="android.intent.action.MAIN"/>
          <category android:name="android.intent.category.LAUNCHER"/></intent-filter>
          <intent-filter><action android:name="android.intent.action.VIEW"/>
            <category android:name="android.intent.category.DEFAULT"/>
            <data android:scheme="https"/>
            <data android:host="*.example.org" android:port="8443"/>
            <data android:pathPrefix="/open/"/>
            <data android:pathPattern="/watch/.*"/>
          </intent-filter>
          <intent-filter><action android:name="android.intent.action.VIEW"/>
            <category android:name="android.intent.category.DEFAULT"/>
            <data android:mimeType="video/*"/>
          </intent-filter>
        </activity>
        <activity android:name="First$Next" android:theme="@style/Child" android:exported="false"/>
        <activity android:name=".First$Hidden" android:enabled="false"/>
        <receiver android:name=".Reminder" android:enabled="false" android:exported="false">
          <intent-filter><action android:name="org.example.REMIND"/></intent-filter>
          <meta-data android:name="receiver" android:value="49"/>
        </receiver>
        <provider android:name=".InfoProvider" android:authorities="org.example.notes;org.example.aux"
            android:exported="false" android:readPermission="org.example.READ"/>
        <provider android:name=".DisabledProvider" android:authorities="org.example.disabled"
            android:exported="false" android:enabled="false"/>
        <service android:name=".First$Bound" android:exported="false"/>
        <service android:name=".Helper" android:exported="false">
          <intent-filter><action android:name="example.WORK"/>
          <category android:name="android.intent.category.DEFAULT"/></intent-filter>
        </service>
      </application></manifest>""")
    res = tmp / "res"
    (res / "layout").mkdir(parents=True)
    fonts = Path(__file__).resolve().parents[1] / "assets/fonts/noto"
    (res / "font").mkdir()
    (res / "font/sample.ttf").write_bytes((fonts / "NotoSans.ttf").read_bytes())
    (res / "font/family.xml").write_text("""<font-family xmlns:android="http://schemas.android.com/apk/res/android">
        <font android:font="@font/sample" android:fontStyle="italic" android:fontWeight="700"/>
        <font android:font="@font/sample" android:fontStyle="normal" android:fontWeight="400"/>
    </font-family>""")
    (res / "layout/themed.xml").write_text("""<TextView xmlns:android="http://schemas.android.com/apk/res/android"
      android:layout_width="match_parent" android:layout_height="wrap_content"
      android:width="52px" android:height="39px"
      android:alpha="0.375" android:background="?android:attr/windowBackground" android:textColor="?attr/testInk"/>""")
    (res / "layout/lazy.xml").write_text("""<FrameLayout xmlns:android="http://schemas.android.com/apk/res/android"
        android:layout_width="match_parent" android:layout_height="match_parent">
        <View android:layout_width="1dp" android:layout_height="2dp" />
        <ViewStub android:id="@+id/placeholder" android:layout="@layout/parameters" android:inflatedId="@+id/inserted"
            android:layout_width="56dp" android:layout_height="12dp"/>
        </FrameLayout>""")
    (res / "layout/combined.xml").write_text("""<merge xmlns:android="http://schemas.android.com/apk/res/android">
        <include layout="@layout/parameters" android:id="@+id/first_merged"/>
        <View android:layout_width="match_parent" android:layout_height="match_parent" android:id="@+id/second_merged"/>
        </merge>""")
    (res / "layout/hierarchy.xml").write_text("""<view xmlns:android="http://schemas.android.com/apk/res/android"
        class="org.example.navigation.First$ObserveChildren" android:layout_width="match_parent" android:layout_height="match_parent">
        <view class="org.example.navigation.First$ObserveChildren" android:layout_width="match_parent" android:layout_height="match_parent">
            <include layout="@layout/parameters" android:id="@+id/observed"/>
        </view>
        </view>""")
    (res / "layout/reused.xml").write_text("""<FrameLayout xmlns:android="http://schemas.android.com/apk/res/android"
        android:layout_width="match_parent" android:layout_height="match_parent">
        <include layout="@layout/parameters" android:id="@+id/local_one" android:visibility="invisible"
            android:layout_width="31dp" android:layout_height="13dp" android:layout_gravity="bottom"/>
        <include layout="@layout/parameters" android:id="@+id/local_two" android:visibility="gone" android:layout_width="19dp"/>
        <include layout="@layout/parameters" android:id="@+id/local_three"/>
        </FrameLayout>""")
    (res / "layout/parameters.xml").write_text(
        '<View xmlns:android="http://schemas.android.com/apk/res/android" android:layout_width="43dp" android:layout_height="25dp" android:layout_marginTop="7dp"/>')
    (res / "layout/factory.xml").write_text(
        '<View xmlns:android="http://schemas.android.com/apk/res/android" android:clickable="true" android:padding="3.75dp"/>')
    (res / "color").mkdir()
    (res / "color/selector.xml").write_text("""<selector
        xmlns:android="http://schemas.android.com/apk/res/android">
        <item android:state_enabled="false" android:color="?android:attr/windowBackground" android:alpha="0.5"/>
        <item android:color="@color/theme_color"/>
        </selector>""")
    (res / "anim").mkdir()
    (res / "anim/opacity.xml").write_text("""<alpha xmlns:android="http://schemas.android.com/apk/res/android"
        android:duration="120" android:startOffset="20" android:fromAlpha="0.2" android:toAlpha="0.8"
        android:interpolator="@android:anim/linear_interpolator" android:fillAfter="true"/>""")
    (res / "animator").mkdir()
    (res / "anim/zoom.xml").write_text("""<set xmlns:android="http://schemas.android.com/apk/res/android"
        android:interpolator="@android:anim/linear_interpolator" android:shareInterpolator="true">
        <alpha android:duration="60" android:fromAlpha="0" android:toAlpha="1"/>
        <scale android:duration="120" android:fromXScale="0" android:toXScale="1"
            android:fromYScale="0" android:toYScale="1" android:pivotX="50%" android:pivotY="50%"/>
        </set>""")
    (res / "animator/raise_view.xml").write_text("""<objectAnimator
        xmlns:android="http://schemas.android.com/apk/res/android"
        android:propertyName="elevation" android:duration="25" android:valueTo="7dp"/>""")
    (res / "animator/select_height.xml").write_text("""<selector
        xmlns:android="http://schemas.android.com/apk/res/android">
        <item android:state_pressed="true" android:animation="@animator/raise_view"/>
        <item><objectAnimator android:propertyName="elevation" android:valueTo="2.0" android:valueType="floatType"/></item>
        </selector>""")
    (res / "xml").mkdir()
    (res / "xml/test.xml").write_text("""<root xmlns:android="http://schemas.android.com/apk/res/android"
        android:name="platform" name="local" android:enabled="true" android:id="@+id/unit" android:color="@color/theme_color">
        <entry android:name="child">測試漢字</entry>
        <empty/>
    </root>""")
    (res / "drawable").mkdir()
    for name, solid in [("clear_shape", ""), ("solid_shape", '<solid android:color="#ffff0000"/>')]:
        (res / f"drawable/{name}.xml").write_text(f"""<shape xmlns:android="http://schemas.android.com/apk/res/android">
            <corners android:topLeftRadius="8dp"/>{solid}
        </shape>""")
    (res / "color/icon_tint.xml").write_text("""<selector xmlns:android="http://schemas.android.com/apk/res/android">
        <item android:color="#ff0000"/>
    </selector>""")
    (res / "drawable/icon.xml").write_text("""<vector
        xmlns:android="http://schemas.android.com/apk/res/android"
        android:width="8dp" android:height="8dp"
        android:viewportWidth="8" android:viewportHeight="8" android:tint="@color/icon_tint">
        <path android:fillColor="#0000ff" android:pathData="M0,0 L8,0 L8,8 Z"/>
    </vector>""")
    (res / "drawable/fade.xml").write_text("""<shape xmlns:android="http://schemas.android.com/apk/res/android">
        <gradient android:startColor="#ff000000" android:centerColor="#80000000"
             android:endColor="@android:color/transparent" android:angle="270" android:centerY="75%"/>
    </shape>""")
    (res / "drawable/layer_smoke.xml").write_text("""<layer-list xmlns:android="http://schemas.android.com/apk/res/android">
        <item android:drawable="@drawable/icon"/>
    </layer-list>""")
    (res / "drawable/motion.xml").write_text("""<animated-vector xmlns:android="http://schemas.android.com/apk/res/android"
        android:drawable="@drawable/point">
        <target android:name="bar" android:animation="@animator/shift"/>
    </animated-vector>""")
    (res / "drawable/point.xml").write_text("""<vector xmlns:android="http://schemas.android.com/apk/res/android"
        android:width="8dp" android:height="8dp" android:viewportWidth="8" android:viewportHeight="8">
        <path android:name="bar" android:fillColor="#ff229955" android:pathData="M0,0 L4,0 L4,8 L0,8 Z"/>
    </vector>""")
    (res / "animator/shift.xml").write_text("""<objectAnimator xmlns:android="http://schemas.android.com/apk/res/android"
        android:propertyName="pathData" android:valueType="pathType" android:duration="2000"
        android:valueFrom="M0,0 L4,0 L4,8 L0,8 Z" android:valueTo="M4,0 L8,0 L8,8 L4,8 Z"/>""")
    (res / "values").mkdir()
    for qualifier, word in [("", "default"), ("-zh-rTW", "繁體"), ("-zh-rCN", "简体"), ("-ja", "日本語"), ("-ko", "한국어")]:
        folder = res / ("values" + qualifier)
        folder.mkdir(exist_ok=True)
        (folder / "locale.xml").write_text(f'<resources><string name="language_probe">{word}</string></resources>')
    (res / "values-night").mkdir()
    for folder, color in [("values","#334455"),("values-night","#112244")]:
        (res / folder / "colors.xml").write_text(
            f'<resources><color name="theme_color">{color}</color></resources>')
    (res / "values/styles.xml").write_text("""<resources>
        <string name="one_second">%1$d second</string>
        <plurals name="seconds">
            <item quantity="other">%1$d seconds</item>
            <item quantity="one">@string/one_second</item>
        </plurals>
        <plurals name="fallback_count"><item quantity="other">items</item></plurals>
        <string-array name="labels"><item>first</item><item>@string/language_probe</item></string-array>
        <style name="Choice"><item name="android:entries">@array/labels</item></style>
        <array name="varied">
            <item>13dp</item><item>@color/theme_color</item><item>@null</item><item>8</item>
        </array>
        <attr name="inheritedStyle" format="reference"/>
        <attr name="fullStyle" format="reference"/>
        <fraction name="own_ratio">25%</fraction>
        <fraction name="parent_ratio">50%p</fraction>
        <attr name="testRatio" format="fraction"/>
        <attr name="testInk" format="color"/>
        <style name="Inherited" parent="Child"/>
        <style name="LabelBase">
          <item name="android:textColor">#112233</item>
          <item name="android:textSize">19sp</item>
          <item name="android:textStyle">bold</item>
        </style>
        <style name="LabelChild" parent="LabelBase">
          <item name="android:textColorHint">#445566</item>
          <item name="android:textAllCaps">true</item>
        </style>
        <style name="WithFont"><item name="android:fontFamily">@font/family</item></style>
        <style name="Overlay">
          <item name="inheritedStyle">@style/Inherited</item>
          <item name="fullStyle">@style/Child</item>
        </style>
        <style name="Main"><item name="android:windowNoTitle">true</item>
        <item name="testRatio">@fraction/parent_ratio</item>
        <item name="testInk">@color/theme_color</item>
        <item name="android:windowBackground">#112233</item></style>
        <style name="Child" parent="Main">
          <item name="android:textAppearance">@style/LabelChild</item>
          <item name="android:windowNoTitle">false</item>
        </style>
    </resources>""")
    apk = tmp / "activity.apk"
    subprocess.run([tools / "aapt", "package", "-M", manifest, "-I", android, "-S", res, "-m", "-J", tmp, "-F", apk],
                   check=True)
    # android.support 是 APK 自行提供的程式庫。不可因名稱前綴而當成 Android 內建類別。
    # 只提供給 javac 的選用類別。DEX 不封裝它，以測試應用能否接住真正的連結失敗。
    optional = tmp / "OptionalComponent.java"
    optional.write_text("""package org.example.optional;
public class OptionalComponent {
    public static int version() { return 29; }
}""")
    support = tmp / "PackagedView.java"
    support.write_text("""package android.support.example;
public class PackagedView extends android.view.View {
    public static int calls;
    private final int extra;
    public PackagedView(android.content.Context context){super(context);extra=23;calls++;}
    public int extra(){return extra;}
}
""")
    codec = os.getenv("AOS_ANDROID_CODEC_SMOKE") == "1"
    fixture = tmp / "CodecFixture.java"
    fixture.write_text("package org.example.navigation; final class CodecFixture { static final boolean ENABLED=" +
                       str(codec).lower() + "; }")
    src = Path(__file__).with_name("android_activity") / "First.java"
    javac = Path(os.environ["JAVA_HOME"]) / "bin/javac" if os.getenv("JAVA_HOME") else "javac"
    subprocess.run([javac, "--release", "8", "-encoding", "UTF-8", "-classpath", os.pathsep.join(map(str, (android, legacy))),
                    "-d", tmp, optional, support, fixture, src, src.with_name("Storage.java"), src.with_name("Annotations.java"),
                    src.with_name("RuntimeChecks.java"), src.with_name("PlatformChecks.java"), src.with_name("XmlChecks.java"), tmp / "org/example/navigation/R.java"], check=True)
    subprocess.run([tools / "d8", "--min-api", "28", "--lib", android, "--lib", legacy, "--output", tmp,
                    *sorted(p for p in tmp.rglob("*.class") if p.name != "OptionalComponent.class")], check=True)
    # 先完成主程式打包前的 DEX 編譯，再獨立建置動態載入的類別。
    extension = tmp / "Extra.java"
    extension.write_text("""package org.example.child;
        public class Extra {
            static int base = 64;
            public static int count() { return base + 19; }
        }
        class PathExtra { }""")
    subprocess.run([javac, "--release", "8", "-d", tmp, extension], check=True)
    jar = tmp / "extra.jar"
    subprocess.run([tools / "d8", "--min-api", "28", "--lib", android, "--output", jar,
                    tmp / "org/example/child/Extra.class"], check=True)
    path_jar = tmp / "path.jar"
    subprocess.run([tools / "d8", "--min-api", "28", "--lib", android, "--output", path_jar,
                    tmp / "org/example/child/PathExtra.class"], check=True)
    with ZipFile(apk, "a") as package:
        nested = io.BytesIO()
        with ZipFile(nested, "w", compression=ZIP_DEFLATED) as module:
            module.writestr("AndroidManifest.xml", package.read("AndroidManifest.xml"))
            module.writestr("data/", b"")
            module.writestr("data/value", b"X")
        package.writestr("test/nested.zip", nested.getvalue())
        if codec:
            from android_codec_smoke import units
            package.writestr("assets/frame.avc", units(0)[0])
            package.writestr("assets/tone.aac", units(2)[2])
        package.write(jar, "assets/extra.jar")
        package.write(path_jar, "assets/path.jar")
        package.write(fonts / "NotoSans.ttf", "assets/fonts/test.ttf", compress_type=ZIP_DEFLATED)
        package.write(fonts / "notosans-OFL.txt", "assets/fonts/OFL.txt")
        provider = "org.example.navigation.PlatformChecks$ServiceExample"
        package.writestr("META-INF/services/java.lang.Runnable", f"# test\n{provider} # A\n{provider}\n")
        package.write(tmp / "classes.dex", "classes.dex")
    return apk


def smoke(cli, apk):
    tap = ["--tap", "480", "270"]
    first_png, next_png = apk.with_suffix(".first.png"), apk.with_suffix(".next.png")
    wait = ["--wait-video","1"] if os.getenv("AOS_ANDROID_CODEC_SMOKE") == "1" else ["--wait-view","0x5001"]
    result = subprocess.run([cli, "--android", "--direct", apk, *wait, "--frame-png", first_png,
                             *tap, "--frame-png", next_png, *tap, *tap,
                             "--back", "--back", "--json"], capture_output=True, timeout=30,
                            env=dict(os.environ, AGENTICOS_TEST_PRIVATE="unavailable"))
    assert result.returncode == 0, (result.stdout[-1024:], result.stderr[-1024:])
    report = json.loads(result.stdout)
    print("系統語系", report["locale"])
    for tag in ["zh-TW", "zh-CN", "ja-JP", "ko-KR", "en-US"]:
        probe = subprocess.run([cli, "--android", "--direct", apk, "--locale", tag, "--json"],
                               capture_output=True, timeout=40, env=dict(os.environ, AGENTICOS_TEST_PRIVATE="unavailable"))
        data = json.loads(probe.stdout)
        assert probe.returncode == 0 and data["locale"] == tag and data["frames"], (tag, data.get("error"))
        print("資源語系", tag)
    assert report["executed"] and report["finished"] and report["engine"] == "direct"
    assert sorted(report["manifest"]["activities"]) == [
        "org.example.navigation.First", "org.example.navigation.First$Next"]
    assert report["manifest"]["uses_libraries"] == ["org.apache.http.legacy"]
    if os.getenv("AOS_ANDROID_CODEC_SMOKE") == "1":
        assert all(report["codec"][k] > 0 for k in ("audio_frames", "video_frames", "rendered")), report["codec"]
        assert report["codec"]["audio_frames"] >= 2, report["codec"]
        info = report["codec"]
        assert info["first_render_us"] == info["last_render_us"] == 56789, info
        packets = {s["mime"]: s["packets"] for s in info["streams"] if s["starts"] > 0}
        assert packets["video/avc"] >= 1 and packets["audio/mp4a-latm"] >= 2, info
        print("影音解碼", info)
    frames = report["frames"]
    first = "Lorg/example/navigation/First"
    assert [frame["activity"] for frame in frames] == [
        first + suffix for suffix in (";", "$Next;", ";", "$Next;", ";")]
    for screenshot in (first_png, next_png):
        data = screenshot.read_bytes()
        assert data[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert int.from_bytes(data[16:20], "big") == report["width"]
        assert int.from_bytes(data[20:24], "big") == report["height"]
    assert first_png.read_bytes() != next_png.read_bytes()
    for frame in (frames[1], frames[3]):
        positions = {v["id"]: v["bounds"] for v in frame["views"]}
        assert positions[0x6211] == [44, 7, 12, 10], positions
        assert positions[0x6213] == [59, 9, 8, 6], positions
        assert positions[0x6214] == [87, 15, 10, 7], positions
        assert positions[0x6216] == positions[0x6217], positions
    drawn = [f["fully_drawn_at_work_unit"] for f in frames]
    assert 0 < drawn[0] <= frames[0]["work_units"]
    assert drawn == [drawn[0], None, drawn[0], None, drawn[0]]
    assert [frame["center"] for frame in frames] == [
        [16, 32, 48], [255, 0, 0], [17, 204, 68], [58, 107, 156], [102, 51, 204]]
    print("通過二進位 XML、選用 HTTP 參數、路由與攔截器、樣式與工作佇列、訊息派送與取消、設定集合、JSON、畫面邊界、DEX 註解與反射、主執行緒等待、檔案屬性、身分集合、位元組緩衝區、RGB_565、SurfaceView 畫面與縮放、像素邊界、多維陣列、字集、可編輯文字、SQLite 建表、交易、讀寫、升版與隔離、套件資訊、Factory2、動態捷徑、環境隔離、有序集合、Activity 清單、生命週期、Intent 快照、回傳資料、取消、關閉及五個畫格")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--sdk", type=Path, default=os.getenv("ANDROID_HOME",
                        str(Path.home() / "Library/Android/sdk")))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        smoke(args.cli, build(args.sdk, Path(directory)))
