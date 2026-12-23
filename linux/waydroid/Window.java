package os.agentic.waydroid;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.BroadcastReceiver;
import android.content.pm.ApplicationInfo;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import java.util.LinkedHashMap;
import android.content.ComponentName;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.hardware.display.VirtualDisplayConfig;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.view.*;
import java.io.*;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.regex.*;

// 由容器的 shell 身分執行，資料通道只接受安裝資料與目前顯示器的輸入事件。
public final class Window {
    // 以 360 × 640 dp 保持版面與觸控範圍，依環境調整實際光柵尺寸。
    // 各模式都維持 9:16，旋轉後共用相同容量的緩衝區。
    static int windowDensity(String value) {
        if ("160".equals(value)) return 160;
        if ("192".equals(value)) return 192;
        if ("480".equals(value)) return 480;
        return 240;
    }
    static final int DPI = windowDensity(System.getenv("AOS_WINDOW_DPI"));
    int width=360*DPI/160, height=640*DPI/160;
    ImageReader active, retiring;
    Handler handler;
    final DataInputStream in = new DataInputStream(new FileInputStream(FileDescriptor.in));
    final DataOutputStream out = new DataOutputStream(new FileOutputStream(FileDescriptor.out));
    // 同一時間只保留一份比對用畫面，旋轉時長寬互換，容量不變。
    final int frameBytes=width*height*4;
    ByteBuffer shadow;
    byte[] fallback;
    int displayId;
    String language;
    long down;
    boolean touching, closing, modern, nativeRows, first;
    long samples, transmitted, skipped;
    MotionRefresh refresh;
    final boolean traceFrames="1".equals(System.getenv("AOS_FRAME_TIMING"));
    // 單一更新率的虛擬機可能把接近整數的模式向下截斷，讓主畫面以半速繪製。
    // 只在持續傳送異動畫格時建立工作執行緒，避免設定讀寫阻塞畫面與輸入。
    final class MotionRefresh implements Runnable {
        final String original, requested;
        volatile boolean disabled;
        boolean stopped;
        Thread worker;
        long start, lastMotion;
        int frames;
        MotionRefresh(float rate) {
            original=Integer.toString((int)rate);
            requested=Float.toString(Math.round(rate));
        }
        String read(String key) throws Exception {
            return cmd(0,"cmd","settings","--user","0","get","system",key).trim();
        }
        void write(String value) throws Exception {
            cmd(0,"cmd","settings","--user","0","put","system","min_refresh_rate",value);
            if (!value.equals(read("min_refresh_rate"))) throw new IOException("更新率未生效");
            log("min_refresh_rate="+value);
        }
        void frame(long now) {
            if (disabled) return;
            if (frames==0) start=now;
            // 啟動動畫很短，持續運動約半秒內即應調整，不必先等到第 20 幀。
            if (++frames<7 && now-start<500) return;
            boolean moving=frames>=7 && now-start<=500;
            frames=0;
            if (!moving) return;
            synchronized (this) {
                if (stopped) return;
                lastMotion=now;
                if (worker==null) {
                    worker=new Thread(this,"AgenticOS-Refresh");
                    worker.start();
                }
            }
        }
        public void run() {
            boolean changed=false;
            try {
                if (!original.equals(read("peak_refresh_rate")) || !original.equals(read("min_refresh_rate"))) {
                    disabled=true;
                    return;
                }
                changed=true;
                write(requested);
                synchronized (this) {
                    long delay;
                    while (!stopped && (delay=lastMotion+5000-SystemClock.uptimeMillis())>0) wait(delay);
                }
            } catch (Exception error) {
                disabled=true;
                log("refresh="+error.getClass().getSimpleName());
            } finally {
                if (changed) restore();
                synchronized (this) { worker=null; }
            }
        }
        void restore() {
            try {
                // 若期間有其他設定變更，保留最新值。
                if (requested.equals(read("min_refresh_rate"))) write(original);
                else disabled=true;
            } catch (Exception error) {
                disabled=true;
                log("refresh_restore="+error.getClass().getSimpleName());
            }
        }
        void close() {
            Thread t;
            synchronized (this) {
                stopped=true;
                notifyAll();
                t=worker;
            }
            if (t!=null) {
                try { t.join(2000); }
                catch (InterruptedException e) { Thread.currentThread().interrupt(); }
                if (t.isAlive()) log("refresh_restore=timeout");
            }
        }
    }
    void releasePrevious() {
        if (retiring!=null) {
            retiring.close();
            retiring=null;
        }
    }
    void sentFrame(long start, long ready, int size) {
        if (first) {
            first=false;
            releasePrevious();
            log("presented="+width+"x"+height);
        }
        // 測試模式只記錄送出的異動畫格時間，不讀取畫面內容。
        if (traceFrames) {
            long end=SystemClock.elapsedRealtimeNanos();
            System.err.println("AOS_FRAME_NS="+end+" copy_us="+(ready-start)/1000+
                " write_us="+(end-ready)/1000+" bytes="+size);
        }
        if (refresh!=null) refresh.frame(SystemClock.uptimeMillis());
    }
    static native int syncDirect(ByteBuffer image, int stride, int width, int height, ByteBuffer pixels, boolean first);
    static native boolean writeRows(ByteBuffer pixels, int width, int height, int rows);
    Object manager;
    Method inject, setDisplay;
    static void log(String text) {
        System.err.println("AOS_WINDOW " + text);
        android.util.Log.i("AgenticWindow", text);
    }
    String field() throws IOException {
        byte[] bytes = new byte[in.readUnsignedByte()];
        in.readFully(bytes);
        return new String(bytes, StandardCharsets.US_ASCII);
    }
    String cmd(int size, String... args) throws Exception {
        Process p = new ProcessBuilder(args).redirectErrorStream(true).start();
        try {
            try (OutputStream pipe = p.getOutputStream()) {
                byte[] buffer = new byte[65536];
                while (size > 0) {
                    int n = in.read(buffer, 0, Math.min(buffer.length,size));
                    if (n <= 0) throw new EOFException();
                    pipe.write(buffer,0,n);
                    size -= n;
                }
            }
            StringBuilder result = new StringBuilder();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                for (String line; (line=r.readLine())!=null;) if (result.length()<4096) result.append(line).append('\n');
            }
            String text = result.toString();
            if (p.waitFor()!=0 || text.contains("Failure [") || text.contains("Error:")) throw new IOException(args[1]+" "+text);
            return text;
        } finally { p.destroy(); }
    }
    String install() throws Exception {
        int magic=in.readInt();
        modern=magic==0x414f5332;
        if (modern && "1".equals(System.getenv("AOS_FRAME_LIB"))) {
            try { System.load("/data/local/tmp/libaosframes.so"); nativeRows=true; }
            catch (LinkageError err) { log("完整畫格 "+err.getClass().getSimpleName()); }
        }
        if (!modern && magic!=0x414f5331) throw new IOException("通訊版本不符");
        String name=field();
        language=field();
        int count=in.readUnsignedByte(), total=in.readInt();
        if (!name.matches("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)+") || count>64 ||
                total<0 || total>768*1024*1024 || (count==0 ? !modern || total!=0 : total==0)) throw new IOException("套件欄位無效");
        if (count>0) {
            String reply=cmd(0,"cmd","package","install-create","--user","0","-r","--pkg",name,"-S",""+total);
            Matcher m=Pattern.compile("\\[(\\d+)\\]").matcher(reply);
            if (!m.find()) throw new IOException(reply);
            String id=m.group(1);
            boolean done=false;
            try {
                for (int i=0;i<count;i++) {
                    int size=in.readInt();
                    if (size<1 || size>total) throw new IOException("分包長度錯誤");
                    cmd(size,"cmd","package","install-write","-S",""+size,id,"part"+i+".apk","-");
                    total-=size;
                }
                if (total!=0) throw new IOException("套件長度不符");
                if (!cmd(0,"cmd","package","install-commit",id).contains("Success")) throw new IOException("安裝失敗");
                done=true;
            } finally { if (!done) cmd(0,"cmd","package","install-abandon",id); }
        }
        log((count==0 ? "launch " : "installed ")+name+" parts="+count+" locale="+language);
        return name;
    }
    void input(InputEvent e) throws Exception {
        setDisplay.invoke(e,displayId);
        if (!(boolean) inject.invoke(manager,e,0)) log("input rejected");
    }
    void pointer(int x,int y,int b) throws Exception {
        if (x<0 || x>=width || y<0 || y>=height) return;
        if ((b&24)!=0) {
            MotionEvent.PointerProperties prop=new MotionEvent.PointerProperties();
            prop.id=0;
            prop.toolType=MotionEvent.TOOL_TYPE_MOUSE;
            MotionEvent.PointerCoords coord=new MotionEvent.PointerCoords();
            coord.x=x;coord.y=y;
            coord.setAxisValue(MotionEvent.AXIS_VSCROLL,(b&8)!=0 ? 1 : -1);
            long time=SystemClock.uptimeMillis();
            MotionEvent event=MotionEvent.obtain(time,time,MotionEvent.ACTION_SCROLL,1,
                new MotionEvent.PointerProperties[]{prop},new MotionEvent.PointerCoords[]{coord},
                0,0,1,1,0,0,InputDevice.SOURCE_MOUSE,0);
            try { input(event); } finally { event.recycle(); }
            return;
        }
        if ((b&4)!=0) { key(0xff1b,true); key(0xff1b,false); return; }
        boolean pressed=(b&1)!=0;
        if (!touching && !pressed) return;
        int action=pressed ? (touching ? MotionEvent.ACTION_MOVE : MotionEvent.ACTION_DOWN) : MotionEvent.ACTION_UP;
        long now=SystemClock.uptimeMillis();
        if (!touching) {
            down=now;
            // 測試僅記錄起始時間，不收集座標或輸入內容。
            if (traceFrames) System.err.println("GAME_DRAG_BEGIN="+SystemClock.elapsedRealtimeNanos()/1e9);
        }
        touching=pressed;
        MotionEvent event=MotionEvent.obtain(down,now,action,x,y,0);
        event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try { input(event); } finally { event.recycle(); }
    }
    void key(int symbol,boolean pressed) throws Exception {
        int code;
        switch (symbol) {
        case 0xff1b: code=KeyEvent.KEYCODE_BACK;break;
        case 0xff08: code=KeyEvent.KEYCODE_DEL;break;
        case 0xffff: code=KeyEvent.KEYCODE_FORWARD_DEL;break;
        case 0xff0d: code=KeyEvent.KEYCODE_ENTER;break;
        case 0xff09: code=KeyEvent.KEYCODE_TAB;break;
        case 0xff51: code=KeyEvent.KEYCODE_DPAD_LEFT;break;
        case 0xff52: code=KeyEvent.KEYCODE_DPAD_UP;break;
        case 0xff53: code=KeyEvent.KEYCODE_DPAD_RIGHT;break;
        case 0xff54: code=KeyEvent.KEYCODE_DPAD_DOWN;break;
        default:
            if (pressed && symbol>=32 && symbol<=126) {
                KeyEvent[] keys=KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD).getEvents(new char[]{(char)symbol});
                if (keys!=null) for (KeyEvent k:keys) input(k);
            }
            return;
        }
        long now=SystemClock.uptimeMillis();
        input(new KeyEvent(now,now,pressed?KeyEvent.ACTION_DOWN:KeyEvent.ACTION_UP,code,0,0,
                KeyCharacterMap.VIRTUAL_KEYBOARD,0,0,InputDevice.SOURCE_KEYBOARD));
    }
    synchronized void changeSurface(VirtualDisplay display) throws Exception {
        if (touching) pointer(0,0,0);
        ImageReader old=active;
        int w=height,h=width;
        ImageReader next=ImageReader.newInstance(w,h,PixelFormat.RGBA_8888,3);
        try {
            // 保持顯示器連線，讓合成器完成切換後再釋放舊佇列。
            display.resize(w,h,DPI);
            display.setSurface(next.getSurface());
        } catch (RuntimeException error) {
            next.close();
            display.resize(width,height,DPI);
            display.setSurface(old.getSurface());
            log("保留原尺寸 "+error);
            return;
        }
        width=w; height=h; active=next;
        old.setOnImageAvailableListener(null,null);
        releasePrevious();
        retiring=old;
        beginFrames(display);
    }
    synchronized void retrySurface(VirtualDisplay display,ImageReader reader) {
        if (closing || reader!=active || !first) return;
        // 僅在沒有第一幀時重新連接一次，避免永久等待已停止生產的佇列。
        ImageReader next=ImageReader.newInstance(width,height,PixelFormat.RGBA_8888,3);
        try {
            display.setSurface(next.getSurface());
        } catch (RuntimeException e) {
            next.close();
            log("保留原顯示佇列 "+e);
            return;
        }
        log("reconnect="+width+"x"+height);
        active=next;
        reader.setOnImageAvailableListener(null,null);
        releasePrevious();
        retiring=reader;
        next.setOnImageAvailableListener(this::frame,handler);
        handler.post(()->frame(next));
    }
    void beginFrames(VirtualDisplay display) throws IOException {
        first=true;
        log("surface="+width+"x"+height);
        out.writeInt(0x414f5331);out.writeInt(width);out.writeInt(height);out.flush();
        // 監聽器註冊前就可能排入畫格。先讀一次，避免佇列已滿而等不到下一次回呼。
        ImageReader reader=active;
        reader.setOnImageAvailableListener(this::frame,handler);
        handler.post(()->frame(reader));
        handler.postDelayed(()->retrySurface(display,reader),1800);
    }
    // 只傳送三種狀態，不讀取帳號、憑證、權杖或 Android 的私有資料。
    void watchAccount(Context shell) {
        handler.post(new Runnable() {
            int previous=-1;
            boolean enabled(String name) {
                return shell.getPackageManager().getComponentEnabledSetting(
                    new ComponentName("os.agentic.accounts","os.agentic.accounts.GoogleAccount$"+name))
                    ==android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
            }
            public void run() {
                synchronized (Window.this) {
                    if (closing || active==null) return;
                    try {
                        int state=enabled("Linked") ? (enabled("Authorized") ? 2 : 1) : 0;
                        if (state!=previous) {
                            out.writeInt(0x414f534b); out.writeInt(state); out.flush();
                            previous=state;
                        }
                    } catch (Exception error) { return; }
                    handler.postDelayed(this,750);
                }
            }
        });
    }
    int readFrame(ImageReader reader) throws IOException {
        // 每次只取最新一幀，靠顯示器本身的節奏更新。送往主機前先歸還合成緩衝區。
        try (Image image=reader.acquireLatestImage()) {
            if (image==null) return 0;
            Image.Plane plane=image.getPlanes()[0];
            ByteBuffer buf=plane.getBuffer();
            if (plane.getPixelStride()!=4) throw new IOException("不支援的色彩格式");
            samples++;
            if (nativeRows) {
                try {
                    if (shadow==null) shadow=ByteBuffer.allocateDirect(frameBytes);
                    int rows=syncDirect(buf,plane.getRowStride(),width,height,shadow,first);
                    if (rows==0) skipped++;
                    if (rows>=0) return rows;
                } catch (UnsatisfiedLinkError e) { log("舊版畫格函式庫，改送完整畫面"); }
                shadow=null;
                nativeRows=false;
            }
            if (fallback==null) fallback=new byte[frameBytes];
            if (plane.getRowStride()==width*4) buf.get(fallback);
            else for (int y=0;y<height;y++) {
                buf.position(y*plane.getRowStride());
                buf.get(fallback,y*width*4,width*4);
            }
            return height;
        }
    }
    synchronized void frame(ImageReader reader) {
        if (closing || reader!=active) return;
        try {
            long start=traceFrames ? SystemClock.elapsedRealtimeNanos() : 0;
            int rows=readFrame(reader);
            if (rows==0) return;
            long ready=traceFrames ? SystemClock.elapsedRealtimeNanos() : 0;
            int size=(rows&65535)*width*4;
            if (nativeRows) {
                if (!writeRows(shadow,width,height,rows)) throw new IOException("畫格通道寫入失敗");
            } else {
                out.writeInt(frameBytes);out.write(fallback);out.flush();
            }
            transmitted+=size;
            sentFrame(start,ready,size);
        } catch (Exception err) {
            if (refresh!=null) refresh.close();
            log("frame "+err);System.exit(1);
        }
    }
    // 在套件安裝完成後交由 Android 處理 activity-alias、分包、密度及自適應圖層。
    byte[] iconBytes(Context shell, String component) {
        final int edge=96;
        byte[] rgba=new byte[edge*edge*4];
        try {
            ComponentName launcher=ComponentName.unflattenFromString(component);
            Drawable icon=shell.getPackageManager().getActivityIcon(launcher);
            Bitmap bitmap=Bitmap.createBitmap(edge,edge,Bitmap.Config.ARGB_8888);
            try {
                icon.setBounds(0,0,edge,edge);
                icon.draw(new Canvas(bitmap));
                int[] argb=new int[edge*edge];
                bitmap.getPixels(argb,0,edge,0,0,edge,edge);
                int at=0;
                for (int c:argb) {
                    rgba[at++]=(byte)(c>>16); rgba[at++]=(byte)(c>>8);
                    rgba[at++]=(byte)c; rgba[at++]=(byte)(c>>>24);
                }
            } finally { bitmap.recycle(); }
        } catch (Exception | LinkageError e) { log("保留套件預覽圖示 "+e); return null; }
        return rgba;
    }
    void sendIcon(Context shell,String component) throws IOException {
        byte[] icon=iconBytes(shell,component);
        if (icon==null) return;
        out.writeInt(0x49434f4e);
        out.write(icon);
        out.flush();
        log("icon=96x96");
    }
    // 只列出使用者能直接開啟的應用，不傳送 APK、帳號或應用私有資料。
    void publish(Context shell) throws IOException {
        PackageManager pm=shell.getPackageManager();
        LinkedHashMap<String, ResolveInfo> apps=new LinkedHashMap<>();
        Intent launcher=new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
        for (ResolveInfo item:pm.queryIntentActivities(launcher,0)) {
            String id=item.activityInfo.packageName;
            if (!"com.android.vending".equals(id) &&
                    ((item.activityInfo.applicationInfo.flags & ApplicationInfo.FLAG_SYSTEM)!=0 ||
                    "os.agentic.accounts".equals(id))) continue;
            if (id.length()<=255 && id.matches("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)+"))
                apps.putIfAbsent(id,item);
            if (apps.size()==96) break;
        }
        ByteArrayOutputStream bytes=new ByteArrayOutputStream();
        DataOutputStream records=new DataOutputStream(bytes);
        int count=0;
        for (String id:apps.keySet()) {
            ResolveInfo item=apps.get(id);
            byte[] icon=iconBytes(shell,id+"/"+item.activityInfo.name);
            if (icon==null) continue;
            String title=id;
            try { title=item.loadLabel(pm).toString(); } catch (RuntimeException ignored) {}
            byte[] label=title.getBytes(StandardCharsets.UTF_8);
            if (label.length==0 || label.length>160) label=id.substring(0,Math.min(id.length(),160)).getBytes(StandardCharsets.US_ASCII);
            records.writeInt(id.length());records.writeInt(label.length);
            records.writeBytes(id);records.write(label);records.write(icon);
            count++;
        }
        synchronized (this) {
            if (closing) return;
            out.writeInt(0x414f534c);out.writeInt(count);bytes.writeTo(out);out.flush();
            log("catalog="+count);
        }
    }
    void refreshCatalog(Context shell) {
        try { publish(shell); } catch (Exception e) { log("略過捷徑同步 "+e.getClass().getSimpleName()); }
    }
    // 只在商店工作階段監聽系統安裝事件，連續更新合併為一次，不輪詢套件清單。
    HandlerThread updates;
    void watchStore(Context shell) {
        if (updates!=null) return;
        updates=new HandlerThread("AgenticOS-Apps");
        updates.start();
        Handler queue=new Handler(updates.getLooper());
        Runnable refresh=() -> refreshCatalog(shell);
        IntentFilter filter=new IntentFilter(Intent.ACTION_PACKAGE_ADDED);
        filter.addAction(Intent.ACTION_PACKAGE_REPLACED);
        filter.addDataScheme("package");
        try {
            shell.registerReceiver(new BroadcastReceiver() {
                @Override public void onReceive(Context context, Intent event) {
                    queue.removeCallbacks(refresh);
                    queue.postDelayed(refresh,450);
                }
            },filter,null,queue,Context.RECEIVER_NOT_EXPORTED);
        } catch (RuntimeException e) {
            // 部分 app_process 沒有可註冊廣播的 Application，只查詢套件變更序號。
            queue.post(new Runnable() {
                int sequence;
                public void run() {
                    try {
                        android.content.pm.ChangedPackages delta=shell.getPackageManager().getChangedPackages(sequence);
                        if (delta!=null) {
                            if (sequence!=0) refresh.run();
                            sequence=delta.getSequenceNumber();
                        }
                        queue.postDelayed(this,5000);
                    } catch (RuntimeException unavailable) { log("於關窗時同步捷徑"); }
                }
            });
        }
        queue.post(refresh);
    }
    void launch(Context shell,String name,boolean initial) throws Exception {
        if (!name.matches("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)+")) throw new IOException("套件名稱錯誤");
        if (language.matches("[a-zA-Z]{2,3}(-[a-zA-Z0-9]{2,8})*")) {
            try { cmd(0,"cmd","locale","set-app-locales",name,"--user","0","--locales",language); }
            catch (Exception err) { log("沿用 Android 系統語系 "+err); }
        }
        String resolved=cmd(0,"cmd","package","resolve-activity","--brief","--user","0",
            "-a","android.intent.action.MAIN","-c","android.intent.category.LAUNCHER","-p",name).trim();
        String component=resolved.substring(resolved.lastIndexOf('\n')+1);
        if (!component.startsWith(name+"/")) throw new IOException("找不到啟動入口 "+resolved);
        if (initial) sendIcon(shell,component);
        cmd(0,"cmd","activity","start-activity","--user","0","--display",""+displayId,
            "-a","android.intent.action.MAIN","-c","android.intent.category.LAUNCHER","-n",component);
        log("display="+displayId+" package="+name);
    }
    void run() throws Exception {
        String name=install();
        Class<?> at=Class.forName("android.app.ActivityThread");
        Object thread=at.getMethod("systemMain").invoke(null);
        Context system=(Context)at.getMethod("getSystemContext").invoke(thread);
        Context shell=system.createPackageContext("com.android.shell",0);
        // 先建立符合入口 Activity 的虛擬顯示器，避免固定橫向的引擎以直式短邊建立紋理。
        // 未宣告方向的 App 沿用預設值，建立後仍可用標題列按鈕旋轉。
        Intent mainIntent=new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setPackage(name);
        ResolveInfo entry=shell.getPackageManager().resolveActivity(mainIntent,0);
        if (entry!=null && entry.activityInfo!=null && name.equals(entry.activityInfo.packageName)) {
            int mode=entry.activityInfo.screenOrientation;
            if (mode==ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE ||
                mode==ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE ||
                mode==ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE ||
                mode==ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE) {
                int tmp=width;
                width=height;
                height=tmp;
            }
        }
        DisplayManager dm=(DisplayManager)shell.getSystemService(Context.DISPLAY_SERVICE);
        float requestedHz=0;
        if (modern && android.os.Build.VERSION.SDK_INT>=36) {
            Display main=dm.getDisplay(Display.DEFAULT_DISPLAY);
            if (main!=null && main.getSupportedModes().length==1) {
                float rate=main.getMode().getRefreshRate();
                requestedHz=Math.min(60f,rate);
                if (rate>0 && Math.round(rate)>rate && Math.round(rate)-rate<0.01f)
                    refresh=new MotionRefresh(rate);
            }
        }
        // 新版 Android 將事件注入移至 InputManagerGlobal，依系統提供的介面選擇。
        try {
            Class<?> global=Class.forName("android.hardware.input.InputManagerGlobal");
            inject=global.getMethod("injectInputEvent",InputEvent.class,int.class);
            manager=global.getMethod("getInstance").invoke(null);
        } catch (ClassNotFoundException | NoSuchMethodException legacy) {
            manager=shell.getSystemService(Context.INPUT_SERVICE);
            inject=manager.getClass().getMethod("injectInputEvent",InputEvent.class,int.class);
        }
        setDisplay=InputEvent.class.getMethod("setDisplayId",int.class);
        HandlerThread rendering=new HandlerThread("AgenticOS");
        rendering.start();
        handler=new Handler(rendering.getLooper());
        active=ImageReader.newInstance(width,height,PixelFormat.RGBA_8888,3);
        try {
            // 公開、獨立內容、移除時銷毀工作。絕不鏡射主螢幕或受保護的內容。
            int flags=DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC | DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY |
                    DisplayManager.class.getField("VIRTUAL_DISPLAY_FLAG_DESTROY_CONTENT_ON_REMOVAL").getInt(null);
            // 由框架判斷 shell 是否可使用受信任的第二螢幕，讓系統對話框和輸入焦點留在同一視窗。
            if (system.checkSelfPermission("android.permission.ADD_TRUSTED_DISPLAY")==0)
                flags|=DisplayManager.class.getField("VIRTUAL_DISPLAY_FLAG_TRUSTED").getInt(null);
            // 讓次螢幕沿用實際顯示週期，避免把接近 60 Hz 的模式截成 59 Hz。
            VirtualDisplay display;
            if (requestedHz>0 && android.os.Build.VERSION.SDK_INT>=36) {
                VirtualDisplayConfig config=new VirtualDisplayConfig.Builder("AgenticOS",width,height,DPI)
                        .setFlags(flags).setSurface(active.getSurface()).setRequestedRefreshRate(requestedHz).build();
                display=dm.createVirtualDisplay(config);
            } else {
                display=dm.createVirtualDisplay("AgenticOS",width,height,DPI,active.getSurface(),flags);
            }
            if (display==null) throw new IOException("無法建立虛擬顯示器");
            try {
                displayId=display.getDisplay().getDisplayId();
                if (displayId<=0) throw new IOException("無效顯示器");
                launch(shell,name,true);
                beginFrames(display);
                boolean store="com.android.vending".equals(name);
                if (modern && store) watchStore(shell);
                if ("os.agentic.accounts".equals(name)) watchAccount(shell);
                while (true) {
                    int type=Integer.reverseBytes(in.readInt()), x=Integer.reverseBytes(in.readInt());
                    int y=Integer.reverseBytes(in.readInt()), b=Integer.reverseBytes(in.readInt());
                    in.readInt();
                    if (type==1) pointer(x,y,b);
                    else if (type==2) key(x,y!=0);
                    else if (type==5) changeSurface(display);
                    else if (modern && type==7 && x>0 && x<=255) {
                        byte[] target=new byte[x];
                        in.readFully(target);
                        String next=new String(target,StandardCharsets.US_ASCII);
                        try {
                            launch(shell,next,false);
                            store|="com.android.vending".equals(next);
                            if (store) watchStore(shell);
                        } catch (Exception e) { log("無法切換 "+e.getClass().getSimpleName()); }
                    }
                    else if (type==6) {
                        if (updates!=null) {
                            updates.quit();
                            updates.join(1800);
                            refreshCatalog(shell);
                        }
                        synchronized (this) {
                            closing=true;
                            if (refresh!=null) refresh.close();
                            active.setOnImageAvailableListener(null,null);
                            out.writeInt(0);
                            out.flush();
                        }
                        log("closed neon="+nativeRows+" frames="+samples+" skipped="+skipped+
                            " bytes="+transmitted+" full="+(samples*frameBytes));
                        return;
                    }
                    else throw new IOException("輸入事件無效");
                }
            } finally { display.release(); }
        } finally {
            synchronized (this) {
                closing=true;
                if (refresh!=null) refresh.close();
                releasePrevious();active.close();active=null;
            }
            if (updates!=null) updates.quit();
            rendering.quitSafely();
        }
    }
    public static void main(String[] args) {
        try {
            // app_process 不經一般應用的工作目錄初始化，資源載入器要求絕對路徑。
            System.setProperty("user.dir","/");
            Looper.prepareMainLooper();
            new Window().run();
        } catch (EOFException end) { log("closed"); }
        catch (Throwable error) { log(android.util.Log.getStackTraceString(error));error.printStackTrace();System.exit(1); }
    }
}
