#!/bin/sh
# 以公開的 APK 結構與虛構授權範圍測試，不讀取 Android 帳號或金庫。
set -eu
root=$(CDPATH='' cd "$(dirname "$0")/../../.." && pwd)
apk=${1:?請提供已簽署的 Google.apk}
sdk=${ANDROID_HOME:-$HOME/Library/Android/sdk}
tools=$sdk/build-tools/${ANDROID_BUILD_TOOLS:-36.0.0}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$tools/apksigner" verify "$apk"
"$tools/aapt2" dump permissions "$apk" > "$work/permissions"
grep -qx 'package: os.agentic.accounts' "$work/permissions"
if grep -q 'uses-permission:' "$work/permissions"; then exit 1; fi
"$tools/aapt2" dump xmltree "$apk" --file AndroidManifest.xml > "$work/manifest"
for item in 'GoogleAccount$Linked' 'GoogleAccount$Authorized' 'GoogleAccount'; do
    grep -Fq "\"os.agentic.accounts.$item\"" "$work/manifest"
done
grep -Fq 'com.google.android.gms.version' "$work/manifest"
grep -q 'allowBackup.*=false' "$work/manifest"
cat > "$work/Check.java" <<'JAVA'
package os.agentic.accounts;
import java.util.List;
public final class Check {
    public static void main(String[] args) {
        String email="https://www.googleapis.com/auth/userinfo.email";
        assert EmailGrant.permitted(List.of(email));
        assert EmailGrant.permitted(List.of("email","openid"));
        assert !EmailGrant.permitted(null);
        assert !EmailGrant.permitted(List.of());
        assert !EmailGrant.permitted(List.of("openid"));
        assert !EmailGrant.permitted(List.of("profile"));
        assert !EmailGrant.permitted(List.of(email,"https://www.googleapis.com/auth/drive"));
    }
}
JAVA
"$JAVA_HOME/bin/javac" --release 11 -d "$work" "$root/linux/waydroid/account/EmailGrant.java" "$work/Check.java"
"$JAVA_HOME/bin/java" -ea -cp "$work" os.agentic.accounts.Check
echo '帳號元件簽章、權限、狀態元件及七組授權範圍檢查通過。'
