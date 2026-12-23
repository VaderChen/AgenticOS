package org.example.navigation;

import android.app.Activity;
import android.app.ActivityManager;
import android.os.Handler;
import android.os.ConditionVariable;
import java.util.concurrent.ConcurrentLinkedQueue;
import android.os.Looper;
import java.io.File;
import java.io.RandomAccessFile;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.StringWriter;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileNotFoundException;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.ByteOrder;
import java.security.AccessController;
import java.security.PrivilegedActionException;
import java.security.PrivilegedExceptionAction;
import java.util.AbstractMap;
import java.util.Arrays;
import java.util.BitSet;
import java.util.TreeMap;
import android.os.Binder;
import android.os.CancellationSignal;
import android.os.OperationCanceledException;
import android.text.TextUtils;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.BufferUnderflowException;
import java.nio.ReadOnlyBufferException;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;
import java.util.concurrent.locks.LockSupport;

final class RuntimeChecks {
    static void checkExceptions(Worker worker,int[] values,Object obj,int n) {
        int caught=0;
        try {worker.complete=true;} catch(NullPointerException expected){caught++;}
        try {if(worker.complete) caught+=100;} catch(NullPointerException expected){caught++;}
        try {caught+=values.length;} catch(NullPointerException expected){caught++;}
        try {caught+=((String)obj).length();} catch(ClassCastException expected){caught++;}
        try {caught+=new int[n].length;} catch(NegativeArraySizeException expected){caught++;}
        try {java.util.Objects.requireNonNull(values,"缺少資料");}
        catch(NullPointerException expected) {if("缺少資料".equals(expected.getMessage())) caught++;}
        try {throw (RuntimeException)null;} catch(NullPointerException expected){caught++;}
        Storage.check(caught==7,"同一方法的欄位、陣列與型別例外處理");
    }
    static final class Worker extends Thread {
        final Thread owner = Thread.currentThread();
        final ThreadLocal<Object> local = new ThreadLocal<>();
        boolean complete;
        boolean posted;
        public void run() {
            Storage.check(Thread.currentThread() == this && local.get() == null &&
                    LockSupport.getBlocker(owner) == this && !posted, "背景工作身分或等待順序");
            local.set(this);
            try {
                Thread.sleep(1);
            } catch (InterruptedException ex) {
                throw new IllegalStateException(ex);
            }
            Storage.check(local.get() == this && !posted, "睡眠後執行緒內容錯誤");
            complete = true;
            LockSupport.unpark(owner);
        }
    }
    static final class GateWorker extends Thread {
        final ConditionVariable gate;
        final ConditionVariable done = new ConditionVariable();
        final ConcurrentLinkedQueue<String> queue;
        GateWorker(ConditionVariable gate, ConcurrentLinkedQueue<String> queue) {
            this.gate = gate;
            this.queue = queue;
        }
        public void run() {
            Storage.check(gate.block(2000), "背景條件等待逾時");
            queue.add("完成");
            done.open();
        }
    }
    static void conditionQueue(Activity context) {
        final ConditionVariable gate = new ConditionVariable(true);
        Storage.check(gate.block(0), "初始條件未開啟");
        gate.close();
        Storage.check(!gate.block(1), "條件逾時未回傳 false");
        final ConcurrentLinkedQueue<String> queue = new ConcurrentLinkedQueue<>();
        Storage.check(queue.isEmpty() && queue.poll() == null && queue.offer("開始"), "佇列初始化");
        checkExceptions(null,null,gate,-1);
        String trace=Arrays.toString(Thread.currentThread().getStackTrace());
        Storage.check(trace.contains("org.example.navigation.RuntimeChecks.") && trace.startsWith("[") &&
            trace.endsWith("]") && "[a, null]".equals(Arrays.toString(new Object[]{"a",null})),
            "目前執行緒堆疊與物件陣列");
        android.widget.FrameLayout frame=new android.widget.FrameLayout(context);
        frame.setId(100);
        Storage.check(frame.toString().startsWith("android.widget.FrameLayout{") && frame.toString().contains(" #64}"),
            "檢視類別與識別碼");
        GateWorker a = new GateWorker(gate, queue);
        GateWorker b = new GateWorker(gate, queue);
        a.start();
        b.start();
        new Thread() {
            public void run() {
                Storage.check(queue.peek().equals("開始"), "佇列頭");
                gate.open();
            }
        }.start();
        a.done.block();
        Storage.check(b.done.block(0) && queue.size() == 3 && queue.element().equals("開始")
                && queue.remove().equals("開始") && queue.contains("完成") && queue.remove("完成")
                && queue.poll().equals("完成") && queue.isEmpty(), "條件喚醒順序或佇列內容");
        try {
            queue.offer(null);
            throw new IllegalStateException("佇列接受空值");
        } catch (NullPointerException expected) {}
        android.view.View view = new android.view.View(context);
        Storage.check(view.isForceDarkAllowed(), "檢視深色預設值");
        view.setForceDarkAllowed(false);
        Storage.check(!view.isForceDarkAllowed(), "檢視深色屬性");
    }
    static void javaServices() {
        try {
            java.util.Properties props=new java.util.Properties();
            String text=" #skip\r\nfixture\\ name: \\u53f0\\\r\n   \\u5317\nrepeat=1\nrepeat=2\n";
            props.load(new java.io.ByteArrayInputStream(text.getBytes("ISO-8859-1")));
            if(!"台北".equals(props.getProperty("fixture name")) || !"2".equals(props.getProperty("repeat")))
                throw new AssertionError("屬性檔逸出、續行與重複鍵");
            java.io.ByteArrayOutputStream saved=new java.io.ByteArrayOutputStream();
            props.store(saved,"多行註解\n內容");
            java.util.Properties loaded = new java.util.Properties();
            loaded.load(new java.io.ByteArrayInputStream(saved.toByteArray()));
            if(!"台北".equals(loaded.getProperty("fixture name")) || loaded.size()!=2)
                throw new AssertionError("屬性檔寫入往返");
            java.security.KeyPairGenerator gen=java.security.KeyPairGenerator.getInstance("RSA");
            gen.initialize(2048);
            java.security.KeyPair pair=gen.generateKeyPair();
            java.security.KeyFactory factory=java.security.KeyFactory.getInstance("RSA");
            byte[] pk=pair.getPublic().getEncoded(),sk=pair.getPrivate().getEncoded();
            java.security.KeyPair restored=new java.security.KeyPair(
                    factory.generatePublic(new java.security.spec.X509EncodedKeySpec(pk)),
                    factory.generatePrivate(new java.security.spec.PKCS8EncodedKeySpec(sk)));
            if(!"X.509".equals(restored.getPublic().getFormat()) || !"PKCS#8".equals(restored.getPrivate().getFormat()) ||
                    !java.util.Arrays.equals(pk,restored.getPublic().getEncoded()) ||
                    !java.util.Arrays.equals(sk,restored.getPrivate().getEncoded()))
                throw new AssertionError("工作階段金鑰的編碼往返");
        } catch(Exception problem) {throw new AssertionError(problem);}
    }
    static void exercise(Activity context) {
        javaServices();
        conditionQueue(context);
        PlatformChecks.exercise(context);
        Worker worker = new Worker();
        worker.local.set(context);
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            public void run() {
                Storage.check(PlatformChecks.delivered == 9, "訊息未派送");
                Storage.check(worker.complete && Thread.currentThread() == worker.owner, "主迴圈回呼重入");
                worker.posted = true;
            }
        });
        worker.start();
        LockSupport.parkNanos(worker, Long.MAX_VALUE);
        Storage.check(worker.complete && !worker.posted && LockSupport.getBlocker(worker.owner) == null &&
                worker.local.get() == context && worker.owner == Thread.currentThread(), "等待背景工作失敗");
        worker.local.remove();
        LockSupport.parkNanos(150000L);
        Storage.check(RuntimeChecks.class.getPackage() == First.class.getPackage() &&
                "org.example.navigation".equals(First.class.getPackage().getName()), "類別套件");
        ActivityManager manager = (ActivityManager)context.getSystemService(Activity.ACTIVITY_SERVICE);
        Storage.check(manager == context.getSystemService(ActivityManager.class) &&
                manager.isLowRamDevice() && manager.getMemoryClass() > 0, "記憶體服務");

        android.content.pm.ConfigurationInfo device=manager.getDeviceConfigurationInfo();
        android.content.res.Configuration config=context.getResources().getConfiguration();
        Storage.check(device.reqTouchScreen==config.touchscreen && device.reqKeyboardType==config.keyboard &&
            device.reqNavigation==config.navigation && device.reqGlEsVersion==0 &&
            "0.0".equals(device.getGlEsVersion()),"軟體繪圖與輸入設定");
        device.reqGlEsVersion=(3<<16)|2;
        Storage.check("3.2".equals(new android.content.pm.ConfigurationInfo(device).getGlEsVersion()) &&
            manager.getDeviceConfigurationInfo().reqGlEsVersion==0,"圖形版本快照");
        ActivityManager.MemoryInfo memory=new ActivityManager.MemoryInfo();
        manager.getMemoryInfo(memory);
        Storage.check(memory.totalMem==Runtime.getRuntime().maxMemory() && memory.availMem>0 &&
            memory.availMem<=memory.totalMem && memory.lowMemory==(memory.availMem<memory.threshold),
            "工作階段記憶體配額");
        String one = new String(new byte[]{65});
        String two = new String(new byte[]{65});
        IdentityHashMap<String, Boolean> backing = new IdentityHashMap<>(2);
        Set<String> set = Collections.newSetFromMap(backing);
        Storage.check(one != two && one.equals(two) && set.add(one) && !set.add(one) && set.add(two) &&
                backing.size() == 2 && set.remove(one) && set.contains(two) && !set.contains(one) &&
                set.iterator().next() == two && backing.get(two) == Boolean.TRUE, "物件身分集合");
        set.clear();
        Storage.check(backing.isEmpty(), "集合未更新底層對照表");
        Storage.check(set.addAll(java.util.Arrays.asList(one,two,one)) && !set.addAll(set) &&
                backing.size()==2 && set.toArray().length==2,"物件身分批次加入");
        Set<String> keep=Collections.newSetFromMap(new IdentityHashMap<String,Boolean>());
        keep.add(two);
        Storage.check(set.retainAll(keep) && backing.size()==1 && backing.containsKey(two) &&
                !backing.containsKey(one) && set.removeAll(keep) && backing.isEmpty(),"批次保留及移除");
        Storage.check("a.b".replace('.', '/').equals("a/b"), "字元替換");
        try {
            files(context);
            checks();
            arrays();
            streams(context);
            buffers();
        } catch (IOException ex) {
            throw new IllegalStateException(ex);
        }
    }
    static void files(Activity context) throws IOException {
        File cache = context.getCacheDir();
        Storage.check(System.getProperty("java.io.tmpdir").equals(cache.getPath()), "暫存路徑");
        Path path = Paths.get(cache.getPath(), "sample.tmp");
        File file = path.toFile();
        Storage.check(path.isAbsolute() && path.toString().equals(file.toPath().toString()) &&
                file.createNewFile(), "檔案共用");
        BasicFileAttributes attrs = Files.readAttributes(path, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS);
        Storage.check(attrs.isRegularFile() && attrs.size() == 0 && !attrs.isSymbolicLink() &&
                attrs.creationTime().toMillis() > 0 && attrs.lastModifiedTime().toMillis() == attrs.lastAccessTime().toMillis()
                && file.delete() && attrs.isRegularFile(), "檔案屬性快照");
        try {
            Files.readAttributes(path, BasicFileAttributes.class);
            throw new IllegalStateException("刪除後不應存在");
        } catch (NoSuchFileException expected) {
            Storage.check(Files.readAttributes(cache.toPath(), BasicFileAttributes.class).isDirectory(), "目錄屬性");
        }
    }
    static void streams(Activity context) throws IOException {
        File file = new File(context.getCacheDir(), "bytes.bin");
        FileOutputStream out = new FileOutputStream(file);
        FileLock lock = out.getChannel().lock();
        FileOutputStream second = new FileOutputStream(file, true);
        try {
            second.getChannel().tryLock();
            throw new IllegalStateException("未拒絕重疊鎖");
        } catch (OverlappingFileLockException expected) {}
        out.write(new byte[]{0, -1, 2, 3}, 1, 2);
        second.write(80);
        Storage.check(file.length() == 3 && out.getChannel().position() == 2 &&
                out.getChannel().size() == 3 && lock.isValid(), "檔案追加或鎖定");
        out.getChannel().close();
        Storage.check(!lock.isValid() && !out.getChannel().isOpen(), "關閉通道未釋放鎖");
        FileLock next = second.getChannel().tryLock();
        next.release();
        Storage.check(!next.isValid(), "未釋放鎖");
        second.close();
        try {
            out.write(3);
            throw new IllegalStateException("已關閉的輸出串流仍可寫入");
        } catch (IOException expected) {}
        FileInputStream in = new FileInputStream(file);
        FileLock shared = in.getChannel().lock(0L,1L,true);
        FileLock adjacent = in.getChannel().tryLock(1L,2L,true);
        Storage.check(shared.isShared() && adjacent.position()==1L && adjacent.size()==2L &&
            adjacent.overlaps(2L,4L) && !shared.overlaps(1L,1L),"相鄰檔案鎖區間");
        try {
            in.getChannel().tryLock(0L,2L,true);
            throw new AssertionError("重疊讀鎖");
        } catch (OverlappingFileLockException expected) {}
        shared.release();
        Storage.check(!shared.isValid() && adjacent.isValid(),"獨立釋放區間");
        adjacent.close();
        Storage.check(file.delete() && file.createNewFile() && file.length() == 0, "同名重建");
        RandomAccessFile record = new RandomAccessFile(file, "rw");
        record.seek(3);
        record.write(253);
        Storage.check(record.getFilePointer() == 4 && record.length() == 4, "隨機存取位置");
        record.seek(2);
        Storage.check(record.read() == 0 && record.read() == 253, "隨機存取填零");
        record.setLength(1);
        Storage.check(record.getFilePointer() == 1, "截短檔案位置");
        java.io.FileDescriptor descriptor = record.getFD();
        descriptor.sync();
        Storage.check(descriptor.valid(), "有效檔案描述符");
        record.close();
        Storage.check(!descriptor.valid(), "已關閉的描述符");
        RandomAccessFile reopened = new RandomAccessFile(file, "r");
        Storage.check(reopened.length() == 1 && reopened.read() == 0, "唯讀開啟不應清空");
        reopened.close();
        Path target = Paths.get(context.getCacheDir().getPath(), "moved");
        Storage.check(target.toFile().createNewFile(), "建立目標");
        Files.move(file.toPath(), target, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        Storage.check(!file.exists() && target.toFile().length() == 1, "檔案移動與取代");
        byte[] bytes = new byte[4];
        Storage.check(in.available() == 3 && in.read() == 255 && in.read(bytes, 1, 3) == 2 &&
                bytes[1] == 2 && bytes[2] == 80 && in.read() == -1, "舊串流未保留原檔案");
        in.close();
        try {
            new FileOutputStream("/data/user/0/foreign.app/cache/test");
            throw new IllegalStateException("不應跨套件寫入");
        } catch (FileNotFoundException expected) {}
        FileOutputStream text = new FileOutputStream(file);
        text.write("測試\r\n末行".getBytes(StandardCharsets.UTF_16));
        text.close();
        BufferedReader reader = new BufferedReader(new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_16), 8);
        Storage.check("測試".equals(reader.readLine()), "UTF-16 換行");
        char[] chars = new char[5];
        int n = reader.read(chars, 2, 3);
        Storage.check(n == 2 && reader.read() == -1, "讀取器位置或終點");
        reader.close();
        StringWriter writer = new StringWriter();
        writer.write(chars, 2, n);
        writer.write("0abc1", 1, 3);
        writer.close();
        Storage.check(writer.toString().equals("末行abc"), "文字寫入器");
        Storage.check("sample.db".equals(context.getDatabasePath("sample.db").getName()), "資料庫路徑");
    }
    static void checks() throws IOException {
        long identityToken=Binder.clearCallingIdentity();
        Binder.flushPendingCommands();
        Binder.restoreCallingIdentity(identityToken);
        Storage.check(Binder.getCallingUid()==android.os.Process.myUid() &&
                Binder.getCallingPid()==android.os.Process.myPid(),"本機 Binder 身分還原");
        Binder binder = new Binder();
        Storage.check(binder.isBinderAlive() && binder.queryLocalInterface("absent") == null, "本地 Binder");
        final int[] events = {0};
        CancellationSignal signal = new CancellationSignal();
        CancellationSignal.OnCancelListener listener = new CancellationSignal.OnCancelListener() {
            public void onCancel() { events[0]++; }
        };
        signal.setOnCancelListener(listener);
        signal.cancel();
        signal.cancel();
        signal.setOnCancelListener(listener);
        Storage.check(events[0] == 1 && signal.isCanceled(), "重複取消");
        try {
            signal.throwIfCanceled();
            throw new IllegalStateException("應拋出取消例外");
        } catch (OperationCanceledException expected) {}
        try {
            AccessController.doPrivileged(new PrivilegedExceptionAction<Object>() {
                public Object run() throws IOException {
                    throw new IOException("checked");
                }
            });
            throw new IllegalStateException("應包裝受檢例外");
        } catch (PrivilegedActionException expected) {
            Storage.check(expected.getException() instanceof IOException, "受檢例外遺失");
        }
        try {
            Runtime.getRuntime().exec(new String[]{"unavailable"});
            throw new IllegalStateException("不可啟動外部程序");
        } catch (IOException expected) {}
        Storage.check(TextUtils.join(".", new Object[]{"a", null, "b"}).equals("a.null.b") &&
                Boolean.valueOf("tRuE") == Boolean.TRUE && !Boolean.parseBoolean(null), "文字處理");
    }
    static final class Pairs extends AbstractMap<String, String> {
        public Set<Entry<String, String>> entrySet() {
            return Collections.<Entry<String, String>>singleton(new SimpleImmutableEntry<String,String>("key", "value"));
        }
    }
    static void arrays() {
        Pairs pairs = new Pairs();
        final java.util.Map<String,String> contents=new java.util.HashMap<>();
        AbstractMap<String,String> writer=new AbstractMap<String,String>() {
            public Set<Entry<String,String>> entrySet() { return contents.entrySet(); }
            public String put(String key,String value) { return contents.put(key,value+"!"); }
        };
        java.util.Map<String,String> same=new java.util.HashMap<>();
        same.put("key","value");
        Storage.check(pairs.containsKey("key") && !pairs.containsKey("other") && pairs.containsValue("value") &&
            pairs.get("key").equals("value") && pairs.get("other")==null && pairs.equals(same) &&
            pairs.hashCode()==same.hashCode(),"抽象對照表的查詢、相等和雜湊");
        writer.putAll(pairs);
        Storage.check("value!".equals(contents.get("key")),"批次插入須經過覆寫方法");
        try { pairs.putAll(contents);Storage.check(false,"未實作寫入時不可變更"); }
        catch (UnsupportedOperationException expected) {}
        Storage.check(!pairs.isEmpty() && pairs.keySet().contains("key") &&
                pairs.values().iterator().next().equals("value"), "自訂對照表");
        TreeMap<Integer, String> map = new TreeMap<>();
        map.put(1, "one");
        map.put(4, "four");
        Storage.check(map.lowerEntry(1) == null && map.floorKey(3) == 1 && map.higherKey(4) == null &&
                map.ceilingEntry(3).getValue().equals("four") && map.ceilingKey(1) == 1, "有序對照表邊界");
        try {
            java.security.MessageDigest legacy = java.security.MessageDigest.getInstance("MD5");
            legacy.update("abc".getBytes(StandardCharsets.UTF_8));
            Storage.check(legacy.getDigestLength()==16 && java.util.Arrays.equals(legacy.digest(), new byte[]{
                -112,1,80,-104,60,-46,79,-80,-42,-106,63,125,40,-31,127,114}),"Java MD5 介面相容性");
            java.security.MessageDigest sha = java.security.MessageDigest.getInstance("SHA-256");
            sha.update((byte)97);
            sha.update("abc".getBytes(StandardCharsets.UTF_8), 1, 2);
            byte[] data = sha.digest();
            Storage.check(data.length == 32 && sha.getDigestLength() == 32 &&
                    "ba7816bf".equals(String.format("%02x%02x%02x%02x", data[0], data[1], data[2], data[3])) &&
                    sha.digest()[0] == (byte)0xe3, "SHA-256 摘要、重設與進位格式");
        } catch (java.security.NoSuchAlgorithmException ex) {
            throw new IllegalStateException(ex);
        }
        BitSet bits = new BitSet(0);
        bits.set(31, 66);
        bits.clear(32);
        bits.flip(63, 65);
        Storage.check(bits.cardinality() == 32 && bits.length() == 66 && bits.nextClearBit(31) == 32 &&
                bits.nextSetBit(63) == 65 && !bits.get(64), "跨字組位元集合");
        String longText = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789測試𠮷";
        Storage.check(longText.length() == 76 && longText.charAt(72) == '測' &&
                longText.charAt(74) == 0xd842 && longText.charAt(75) == 0xdfb7, "UTF-16 代理對與長度");
        try {
            longText.charAt(76);
            throw new IllegalStateException("字串索引越界未拒絕");
        } catch (StringIndexOutOfBoundsException expected) {}
        java.util.List<String> items = Collections.unmodifiableList(Arrays.asList("a", "b"));
        Storage.check(items.equals(Arrays.asList("a","b")) && !items.equals(Arrays.asList("b","a")), "唯讀清單比較");
        Object custom = new Object() {
            public int hashCode() { return -47; }
        };
        java.util.List<Object> mixed = Collections.unmodifiableList(Arrays.asList("A", null, custom));
        Storage.check(items.hashCode() == (31 + 97) * 31 + 98 &&
                mixed.hashCode() == (31 + 65) * 31 * 31 - 47, "清單元素雜湊");
        java.util.Map<String, Object> mapping = new java.util.HashMap<>();
        mapping.put("A", custom);
        mapping.put("B", null);
        Storage.check(Collections.unmodifiableMap(mapping).hashCode() == (65 ^ -47) + 66 &&
                Collections.singleton(custom).hashCode() == -47, "對照表及集合雜湊");
        int[] numbers = {8, 4, -2, 0, 7};
        Arrays.sort(numbers, 1, 4);
        Storage.check(numbers[0] == 8 && numbers[1] == -2 && Arrays.binarySearch(numbers, 1, 4, 1) == -4,
                "整數陣列排序與插入點");
        long[] wide = {0x100000000L, -8, 0};
        Arrays.sort(wide);
        Storage.check(Arrays.binarySearch(wide, 0x100000000L) == 2 && wide[0] == -8, "長整數排序");
        double[] floats = {Double.NaN, 0.0, -0.0};
        Arrays.sort(floats);
        Storage.check(Arrays.binarySearch(floats, Double.NaN) == 2 && Arrays.binarySearch(floats, -0.0) == 0, "浮點排序");
    }
    static void buffers() throws IOException {
        byte[] bytes = "A測試B".getBytes(StandardCharsets.UTF_8);
        Storage.check(new String(bytes, 1, bytes.length - 2, "UTF-8").equals("測試") &&
                new String(new byte[]{-1, -2, 65, 0}, StandardCharsets.UTF_16).equals("A") &&
                new String(new byte[]{-128}, "ISO-8859-1").equals("\u0080") &&
                new String(new byte[]{-1}, StandardCharsets.US_ASCII).equals("\ufffd"), "字集解碼");
        try {
            new String(bytes, -1, 1);
            throw new IllegalStateException("負位移未拒絕");
        } catch (IndexOutOfBoundsException expected) {}
        ByteBuffer b = ByteBuffer.wrap(bytes, 1, 2);
        Storage.check(b.order() == ByteOrder.BIG_ENDIAN && ByteOrder.nativeOrder() == ByteOrder.LITTLE_ENDIAN &&
                b.order(ByteOrder.LITTLE_ENDIAN).order() == ByteOrder.LITTLE_ENDIAN && b.slice().order() == ByteOrder.BIG_ENDIAN,
                "緩衝區端序");
        ByteBuffer slice = b.slice();
        ByteBuffer dup = b.duplicate();
        Storage.check(slice.array() == bytes && slice.arrayOffset() == 1 && b.capacity() == bytes.length &&
                b.position() == 1 && b.limit() == 3 && b.remaining() == 2 && slice.capacity() == 2, "緩衝區位移");
        slice.put((byte)-1);
        b.mark();
        Storage.check(bytes[1] == -1 && b.get() == -1 && dup.position() == 1, "切片共用來源陣列");
        b.reset();
        Storage.check(b.position() == 1 && b.get(1) == -1 && b.position() == 1, "絕對位移");
        b.get();
        b.get();
        try {
            b.get();
            throw new IllegalStateException("越界未拒絕");
        } catch (BufferUnderflowException expected) {}
        try {
            dup.asReadOnlyBuffer().put((byte)1);
            throw new IllegalStateException("唯讀緩衝區可寫");
        } catch (ReadOnlyBufferException expected) {}
    }
}
