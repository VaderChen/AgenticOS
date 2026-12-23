package org.example.navigation;

import java.lang.annotation.Annotation;
import java.lang.annotation.Inherited;
import java.lang.annotation.Retention;
import java.lang.annotation.RetentionPolicy;
import java.lang.reflect.Method;

final class Annotations {
    enum Tag { A, B }
    @Retention(RetentionPolicy.RUNTIME)
    @interface Nested { int value(); }
    @Inherited
    @Retention(RetentionPolicy.RUNTIME)
    @interface Info {
        String value();
        int count() default -2;
        Tag tag() default Tag.B;
        Class<?> type() default String.class;
        Nested nested() default @Nested(3);
        long[] numbers() default { 1, 0x123456789L };
    }
    @Retention(RetentionPolicy.CLASS)
    @interface Hidden {}

    @Info("base") @Nested(2) @Hidden
    static class Base {
        @Info("field") public String title;
        @Nested(5) public Base(@Nested(6) int n) {}
        @Info(value="first", count=9, nested=@Nested(12)) @Hidden
        public void select(@Info("parameter") String x, int n) {}
        @Nested(8) public void select(int n) {}
    }

    static class Child extends Base { Child() { super(1); } }
    @Info("override")
    static class OverrideChild extends Child {}

    static void exercise() {
        try {
            Storage.check(Info.class.isAnnotation() && !Child.class.isAnnotation(), "註解類別旗標");
            Storage.check(Child.class.getDeclaredAnnotations().length == 0 &&
                    !Child.class.isAnnotationPresent(Nested.class) &&
                    Child.class.getAnnotations().length == 1 &&
                    Child.class.getAnnotation(Info.class).value().equals("base") &&
                    OverrideChild.class.getAnnotations().length == 1 &&
                    OverrideChild.class.getAnnotation(Info.class).value().equals("override"), "註解繼承與遮蓋");
            Storage.check(android.view.View.class.getAnnotation(Info.class)==null &&
                    !android.widget.FrameLayout.class.isAnnotationPresent(Info.class) &&
                    Object.class.getDeclaredAnnotation(Nested.class)==null &&
                    String.class.getMethod("length").getAnnotation(Info.class)==null,
                    "平台類別及方法不含套件定義的註解");
            Storage.check(Base.class.getAnnotations().length == 2 &&
                    !Base.class.isAnnotationPresent(Hidden.class), "不應公開建置期或系統註解");
            Info f = Base.class.getDeclaredField("title").getDeclaredAnnotation(Info.class);
            long[] values = f.numbers();
            values[0] = 11;
            Storage.check(f.value().equals("field") && f.annotationType() == Info.class &&
                    f.count() == -2 && f.type() == String.class && f.tag() == Tag.B &&
                    f.nested().value() == 3 && f.numbers()[0] == 1 && values[1] == 0x123456789L,
                    "欄位註解或預設值錯誤");
            Method count = Info.class.getDeclaredMethod("count");
            Storage.check(((Integer)count.getDefaultValue()).intValue() == -2 &&
                    ((Integer)count.invoke(f)).intValue() == -2, "反射註解預設值");
            Method m = Base.class.getDeclaredMethod("select", String.class, int.class);
            Annotation[] all = m.getAnnotations();
            Info info = (Info)all[0];
            all[0] = null;
            Storage.check(all.length == 1 && info.value().equals("first") && info.count() == 9 &&
                    info.nested().value() == 12 && m.getAnnotations()[0] != null, "方法註解與陣列隔離");
            Annotation[][] params = m.getParameterAnnotations();
            Storage.check(params.length == 2 && params[1].length == 0 &&
                    ((Info)params[0][0]).value().equals("parameter"), "參數註解位置");
            Method other = Base.class.getDeclaredMethod("select", int.class);
            Storage.check(!other.isAnnotationPresent(Info.class) &&
                    other.getAnnotation(Nested.class).value() == 8 &&
                    other.getParameterAnnotations()[0].length == 0, "方法多載");
            Storage.check(Base.class.getConstructor(int.class).getAnnotation(Nested.class).value() == 5 &&
                    ((Nested)Base.class.getConstructor(int.class).getParameterAnnotations()[0][0]).value() == 6,
                    "建構子註解");
        } catch (ReflectiveOperationException ex) {
            throw new IllegalStateException(ex);
        }
    }
}
