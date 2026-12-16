#!/bin/sh
# 在隔離命名空間測試標準 Lambda 呼叫，不替換主機 JDK。
set -eu
src=$(cd "$(dirname "$0")/../scripts/android/compat/java/lang/invoke" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed 's/^package java.lang.invoke;/package test; import java.lang.invoke.*;/' "$src/LambdaMetafactory.java" >"$tmp/LambdaMetafactory.java"
cat >"$tmp/Smoke.java" <<'JAVA'
package test;
import java.lang.invoke.*;
import java.time.*;
import java.time.temporal.*;
import java.util.function.IntUnaryOperator;
import static java.lang.invoke.MethodType.methodType;
public class Smoke {
    static int add(int lhs, int rhs) { return lhs + rhs; }
    public static void main(String[] args) throws Throwable {
        var lookup = MethodHandles.lookup();
        var query = methodType(ZoneId.class, TemporalAccessor.class);
        var constant = LambdaMetafactory.metafactory(lookup, "queryFrom", methodType(TemporalQuery.class),
                methodType(Object.class, TemporalAccessor.class), lookup.findStatic(ZoneId.class, "from", query), query);
        TemporalQuery<?> zone = (TemporalQuery<?>)constant.getTarget().invokeExact();
        assert zone.queryFrom(ZonedDateTime.now(ZoneOffset.UTC)).equals(ZoneOffset.UTC);
        var cmp = methodType(int.class, int.class, int.class);
        var order = LambdaMetafactory.typedMetafactory(lookup, "compare", methodType(java.util.Comparator.class),
                methodType(int.class, Object.class, Object.class), lookup.findStatic(Integer.class, "compare", cmp),
                methodType(int.class, Integer.class, Integer.class), 5, 0);
        @SuppressWarnings("unchecked")
        java.util.Comparator<Integer> comparator = (java.util.Comparator<Integer>)order.getTarget().invokeExact();
        assert comparator.compare(3, 4) < 0;
        var unary = methodType(int.class, int.class);
        var factory = LambdaMetafactory.metafactory(lookup, "applyAsInt", methodType(IntUnaryOperator.class, int.class),
                unary, lookup.findStatic(Smoke.class, "add", methodType(int.class,int.class,int.class)), unary);
        IntUnaryOperator op = (IntUnaryOperator)factory.getTarget().invokeExact(3);
        assert op.applyAsInt(9) == 12 && op.equals(op);
    }
}
JAVA
javac -d "$tmp" "$tmp/LambdaMetafactory.java" "$tmp/Smoke.java"
java -ea -cp "$tmp" test.Smoke
