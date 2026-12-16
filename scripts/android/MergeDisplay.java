import java.io.File;
import java.util.ArrayList;
import java.util.List;
import org.jf.dexlib2.DexFileFactory;
import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.DexFile;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;

// 建置時只替換已知的空陣列實作。遇到已有分類能力的版本，交由上游處理。
public final class MergeDisplay {
    static final String TYPE = "Landroid/hardware/display/DisplayManager;";
    static final String ACTIVITY = "Landroid/app/ActivityManager;";

    static final String NETWORK_INFO = "Landroid/net/NetworkInfo;";
    static final String CONNECTIVITY = "Landroid/net/ConnectivityManager;";
    static final String AUDIO = "Landroid/media/AudioManager;";
    static final String TRACK = "Landroid/media/AudioTrack;";
    static final String SETTINGS = "Landroid/provider/Settings$System;";
    static ClassDef extendMethods(ClassDef base, ClassDef extra) {
        var methods = new ArrayList<Method>();
        for (Method m : base.getMethods()) {
            if (NETWORK_INFO.equals(base.getType()) && m.getName().equals("getDetailedState")) continue;
            if (CONNECTIVITY.equals(base.getType()) && m.getName().equals("unregisterNetworkCallback")) continue;
            if ((AUDIO.equals(base.getType()) || TRACK.equals(base.getType()))
                    && overrides(extra, m)) continue;
            methods.add(m);
        }
        for (Method m : extra.getMethods()) {
            if (m.getName().equals("<init>") || m.getImplementation() == null) continue;
            if (methods.stream().noneMatch(old -> old.getName().equals(m.getName())
                    && old.getParameterTypes().equals(m.getParameterTypes()))) methods.add(m);
        }
        return new ImmutableClassDef(base.getType(), base.getAccessFlags(), base.getSuperclass(),
                base.getInterfaces(), base.getSourceFile(), base.getAnnotations(), base.getFields(), methods);
    }

    static boolean overrides(ClassDef extra, Method old) {
        for (Method m : extra.getMethods())
            if (!m.getName().startsWith("<") && m.getImplementation() != null && m.equals(old)) return true;
        return false;
    }

    static boolean replaceClass(String type) {
        return type.equals("Landroid/media/AudioManager$Streams;") || type.equals("Landroid/media/AudioTrack$PCM;")
                || type.startsWith("Landroid/net/ConnectivityManager$") || type.equals("Landroid/net/NetworkInfo$DetailedState;") || type.startsWith("Landroid/media/MediaRouter") || type.startsWith("Landroid/net/NetworkRequest");
    }
    static boolean displays(Method m) {
        return m.getName().equals("getDisplays") && m.getReturnType().equals("[Landroid/view/Display;");
    }

    static ClassDef merge(ClassDef base, ClassDef addition) {
        var methods = new ArrayList<Method>();
        boolean primary = false, stub = false;
        for (Method m : base.getMethods()) {
            if (m.getName().equals("getDisplay") && m.getParameterTypes().equals(List.of("I"))
                    && m.getReturnType().equals("Landroid/view/Display;")) primary = true;
            if (displays(m) && m.getParameterTypes().equals(List.of("Ljava/lang/String;")))
                throw new IllegalStateException("ATL 已提供分類查詢，不覆蓋");
            if (displays(m) && m.getParameterTypes().isEmpty()) {
                var instructions = new ArrayList<Opcode>();
                m.getImplementation().getInstructions().forEach(i -> instructions.add(i.getOpcode()));
                if (!instructions.equals(List.of(Opcode.CONST_4, Opcode.NEW_ARRAY, Opcode.RETURN_OBJECT)))
                    throw new IllegalStateException("未知的顯示器列舉實作");
                var first = m.getImplementation().getInstructions().iterator().next();
                stub = ((org.jf.dexlib2.iface.instruction.NarrowLiteralInstruction)first).getNarrowLiteral() == 0;
            } else methods.add(m);
        }
        if (!primary || !stub) throw new IllegalStateException("ATL 顯示器介面不符");
        int count = 0;
        for (Method m : addition.getMethods()) {
            if (displays(m)) { methods.add(m); count++; }
        }
        if (count != 2) throw new IllegalStateException("顯示方法數量不符");
        return new ImmutableClassDef(base.getType(), base.getAccessFlags(), base.getSuperclass(),
                base.getInterfaces(), base.getSourceFile(), base.getAnnotations(), base.getFields(), methods);
    }

    public static void main(String[] args) throws Exception {
        DexFile base = DexFileFactory.loadDexFile(new File(args[0]), null);
        DexFile patch = DexFileFactory.loadDexFile(new File(args[1]), null);
        ClassDef addition = patch.getClasses().stream().filter(c -> TYPE.equals(c.getType())).findFirst().orElseThrow();
        var targets = List.of(AUDIO, TRACK, ACTIVITY, SETTINGS, CONNECTIVITY, NETWORK_INFO,
                "Landroid/content/Context;", "Landroid/os/Environment;",
                "Landroid/app/job/JobInfo;", "Landroid/app/job/JobParameters;");
        var extensions = new java.util.HashMap<String, ClassDef>();
        for (ClassDef cls : patch.getClasses()) {
            if (targets.contains(cls.getType()))
                extensions.put(cls.getType(), cls);
        }
        if (extensions.size() != targets.size()) throw new IllegalStateException("缺少相容介面");
        var classes = new ArrayList<ClassDef>();
        boolean found = false;
        for (ClassDef cls : base.getClasses()) {
            if (TYPE.equals(cls.getType())) {
                classes.add(merge(cls, addition));
                found = true;
            } else if (extensions.containsKey(cls.getType())) {
                classes.add(extendMethods(cls, extensions.remove(cls.getType())));
            } else if (!replaceClass(cls.getType())) classes.add(cls);
        }
        for (ClassDef cls : patch.getClasses()) {
            if (replaceClass(cls.getType())) classes.add(cls);
        }
        if (!extensions.isEmpty()) throw new IllegalStateException("缺少對應的系統類別");
        if (!found) throw new IllegalStateException("缺少 DisplayManager");
        DexFileFactory.writeDexFile(args[2], new ImmutableDexFile(base.getOpcodes(), classes));
    }
}
