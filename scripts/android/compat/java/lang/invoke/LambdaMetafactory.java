package java.lang.invoke;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

// 僅供缺少標準 metafactory 的 ART 測試映像，保留上游其他方法。
public final class LambdaMetafactory {
    public static CallSite metafactory(MethodHandles.Lookup caller, String name, MethodType factory,
            MethodType erased, MethodHandle implementation, MethodType specialized) throws Throwable {
        Binding binding = new Binding(factory.returnType(), name, implementation, specialized);
        if (factory.parameterCount() == 0)
            return new ConstantCallSite(MethodHandles.constant(factory.returnType(), binding.create(new Object[0])));
        MethodHandle make = MethodHandles.lookup().findVirtual(Binding.class, "create",
                MethodType.methodType(Object.class, Object[].class));
        return new ConstantCallSite(make.bindTo(binding).asCollector(Object[].class,
                factory.parameterCount()).asType(factory));
    }

    // 這版核心的額外呼叫點全為可序列化標記及零個橋接，避免 ART 展開 Object... 失敗。
    public static CallSite typedMetafactory(MethodHandles.Lookup caller, String name, MethodType factory,
            MethodType erased, MethodHandle implementation, MethodType specialized,
            int flags, int bridges) throws Throwable {
        if (flags != 5 || bridges != 0) throw new UnsupportedOperationException("不支援的 Lambda 旗標");
        return metafactory(caller, name, factory, erased, implementation, specialized);
    }

    static final class Binding {
        final Class<?> target;
        final String name;
        final MethodHandle implementation;
        final MethodType specialized;
        Binding(Class<?> target, String name, MethodHandle implementation, MethodType specialized) {
            this.target = target;
            this.name = name;
            this.implementation = implementation.asFixedArity();
            this.specialized = specialized;
        }
        public Object create(Object[] captured) {
            MethodHandle bound = captured.length == 0 ? implementation :
                    MethodHandles.insertArguments(implementation, 0, captured);
            return Proxy.newProxyInstance(target.getClassLoader(), new Class<?>[]{target},
                    new Handler(name, bound.asType(specialized)));
        }
    }

    static final class Handler implements InvocationHandler {
        final String name;
        final MethodHandle bound;
        Handler(String name, MethodHandle bound) { this.name = name; this.bound = bound; }
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            if (method.getDeclaringClass() == Object.class) {
                if (method.getName().equals("equals")) return proxy == args[0];
                if (method.getName().equals("hashCode")) return System.identityHashCode(proxy);
                return proxy.getClass().getName() + "@" + Integer.toHexString(System.identityHashCode(proxy));
            }
            if (!method.getName().equals(name)) throw new UnsupportedOperationException(method.toString());
            return bound.invokeWithArguments(args == null ? new Object[0] : args);
        }
    }
}
