#!/bin/sh
# 直接測試重建後的轉換器，包含合法註解、衝突註解與損壞的類別定義。
set -eu
jar=${1:?請傳入重建後的 dex2jvm.jar}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cat >"$work/FlagsSmoke.java" <<'JAVA'
package io.github.kksimp.dex2jvm;

import java.lang.reflect.Modifier;

public class FlagsSmoke {
    public static void main(String[] args) {
        int mask = Modifier.FINAL | Modifier.ABSTRACT;
        int cases = 0;
        for (int def : new int[]{0, Modifier.FINAL, Modifier.ABSTRACT, mask}) {
            for (int flags = 0; flags <= 0xffff; flags++) {
                int actual = DexConverter.innerFlags(def | Modifier.PUBLIC, flags);
                int expected = Modifier.isFinal(flags) && Modifier.isAbstract(flags)
                    ? (flags & ~mask) | def : flags;
                if (actual != expected) throw new AssertionError(def + "/" + flags);
                cases++;
            }
        }
        System.out.println("內部類別旗標驗證通過，共 " + cases + " 組");
    }
}
JAVA
javac --release 25 -proc:none -encoding UTF-8 -cp "$jar" -d "$work" "$work/FlagsSmoke.java"
java -cp "$work:$jar" io.github.kksimp.dex2jvm.FlagsSmoke
