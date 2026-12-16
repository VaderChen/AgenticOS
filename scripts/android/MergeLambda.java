import java.io.File;
import java.nio.*;
import java.nio.file.*;
import org.jf.dexlib2.dexbacked.instruction.DexBackedInstruction;
import org.jf.dexlib2.iface.instruction.VariableRegisterInstruction;
import java.util.ArrayList;
import org.jf.dexlib2.DexFileFactory;
import org.jf.dexlib2.iface.*;
import org.jf.dexlib2.immutable.*;

public final class MergeLambda {
    public static void main(String[] args) throws Exception {
        DexFile base = DexFileFactory.loadDexFile(new File(args[0]), null);
        DexFile patch = DexFileFactory.loadDexFile(new File(args[1]), null);
        String type = "Ljava/lang/invoke/LambdaMetafactory;";
        var classes = new ArrayList<ClassDef>();
        Method implementation = null, typed = null;
        for (ClassDef cls : patch.getClasses()) {
            if (!type.equals(cls.getType())) classes.add(cls);
            else for (Method m : cls.getMethods()) {
                if (m.getName().equals("metafactory")) implementation = m;
                if (m.getName().equals("typedMetafactory")) typed = m;
            }
        }
        int changed = 0;
        for (ClassDef cls : base.getClasses()) {
            if (!type.equals(cls.getType())) { classes.add(cls); continue; }
            var methods = new ArrayList<Method>();
            for (Method m : cls.getMethods()) {
                if (m.equals(implementation)) { methods.add(implementation); changed++; }
                else methods.add(m);
            }
            methods.add(java.util.Objects.requireNonNull(typed));
            classes.add(new ImmutableClassDef(type, cls.getAccessFlags(), cls.getSuperclass(), cls.getInterfaces(),
                    cls.getSourceFile(), cls.getAnnotations(), cls.getFields(), methods));
        }
        if (changed != 1) throw new IllegalStateException("ART 介面不符");
        // dexlib2 未自動收集 invoke-polymorphic 的第二個原型參照。
        var pool = new org.jf.dexlib2.writer.pool.DexPool(base.getOpcodes());
        for (ClassDef cls : classes) {
            pool.internClass(cls);
            for (Method m : cls.getMethods()) {
                var code = m.getImplementation();
                if (code == null) continue;
                for (var insn : code.getInstructions())
                    if (insn instanceof org.jf.dexlib2.iface.instruction.DualReferenceInstruction dual
                            && dual.getReference2() instanceof org.jf.dexlib2.iface.reference.MethodProtoReference proto)
                        pool.protoSection.intern(proto);
            }
        }
        var output = new org.jf.dexlib2.writer.io.FileDataStore(new File(args[2]));
        try { pool.writeTo(output); } finally { output.close(); }
        repairOutgoingRegisters(Path.of(args[2]));
    }

    // dexlib2 的 outs_size 漏算 invoke-custom，按實際呼叫參數補足暫存器。
    static void repairOutgoingRegisters(Path path) throws Exception {
        byte[] raw = Files.readAllBytes(path);
        var bytes = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN);
        var dex = new org.jf.dexlib2.dexbacked.DexBackedDexFile(null, raw);
        for (ClassDef cls : dex.getClasses()) for (Method m : cls.getMethods()) {
            var code = m.getImplementation();
            if (code == null) continue;
            int offset = -1;
            for (var i : code.getInstructions()) {
                if (offset < 0) offset = ((DexBackedInstruction)i).instructionStart - 16 + 4;
                if (i.getOpcode().name.startsWith("invoke-") && i instanceof VariableRegisterInstruction call
                        && call.getRegisterCount() > Short.toUnsignedInt(bytes.getShort(offset)))
                    bytes.putShort(offset, (short)call.getRegisterCount());
            }
        }
        // 將此固定版本核心的 altMetafactory 呼叫點改成等參數的具型別方法。
        var methods = dex.getMethodSection();
        int typed = -1;
        String owner = "Ljava/lang/invoke/LambdaMetafactory;";
        for (int i = 0; i < methods.size(); i++)
            if (owner.equals(methods.get(i).getDefiningClass()) && methods.get(i).getName().equals("typedMetafactory"))
                typed = i;
        if (typed < 0) throw new IllegalStateException("找不到具型別的呼叫介面");
        var handles = dex.getMethodHandleSection();
        int table = dex.getMapItemForSection(org.jf.dexlib2.dexbacked.raw.ItemType.METHOD_HANDLE_ITEM).getOffset();
        for (int i = 0; i < handles.size(); i++) {
            var member = handles.get(i).getMemberReference();
            if (member instanceof org.jf.dexlib2.iface.reference.MethodReference m
                    && owner.equals(m.getDefiningClass()) && m.getName().equals("altMetafactory"))
                bytes.putShort(table + i * 8 + 4, (short)typed);
        }
        var sha = java.security.MessageDigest.getInstance("SHA-1");
        sha.update(raw, 32, raw.length - 32);
        bytes.position(12).put(sha.digest());
        var sum = new java.util.zip.Adler32();
        sum.update(raw, 12, raw.length - 12);
        bytes.putInt(8, (int)sum.getValue());
        Files.write(path, raw);
    }
}
