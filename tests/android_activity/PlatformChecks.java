package org.example.navigation;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.ContextWrapper;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.BlendMode;
import android.graphics.BlendModeColorFilter;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.Insets;
import android.graphics.Matrix;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.os.Process;
import android.os.StrictMode;
import android.os.SystemClock;
import android.view.View;
import android.view.WindowInsets;
import java.io.File;
import java.io.FileOutputStream;
import java.io.RandomAccessFile;
import java.io.PrintStream;
import java.nio.ByteOrder;
import java.nio.MappedByteBuffer;
import java.nio.ReadOnlyBufferException;
import java.nio.channels.FileChannel;
import java.security.SecureRandom;
import java.util.Arrays;
import java.util.Iterator;
import java.util.LinkedList;
import java.util.ListIterator;
import java.util.regex.Pattern;
import java.util.regex.Matcher;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.LinkedHashSet;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ThreadFactory;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import org.json.JSONObject;
import static org.example.navigation.Storage.check;

final class PlatformChecks {
    private static void checkNumericProperties() {
        android.util.FloatProperty<float[]> opacity=new android.util.FloatProperty<float[]>("opacity") {
            public Float get(float[] target){return target[0];}
            public void setValue(float[] target,float value){target[0]=value;}
        };
        android.util.IntProperty<int[]> count=new android.util.IntProperty<int[]>("count") {
            public Integer get(int[] target){return target[0];}
            public void setValue(int[] target,int value){target[0]=value;}
        };
        float[] floats={0};
        int[] ints={0};
        android.util.Property<float[],Float> property=opacity;
        property.set(floats,0.75f);
        count.set(ints,27);
        check(floats[0]==0.75f && ints[0]==27 && opacity.getType()==Float.class &&
              count.getType()==Integer.class && "count".equals(count.getName()),"動畫數值屬性型別與寫入");
        try {property.set(floats,null);throw new AssertionError("數值不可為空");}
        catch(NullPointerException expected){}
    }
    private static void checkGlMatrix() {
        float[] m=new float[34];
        m[0]=42f;
        m[33]=77f;
        android.opengl.Matrix.setIdentityM(m,1);
        android.opengl.Matrix.translateM(m,1,2f,3f,-5f);
        android.opengl.Matrix.scaleM(m,1,2f,4f,1f);
        float[] points={1,2,3,1};
        android.opengl.Matrix.multiplyMV(points,0,m,1,points,0);
        check(points[0]==4 && points[1]==11 && points[2]==-2 && points[3]==1,"矩陣與向量相乘");
        check(android.opengl.Matrix.invertM(m,17,m,1),"可逆矩陣");
        android.opengl.Matrix.multiplyMM(m,1,m,1,m,17);
        for(int i=0;i<16;i++) check(m[i+1]==(i%5==0 ? 1f : 0f),"矩陣相乘與反矩陣");
        check(!android.opengl.Matrix.invertM(m,1,new float[16],0) && m[1]==1f &&
                m[0]==42 && m[33]==77,"不可逆矩陣與輸出邊界");
        android.opengl.Matrix.setRotateM(m,1,90f,0f,0f,1f);
        android.opengl.Matrix.transposeM(m,1,m,1);
        check(Math.abs(m[2]+1f)<0.0001f && Math.abs(m[5]-1f)<0.0001f,"旋轉與轉置");
        check(android.opengl.Matrix.length(3,4,0)==5,"向量長度");
        try {
            android.opengl.Matrix.setIdentityM(m,19);
            throw new AssertionError("矩陣越界");
        } catch(ArrayIndexOutOfBoundsException expected) {}
    }

    public static final class Example {
        final int number;
        public Example() { number = 17; }
    }
    static class CloneBase {
        int count = 3;
        Object copy() throws CloneNotSupportedException {return super.clone();}
    }
    static final class CloneLeaf extends CloneBase implements Cloneable {
        static int calls;
        long stamp=0x1234567876543210L;
        int[] data={9};
        CloneLeaf(){calls++;}
    }
    public static final class Writable {
        private long wide;
        public static int signedField;
        public static boolean switchField;
        public static String label;
        public static final String constant = "fixed";
    }
    public static final class Hidden {
        private Hidden() {}
    }
    public static final class ServiceExample implements Runnable {
        public ServiceExample(){serviceInstances++;}
        public void run(){ }
    }
    static int serviceInstances;
    static int audioFocusEvents;
    static int localBroadcasts, audioEvents, surfaceEvents, accountEvents, mediaEvents;
    static void legacyHttp() throws Exception {
        org.apache.http.ProtocolVersion version=new org.apache.http.HttpVersion(1,1);
        check(version.getMajor()==1 && version.getMinor()==1 && "HTTP".equals(version.getProtocol()),"HTTP 版本");
        org.apache.http.params.AbstractHttpParams delegated=new org.apache.http.params.AbstractHttpParams(){
            Object data;
            public Object getParameter(String key){return data;}
            public org.apache.http.params.HttpParams setParameter(String key,Object value){data=value;return this;}
            public boolean removeParameter(String key){data=null;return true;}
            public org.apache.http.params.HttpParams copy(){return this;}
        };
        delegated.setIntParameter("value",19);
        check(delegated.getIntParameter("value",0)==19 && Integer.valueOf(19).equals(delegated.getParameter("value")),
                "HTTP 抽象參數委派");
        org.apache.http.params.HttpParams params=new org.apache.http.params.BasicHttpParams();
        params.setIntParameter("n",17).setBooleanParameter("b",true).setLongParameter("w",0x100000001L);
        org.apache.http.params.HttpParams copy=params.copy();
        check(copy.getIntParameter("n",-1)==17 && copy.getLongParameter("w",0)==0x100000001L &&
              copy.getBooleanParameter("b",false) && copy.removeParameter("n") &&
              copy.getIntParameter("n",8)==8 && params.getIntParameter("n",0)==17,
              "HTTP 參數型別和快照");
        check(Class.forName("org.apache.http.params.BasicHttpParams")==params.getClass() &&
            org.apache.http.params.HttpParams.class.isInstance(params),"選用函式庫類別");
        org.apache.http.protocol.HttpRequestHandlerRegistry routes=new org.apache.http.protocol.HttpRequestHandlerRegistry();
        org.apache.http.protocol.HttpRequestHandler exact=new org.apache.http.protocol.HttpRequestHandler(){
            public void handle(org.apache.http.HttpRequest r, org.apache.http.HttpResponse s, org.apache.http.protocol.HttpContext c){}
        };
        org.apache.http.protocol.HttpRequestHandler prefix=new org.apache.http.protocol.HttpRequestHandler(){
            public void handle(org.apache.http.HttpRequest r, org.apache.http.HttpResponse s, org.apache.http.protocol.HttpContext c){}
        };
        routes.register("*",exact);
        routes.register("/local/*",prefix);
        routes.register("/local/test",exact);
        check(routes.lookup("/local/test?v=1")==exact && routes.lookup("/local/other")==prefix,"HTTP 路由比對");
        routes.unregister("/local/test");
        check(routes.lookup("/local/test")==prefix,"HTTP 路由移除");
        org.apache.http.protocol.BasicHttpProcessor chain=new org.apache.http.protocol.BasicHttpProcessor();
        final StringBuilder order=new StringBuilder();
        chain.addInterceptor(new org.apache.http.HttpRequestInterceptor(){
            public void process(org.apache.http.HttpRequest r,org.apache.http.protocol.HttpContext c){order.append("B");}
        });
        chain.addInterceptor(new org.apache.http.HttpRequestInterceptor(){
            public void process(org.apache.http.HttpRequest r,org.apache.http.protocol.HttpContext c){order.append("A");}
        },0);
        chain.addInterceptor(new org.apache.http.protocol.ResponseContent());
        chain.process((org.apache.http.HttpRequest)null,new org.apache.http.protocol.BasicHttpContext());
        check(chain.getRequestInterceptorCount()==2 && chain.getResponseInterceptorCount()==1 &&
              "AB".equals(order.toString()),"請求與回應的攔截器順序");
        org.apache.http.protocol.HttpService service=new org.apache.http.protocol.HttpService(chain,
            new org.apache.http.impl.NoConnectionReuseStrategy(),new org.apache.http.impl.DefaultHttpResponseFactory());
        service.setHandlerResolver(routes);
        service.setParams(params);
        check(service.getParams()==params,"HTTP 服務設定");
    }
    static void checkVolumes(Activity ctx) throws Exception {
        android.os.storage.StorageManager sm=ctx.getSystemService(android.os.storage.StorageManager.class);
        java.util.UUID data=sm.getUuidForPath(ctx.getFilesDir());
        java.io.File filesRoot=ctx.getFilesDir();
        android.os.StatFs usage=new android.os.StatFs(filesRoot.getPath());
        check(usage.getBlockSizeLong()*usage.getBlockCountLong()==usage.getTotalBytes()
                && usage.getBlockSizeLong()*usage.getAvailableBlocksLong()==usage.getAvailableBytes()
                && filesRoot.getTotalSpace()==usage.getTotalBytes() && filesRoot.getFreeSpace()>0
                && filesRoot.getUsableSpace()<=usage.getAvailableBytes()
                && android.os.Environment.getExternalStorageDirectory().getTotalSpace()==0,"資料區容量與區塊");
        android.system.StructStatVfs vfs=android.system.Os.statvfs(filesRoot.getPath());
        check(vfs.f_blocks*vfs.f_frsize==usage.getTotalBytes() && vfs.f_bsize==usage.getBlockSizeLong()
                && vfs.f_bavail>0 && vfs.f_bavail<=usage.getAvailableBlocksLong() && vfs.f_ffree<vfs.f_files,"資料區檔案系統快照");
        try {
            android.system.Os.statvfs(filesRoot.getPath()+"/missing-vfs");
            throw new AssertionError("不存在的路徑");
        } catch(android.system.ErrnoException expected) {
            check(expected.errno==android.system.OsConstants.ENOENT,"目錄不存在");
        }
        usage.restat(filesRoot.getPath());
        check(sm == ctx.getSystemService("storage") && data.equals(android.os.storage.StorageManager.UUID_DEFAULT)
                && data.equals(ctx.getApplicationInfo().storageUuid) && sm.getAllocatableBytes(data)>0,"儲存空間識別");
        android.os.storage.StorageVolume v=sm.getPrimaryStorageVolume();
        check(sm.getStorageVolumes().get(0)==v && v.isPrimary() && !v.isRemovable() && v.isEmulated()
                && v.getUuid()==null && v.getState().equals(android.os.Environment.getExternalStorageState())
                && sm.getStorageVolume(ctx.getFilesDir())==null && sm.getStorageVolume(android.os.Environment.getExternalStorageDirectory())==v,"外部儲存區");
        java.io.File cache=ctx.getCacheDir();
        sm.setCacheBehaviorGroup(cache,true);
        check(sm.isCacheBehaviorGroup(cache),"儲存群組");
        sm.setCacheBehaviorGroup(cache,false);
        android.app.usage.StorageStatsManager stats=ctx.getSystemService(android.app.usage.StorageStatsManager.class);
        String pkg=ctx.getPackageName();
        android.os.UserHandle handle=android.os.Process.myUserHandle();
        android.app.usage.StorageStats before=stats.queryStatsForPackage(data,pkg,handle);
        java.io.File probe=new java.io.File(cache,"volume.dat");
        java.io.FileWriter out=new java.io.FileWriter(probe);
        out.write("測"); out.close();
        android.app.usage.StorageStats after=stats.queryStatsForPackage(data,pkg,handle);
        check(before.getAppBytes()>0 && before.getDataBytes()+3==after.getDataBytes()
                && before.getCacheBytes()+3==after.getCacheBytes() && probe.delete()
                && stats.queryStatsForPackage(data,pkg,handle).getCacheBytes()==before.getCacheBytes(),"儲存區統計");
    }
    public static final class ParcelItem implements android.os.Parcelable {
        final int value;
        ParcelItem(int value) { this.value = value; }
        public int describeContents() { return 0; }
        public void writeToParcel(android.os.Parcel target, int flags) {
            target.writeInt(value);
            target.writeInt(flags);
        }
        public static final Creator<ParcelItem> CREATOR = new Creator<ParcelItem>() {
            public ParcelItem createFromParcel(android.os.Parcel source) {
                return new ParcelItem(source.readInt() + source.readInt());
            }
            public ParcelItem[] newArray(int n) { return new ParcelItem[n]; }
        };
    }
    private static void codecCheck(Activity ctx, String mime, boolean video, String asset) throws Exception {
        android.media.MediaFormat format=video?android.media.MediaFormat.createVideoFormat(mime,64,48):
            android.media.MediaFormat.createAudioFormat(mime,48000,1);
        String name=new android.media.MediaCodecList(android.media.MediaCodecList.ALL_CODECS).findDecoderForFormat(format);
        check(name!=null,"測試解碼器必須可用");
        android.media.MediaCodec codec=android.media.MediaCodec.createByCodecName(name);
        if(video){
            android.media.MediaCodecInfo.VideoCapabilities caps=codec.getCodecInfo()
                .getCapabilitiesForType("video/avc").getVideoCapabilities();
            check(caps.isSizeSupported(64,48) && caps.getSupportedPerformancePoints()==null &&
                caps.getAchievableFrameRatesFor(64,48)==null,"軟體解碼尺寸支援不保證裝置效能");
        }
        android.graphics.SurfaceTexture texture=null;
        android.view.Surface surface=null;
        if(video){
            texture=new android.graphics.SurfaceTexture(false);
            texture.setDefaultBufferSize(64,48);
            surface=new android.view.Surface(texture);
        }
        codec.configure(format,surface,null,0);
        codec.start();
        android.os.Bundle rateHint=new android.os.Bundle();
        rateHint.putFloat("operating-rate",video ? 24f : 48000f);
        codec.setParameters(rateHint);
        java.io.InputStream stream=ctx.getAssets().open(asset);
        byte[] data=new byte[4096];
        int n=stream.read(data);
        stream.close();
        int slot=codec.dequeueInputBuffer(0);
        check(slot>=0 && n>0,"取得解碼輸入");
        codec.getInputBuffer(slot).put(data,0,n);
        codec.queueInputBuffer(slot,0,n,56789L,android.media.MediaCodec.BUFFER_FLAG_END_OF_STREAM);
        android.media.MediaCodec.BufferInfo info=new android.media.MediaCodec.BufferInfo();
        int index=codec.dequeueOutputBuffer(info,0);
        check(index==android.media.MediaCodec.INFO_OUTPUT_FORMAT_CHANGED,"解碼輸出格式通知");
        index=codec.dequeueOutputBuffer(info,0);
        check(index>=0 && info.size>0 && info.presentationTimeUs==56789L,"解碼時間戳及畫格");
        if(!video){
            java.nio.ByteBuffer samples=codec.getOutputBuffer(index);
            check(samples.remaining()==info.size && samples.isReadOnly(),"音訊長度與唯讀緩衝區");
            boolean sound=false;
            while(samples.hasRemaining())if(samples.get()!=0){sound=true;break;}
            check(sound,"音訊解碼有訊號");
        }
        codec.releaseOutputBuffer(index,video);
        if(video){
            final Bitmap sample=Bitmap.createBitmap(64,48,Bitmap.Config.ARGB_8888);
            android.view.PixelCopy.request(surface,sample,new android.view.PixelCopy.OnPixelCopyFinishedListener(){
                public void onPixelCopyFinished(int result){
                    int color=sample.getPixel(32,24);
                    check(result==0 && ((color>>16)&255)>240 && (color&255)<12,"讀回實際解碼像素");
                }
            },new Handler(ctx.getMainLooper()));
        }
        index=codec.dequeueOutputBuffer(info,0);
        check(index>=0 && info.flags==4 && info.size==0,"解碼結束標記");
        codec.releaseOutputBuffer(index,false);
        codec.flush();
        codec.stop();
        codec.release();
        if(surface!=null){surface.release();texture.release();}
    }

    private static native void missingNativeMethod();
    static final class RangeText implements java.text.CharacterIterator {
        final String text="_中😃文_";
        int index=1;
        public int getBeginIndex(){return 1;}
        public int getEndIndex(){return text.length()-1;}
        public int getIndex(){return index;}
        public char current(){return index==getEndIndex()?DONE:text.charAt(index);}
        public char setIndex(int i){index=i;return current();}
        public char first(){return setIndex(getBeginIndex());}
        public char last(){return setIndex(getEndIndex()-1);}
        public char next(){return setIndex(Math.min(index+1,getEndIndex()));}
        public char previous(){return index==1?DONE:setIndex(index-1);}
        public Object clone(){RangeText copy=new RangeText();copy.index=index;return copy;}
    }
    static void checkZipStream(java.io.File module) throws Exception {
        java.util.zip.ZipInputStream stream=new java.util.zip.ZipInputStream(new java.io.FileInputStream(module));
        check(stream.read()==-1 && "AndroidManifest.xml".equals(stream.getNextEntry().getName()),"壓縮串流的第一項");
        check(stream.read()!=-1,"讀取清單");
        stream.closeEntry();
        check(stream.read()==-1 && stream.getNextEntry().isDirectory(),"關閉項目與空目錄");
        check(stream.getNextEntry().getSize()==1 && stream.available()==1 && stream.read()=='X'
                && stream.read()==-1 && stream.getNextEntry()==null,"串流項目的資料與結尾");
        stream.close();
        try {stream.getNextEntry();throw new AssertionError("已關閉的 ZIP");}
        catch(java.io.IOException expected){}
    }
    static void checkTextSizing(Activity ctx) {
        java.text.BreakIterator characters=java.text.BreakIterator.getCharacterInstance();
        characters.setText(new RangeText());
        check(characters.first()==1 && characters.next()==2 && characters.next()==4 &&
                characters.next()==5 && characters.next()==-1,"分段器保留非零起點與 UTF-16 索引");
        try {characters.isBoundary(0);throw new AssertionError("不得查詢起點前的字元");}
        catch(IllegalArgumentException expected){}
        android.graphics.Paint packedPaint=new android.graphics.Paint();
        long packedColor=android.graphics.Color.pack(0xbe5a2701);
        packedPaint.setColor(packedColor);
        check(packedPaint.getColorLong()==packedColor && packedPaint.getColor()==0xbe5a2701 &&
                android.graphics.Color.toArgb(android.graphics.Color.pack(1f,0f,0f,0.5f))==0x80ff0000 &&
                android.graphics.Color.red(packedColor)==90f/255f,"sRGB 長整數色彩與透明度");
        android.widget.TextView autoLabel=new android.widget.TextView(ctx);
        check(autoLabel.getTextLocale().equals(java.util.Locale.getDefault()) &&
                autoLabel.getPaint().getTextLocales().equals(android.os.LocaleList.getDefault()),"文字採系統語系");
        android.os.LocaleList preferredLocales=new android.os.LocaleList(java.util.Locale.JAPAN,java.util.Locale.FRANCE);
        autoLabel.setTextLocales(preferredLocales);
        android.graphics.Paint localCopy=new android.graphics.Paint(autoLabel.getPaint());
        autoLabel.setTextLocale(java.util.Locale.ITALY);
        check(autoLabel.getPaint().getTextLocale().equals(java.util.Locale.ITALY)
                && localCopy.getTextLocales().size()==2 && localCopy.getTextLocale().equals(java.util.Locale.JAPAN),"文字語系覆寫與畫筆快照");
        try { localCopy.setTextLocales(android.os.LocaleList.getEmptyLocaleList());throw new AssertionError("空語系列表"); }
        catch(IllegalArgumentException expected){}
        autoLabel.setText("AAAAAA");
        autoLabel.setSingleLine(true);
        autoLabel.setAutoSizeTextTypeUniformWithPresetSizes(new int[]{32,0,12,32,-1},0);
        int[] choices=autoLabel.getAutoSizeTextAvailableSizes();
        check(choices.length==2 && choices[0]==12 && choices[1]==32 && autoLabel.getAutoSizeMinTextSize()==12 &&
                autoLabel.getAutoSizeStepGranularity()==-1,"候選字級排序與去重");
        choices[0]=125;
        autoLabel.measure(0x40000010,0x40000040);
        check(autoLabel.isHorizontallyScrollable() && autoLabel.getTextSize()==32f,"單行可水平捲動時保留字級");
        autoLabel.setHorizontallyScrolling(false);
        autoLabel.measure(0x40000010,0x40000040);
        check(!autoLabel.isHorizontallyScrollable() && autoLabel.getTextSize()==12f,"狹小空間採最小候選字級");
        autoLabel.measure(0x400001f4,0x40000060);
        check(autoLabel.getTextSize()==32f,"加寬後重新選擇字級");
        autoLabel.setAutoSizeTextTypeUniformWithConfiguration(10,30,5,0);
        check(autoLabel.getAutoSizeTextAvailableSizes().length==5 && autoLabel.getAutoSizeStepGranularity()==5,"等距字級");
        autoLabel.setAutoSizeTextTypeWithDefaults(0);
        check(autoLabel.getAutoSizeTextType()==0 && autoLabel.getAutoSizeTextAvailableSizes().length==0,"關閉自動字級");
    }
    static void checkMac() throws Exception {
        String[] names={"HmacSHA1","HmacSHA256","HmacSHA384","HmacSHA512"};
        String[] reference={"KoBTqlDCGtHPpPDTlbzFXXQz6kc=", "RK7lMcevGc9CZzPDbBf/VeWbYB1BnLpZfMe3oWXhv7I=", "SXQ2Cbw58/BjVnLddGBui6E+ISVn8owuDd/PouCIIsZ7XB5XEGQ+ghCVIdaWqs4l", "SYbJZuZqt24bcRB+AZkzTBitFUwmkx6FoplcYx/EFYUQaXX62VAPIYkioehx4C+xGhT5hGgR1M20tT91koofuw=="};
        for(int i=0;i<names.length;i++){
            byte[] expected=android.util.Base64.decode(reference[i],0);
            javax.crypto.Mac mac=javax.crypto.Mac.getInstance(names[i]);
            mac.init(new javax.crypto.spec.SecretKeySpec(new byte[]{1,2,3,4},names[i]));
            mac.update((byte)9);
            mac.update(new byte[]{6,8,7,5},1,2);
            check(mac.getMacLength()==expected.length && Arrays.equals(mac.doFinal(),expected)
                && Arrays.equals(mac.doFinal(new byte[]{9,8,7}),expected),"JDK 17 訊息鑑別與重設");
            mac.update(new byte[]{9,8,7});
            byte[] out=new byte[expected.length+2];
            mac.doFinal(out,1);
            check(Arrays.equals(Arrays.copyOfRange(out,1,out.length-1),expected),"訊息鑑別輸出位移");
        }
    }
    static void checkCompression() throws Exception {
        java.util.zip.CRC32 checkSum=new java.util.zip.CRC32();
        byte[] digits="123456789".getBytes("US-ASCII");
        checkSum.update('1');
        checkSum.update(digits,1,8);
        check(checkSum.getValue()==0xcbf43926L,"分段 CRC32");
        checkSum.reset();
        java.nio.ByteBuffer block=java.nio.ByteBuffer.wrap(digits);
        checkSum.update(block);
        check(checkSum.getValue()==0xcbf43926L && block.remaining()==0,"緩衝區 CRC32");
        java.io.ByteArrayOutputStream serialSink=new java.io.ByteArrayOutputStream();
        java.io.ObjectOutputStream objects=new java.io.ObjectOutputStream(serialSink);
        objects.writeUTF("A");
        objects.writeObject("中");
        objects.writeObject("中");
        objects.writeObject(null);
        objects.writeObject(new byte[]{1,2,3});
        objects.close();
        check(Arrays.equals(serialSink.toByteArray(),android.util.Base64.decode("rO0ABXcDAAFBdAAD5LitcQB+AABwdXIAAltCrPMX+AYIVOACAAB4cAAAAAMBAgM=",0)),
            "與 JDK 17 物件串流比對");
        byte[] zipSource=new byte[]{15,4,3,-1,80,100};
        java.io.ByteArrayOutputStream zipSink=new java.io.ByteArrayOutputStream();
        android.util.Base64OutputStream zippedText=new android.util.Base64OutputStream(zipSink,android.util.Base64.NO_WRAP);
        java.util.zip.GZIPOutputStream gzWriter=new java.util.zip.GZIPOutputStream(zippedText);
        gzWriter.write(zipSource[0]);gzWriter.write(zipSource,1,zipSource.length-1);
        gzWriter.finish();
        gzWriter.finish();
        gzWriter.close();
        zippedText.close();
        byte[] zipBody=android.util.Base64.decode(zipSink.toString("UTF-8"),android.util.Base64.NO_WRAP);
        java.util.zip.GZIPInputStream gzReader=new java.util.zip.GZIPInputStream(new java.io.ByteArrayInputStream(zipBody),64);
        byte[] dstZip=new byte[zipSource.length];
        check(gzReader.read(dstZip)==zipSource.length && Arrays.equals(dstZip,zipSource) && gzReader.read()==-1,
              "巢狀 GZIP 與 Base64 串流");
        gzReader.close();
        zipBody[zipBody.length-7]^=1;
        try {
            java.io.InputStream damaged=new java.util.zip.GZIPInputStream(new java.io.ByteArrayInputStream(zipBody));
            while(damaged.read()!=-1){}
            throw new AssertionError("接受檢查碼不符的壓縮串流");
        }catch(java.util.zip.ZipException expected){}
        zipSink.reset();
        java.util.zip.DeflaterOutputStream zWriter=new java.util.zip.DeflaterOutputStream(zipSink);
        zWriter.write(zipSource);zWriter.close();
        java.util.zip.InflaterInputStream zReader=new java.util.zip.InflaterInputStream(new java.io.ByteArrayInputStream(zipSink.toByteArray()));
        check(zReader.skip(2)==2 && zReader.read()==3 && !zReader.markSupported(),"zlib 分段讀取");
        zReader.close();
        byte[] compressed=zipSink.toByteArray();
        for(boolean rawBlock:new boolean[]{false,true}){
            java.util.zip.Inflater inflater=new java.util.zip.Inflater(rawBlock);
            if(rawBlock)inflater.setInput(compressed,2,compressed.length-6);
            else inflater.setInput(compressed);
            byte[] decoded=new byte[zipSource.length];
            int firstBlock=inflater.inflate(decoded,0,2);
            check(firstBlock==2 && inflater.inflate(decoded,2,decoded.length-2)==decoded.length-2 &&
                inflater.finished() && inflater.getBytesWritten()==zipSource.length &&
                Arrays.equals(zipSource,decoded),"分段解壓與位移");
            inflater.reset();
            check(!inflater.finished() && inflater.needsInput() && inflater.getRemaining()==0 &&
                inflater.getBytesRead()==0,"重設解壓器");
            java.util.zip.Deflater pack=new java.util.zip.Deflater(1,rawBlock);
            pack.setStrategy(java.util.zip.Deflater.DEFAULT_STRATEGY);
            pack.setInput(zipSource,0,zipSource.length);
            pack.finish();
            byte[] resultBlock=new byte[128];
            int packed=pack.deflate(resultBlock,3,125);
            check(pack.finished() && pack.getBytesRead()==zipSource.length && packed>0,"壓縮與排出");
            inflater.setInput(resultBlock,3,packed);
            Arrays.fill(decoded,(byte)0);
            check(inflater.inflate(decoded)==zipSource.length && inflater.finished() &&
                Arrays.equals(zipSource,decoded),"原始及含標頭壓縮往返");
            pack.reset();
            check(pack.needsInput() && !pack.finished(),"重設壓縮器");
            pack.end();
            inflater.end();
        }
    }

    private static void screenCapabilities(Activity ctx) throws Exception {
        android.content.ContentResolver readOnly=ctx.getContentResolver();
        check(!android.provider.Settings.Secure.putString(readOnly,"fixture","blocked") &&
                android.provider.Settings.Secure.getString(readOnly,"fixture")==null &&
                !android.provider.Settings.System.putFloat(readOnly,"font_scale",2f) &&
                android.provider.Settings.System.getFloat(readOnly,"font_scale",0f)==1f,"工作階段設定唯讀");
        android.content.pm.PermissionInfo camera=ctx.getPackageManager().getPermissionInfo("android.permission.CAMERA",0);
        check("android".equals(camera.packageName) && "android.permission.CAMERA".equals(camera.name) &&
                camera.getProtection()==1 && (camera.getProtectionFlags() & 4096)!=0 &&
                ctx.checkSelfPermission(camera.name)==-1,"權限資訊不等於授權");
        try {
            ctx.getPackageManager().getPermissionInfo("missing.permission.X",0);
            throw new AssertionError("未知權限");
        } catch(android.content.pm.PackageManager.NameNotFoundException expected) { }
        android.view.WindowManager windows=ctx.getWindowManager();
        android.hardware.display.DisplayManager displays=ctx.getSystemService(android.hardware.display.DisplayManager.class);
        check(ctx.getPackageManager().getSystemSharedLibraryNames().length==0 &&
                ctx.getPackageManager().getSystemAvailableFeatures().length==0 &&
                ctx.getAssets().getLocales()!=null,"應用程式資源與系統能力");
        check(android.util.DisplayMetrics.DENSITY_DEVICE_STABLE==ctx.getResources().getDisplayMetrics().densityDpi,
                "固定螢幕密度");
        android.view.Display primary=windows.getDefaultDisplay();
        android.graphics.Rect screenBounds=new android.graphics.Rect();
        primary.getRectSize(screenBounds);
        check(windows==ctx.getSystemService(Context.WINDOW_SERVICE) &&
            displays.getDisplay(0)==primary && displays.getDisplay(3)==null && displays.getDisplays().length==1 &&
            displays.getDisplays()[0]==primary && primary.getSupportedModes()[0]==primary.getMode() &&
            primary.getMode().getPhysicalWidth()==screenBounds.width() && primary.getMode().getPhysicalHeight()==screenBounds.height()
            && screenBounds.width()==960 && screenBounds.height()==540 &&
            primary.getHdrCapabilities().getSupportedHdrTypes().length==0,"視窗與顯示器一致");
    }
    private static void userRestrictions(Activity ctx) {
        android.os.UserManager users=ctx.getSystemService(android.os.UserManager.class);
        android.os.UserHandle localHandle=Process.myUserHandle();
        android.os.UserHandle remoteHandle=android.os.UserHandle.getUserHandleForUid(110000);
        check(users==ctx.getSystemService(Context.USER_SERVICE) && users.isSystemUser() &&
                users.isUserUnlocked() && users.isUserRunning(localHandle) &&
                users.getUserForSerialNumber(users.getSerialNumberForUser(localHandle)).equals(localHandle) &&
                users.getUserProfiles().contains(localHandle) && !users.isUserRunning(remoteHandle) &&
                users.getSerialNumberForUser(remoteHandle)==-1,"單使用者工作階段");
        android.os.Parcel handles = android.os.Parcel.obtain();
        remoteHandle.writeToParcel(handles,0);
        handles.writeParcelable(localHandle,0);
        android.os.UserHandle.writeToParcel(null,handles);
        android.os.UserHandle.writeToParcel(remoteHandle,handles);
        handles.setDataPosition(0);
        check(remoteHandle.equals(android.os.UserHandle.CREATOR.createFromParcel(handles)) &&
                localHandle.equals(handles.readParcelable(null)) &&
                android.os.UserHandle.readFromParcel(handles)==null &&
                remoteHandle.equals(android.os.UserHandle.readFromParcel(handles)) &&
                handles.dataAvail()==0,"使用者識別資料的 Parcel 往返");
        handles.recycle();
        check(users.getApplicationRestrictions(ctx.getPackageName()).isEmpty(),"套件未受管理");
        check(android.util.EventLog.writeEvent(88,42)==0 && android.util.EventLog.writeEvent(88,1L)==0
                && android.util.EventLog.writeEvent(88,1.5f)==0 && android.util.EventLog.writeEvent(88,"test")==0
                && android.util.EventLog.writeEvent(88,"test",42)==0
                && android.util.EventLog.getTagName(88)==null
                && android.util.EventLog.getTagCode("test")==-1, "系統事件紀錄隔離");
        android.service.quicksettings.TileService.requestListeningState(ctx,
                new android.content.ComponentName(ctx.getPackageName(),"org.example.navigation.TestTile"));
        try {
            android.service.quicksettings.TileService.requestListeningState(ctx,
                    new android.content.ComponentName("org.example.other","org.example.other.TestTile"));
            throw new AssertionError("不應更新其他套件的快速設定磁貼");
        } catch (SecurityException expected) {}
        try {
            users.getApplicationRestrictions("org.example.other");
            check(false,"禁止跨套件查詢管理限制");
        } catch(SecurityException expected) { }
    }
    static void context(Activity ctx) throws Exception {
        {
            javax.microedition.khronos.egl.EGL10 egl=(javax.microedition.khronos.egl.EGL10)
                javax.microedition.khronos.egl.EGLContext.getEGL();
            javax.microedition.khronos.egl.EGLDisplay legacy=egl.eglGetDisplay(egl.EGL_DEFAULT_DISPLAY);
            check(egl==javax.microedition.khronos.egl.EGLContext.getEGL()
                && legacy==egl.EGL_NO_DISPLAY && egl.eglGetCurrentContext()==egl.EGL_NO_CONTEXT
                && !egl.eglInitialize(legacy,new int[2])
                && egl.eglGetError()==egl.EGL_BAD_DISPLAY && egl.eglGetError()==egl.EGL_SUCCESS,
                "舊版 EGL 在沒有顯示器時的回傳值與錯誤碼");
            int[] configCount={-1};
            check(!egl.eglGetConfigs(legacy,null,0,configCount) && configCount[0]==-1 &&
                    egl.eglGetError()==egl.EGL_BAD_DISPLAY,"無效顯示器不得提供 EGL 組態");
            android.opengl.EGLDisplay display=android.opengl.EGL14.eglGetDisplay(0);
            check(display==android.opengl.EGL14.EGL_NO_DISPLAY &&
                !android.opengl.EGL14.eglInitialize(display,new int[2],0,new int[2],1)
                && android.opengl.EGL14.eglGetError()==android.opengl.EGL14.EGL_BAD_DISPLAY
                && android.opengl.EGL14.eglGetError()==android.opengl.EGL14.EGL_SUCCESS,
                "宿主合成器不公開 EGL 顯示器，錯誤碼讀取後重設");
        }
        check(Double.isInfinite(1d/0d) && Double.isInfinite(-1d/0d) &&
              !Double.isInfinite(Double.NaN) && !Double.isFinite(Double.NaN)
              && Double.isFinite(-2.0), "雙精度浮點範圍");
        {
            android.graphics.Path lines=new android.graphics.Path();
            lines.moveTo(1,2);
            lines.lineTo(4,6);
            lines.moveTo(0,2);
            lines.lineTo(10,2);
            android.graphics.PathMeasure m=new android.graphics.PathMeasure(lines,false);
            float[] pos=new float[2],tan=new float[2];
            check(!m.isClosed() && m.getLength()==5f && m.getPosTan(2.5f,pos,tan)
                && pos[0]==2.5f && pos[1]==4f && tan[0]==.6f && tan[1]==.8f,
                "路徑量測、內插與單位切線");
            android.graphics.Path slice=new android.graphics.Path();
            check(m.nextContour() && m.getLength()==10f && m.getSegment(2,8,slice,true)
                && !m.getSegment(4,2,slice,false) && !m.nextContour(),"分段路徑");
            m.setPath(slice,true);
            check(m.isClosed() && m.getLength()==12f && m.getPosTan(8,pos,null) && pos[0]==6,
                "強制閉合與反向區段");
            android.graphics.Matrix shift=new android.graphics.Matrix();
            shift.setTranslate(3,-1);
            android.graphics.Path transformed=new android.graphics.Path();
            transformed.addPath(lines,shift);
            transformed.offset(1,2);
            m.setPath(transformed,false);
            check(m.getLength()==5 && m.getPosTan(0,pos,null) && pos[0]==5 && pos[1]==3,
                "路徑附加、矩陣與位移");
            shift.setScale(2,2);
            transformed.transform(shift,slice);
            m.setPath(slice,false);
            check(m.getLength()==10 && m.nextContour() && m.getLength()==20,
                "多輪廓輸出路徑與縮放");
            slice.reset();
            slice.arcTo(new android.graphics.RectF(0,0,20,20),0,90,true);
            m.setPath(slice,false);
            check(m.getLength()>15.6f && m.getLength()<15.8f && !m.isClosed(),"四分之一圓弧");
            slice.reset();
            slice.addCircle(10,10,10,android.graphics.Path.Direction.CW);
            m.setPath(slice,false);
            check(m.getLength()>62 && m.getLength()<64 && m.isClosed(),"封閉圓周");
            m.setPath(null,false);
            check(m.getLength()==0f && !m.getPosTan(0,null,tan),"清除路徑量測");
            android.view.VelocityTracker tracker=android.view.VelocityTracker.obtain();
            for(int i=0;i<3;i++){
                android.view.MotionEvent e=android.view.MotionEvent.obtain(10,10+i*10,
                    i==0?0:2,3+i*10,50-i*5,0);
                tracker.addMovement(e);
                e.recycle();
            }
            tracker.computeCurrentVelocity(1000,750f);
            check(tracker.getXVelocity(0)==750f && tracker.getYVelocity()==-500f,
                "單點手勢速度、方向與上限");
            tracker.clear();
            tracker.computeCurrentVelocity(1000);
            check(tracker.getXVelocity()==0f && tracker.getYVelocity()==0f,"重設手勢速度");
            tracker.recycle();
            View panel=new View(ctx);
            panel.setVerticalFadingEdgeEnabled(true);
            panel.setFadingEdgeLength(17);
            panel.setScrollBarStyle(View.SCROLLBARS_OUTSIDE_INSET);
            check(panel.getScrollBarStyle()==View.SCROLLBARS_OUTSIDE_INSET &&
                panel.isVerticalFadingEdgeEnabled() && panel.getVerticalFadingEdgeLength()==17 &&
                !panel.isHorizontalFadingEdgeEnabled() && panel.getHorizontalFadingEdgeLength()==0,
                "捲軸樣式和邊緣長度");
            android.widget.TextView label=new android.widget.TextView(ctx);
            label.setText("Text");
            label.measure(View.MeasureSpec.makeMeasureSpec(100,View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(40,View.MeasureSpec.EXACTLY));
            check(label.getBaseline()>0 && label.getBaseline()<40 && panel.getBaseline()==-1,"文字與一般檢視基線");
        }
        check(java.util.Arrays.equals(new float[]{Float.NaN},new float[]{Float.intBitsToFloat(0x7fc12345)}) &&
              java.util.Arrays.equals(new double[]{Double.NaN},new double[]{Double.longBitsToDouble(0x7ff8000000000011L)}) &&
              !java.util.Arrays.equals(new float[]{0f},new float[]{-0f}) &&
              !java.util.Arrays.equals(new double[]{1,0d},new double[]{1,-0d}) &&
              !java.util.Arrays.equals(new double[]{1},new double[]{1,2}), "浮點陣列相等性");
        {
            Bitmap colors=Bitmap.createBitmap(16,4,Bitmap.Config.ARGB_8888);
            android.graphics.Canvas c=new android.graphics.Canvas(colors);
            android.graphics.Paint paint=new android.graphics.Paint();
            android.graphics.Shader.TileMode clamp=android.graphics.Shader.TileMode.CLAMP;
            android.graphics.LinearGradient linear=new android.graphics.LinearGradient(0,0,8,0,
                new int[]{0xffff0000,0xff00ff00,0xff0000ff},new float[]{0,.5f,1},clamp);
            android.graphics.Matrix offset=new android.graphics.Matrix();
            offset.setTranslate(4,0);
            linear.setLocalMatrix(offset);
            paint.setShader(linear);
            c.drawRect(0,0,16,4,paint);
            check(colors.getPixel(0,1)==0xffff0000 && (colors.getPixel(8,1)>>8&255)>200 &&
                colors.getPixel(15,1)==0xff0000ff,"線性漸層位置與局部矩陣");
            paint.setShader(new android.graphics.RadialGradient(2.5f,1.5f,4,0xffffffff,0xff000000,clamp));
            c.drawRect(0,0,16,4,paint);
            check((colors.getPixel(2,1)&255)>240 && colors.getPixel(14,2)==0xff000000,"放射漸層中心與邊緣");
            try{new android.graphics.LinearGradient(0,0,1,1,new int[]{0,1},new float[]{0},clamp);
                throw new AssertionError("不一致的漸層長度");}
            catch(IllegalArgumentException expected){}
            c.setBitmap(null);
            colors.recycle();
        }
        {
            java.io.StringWriter target=new java.io.StringWriter();
            java.io.Writer output=new java.io.BufferedWriter(target,3);
            check(output.append('甲').append(null).append(new StringBuilder("前後測"),1,3)==output,
                "串接附加同一寫入器");
            output.append("a𠮷b",1,3);
            try{output.append("ab",1,4);throw new AssertionError("範圍越界");}
            catch(IndexOutOfBoundsException expected){}
            output.close();
            check(target.toString().equals("甲null後測𠮷"),"附加文字與 UTF-16 範圍");
        }
        {
            android.media.AudioManager mixer=(android.media.AudioManager)ctx.getSystemService("audio");
            check(mixer.getParameters("sample_vendor_key;unused").isEmpty(),"純軟體混音器無廠商參數");
            android.media.AudioAttributes attrs=new android.media.AudioAttributes.Builder().setLegacyStreamType(3).build();
            check(attrs.getUsage()==1 && attrs.getContentType()==2,"舊式音樂串流屬性");
            android.media.AudioManager.OnAudioFocusChangeListener primary=new android.media.AudioManager.OnAudioFocusChangeListener(){
                public void onAudioFocusChange(int delta){
                    if(audioFocusEvents==0&&delta==-2 || audioFocusEvents==1&&delta==1) audioFocusEvents++;
                    else throw new AssertionError("音訊焦點切換順序");
                }
            };
            android.media.AudioFocusRequest r=new android.media.AudioFocusRequest.Builder(1)
                .setAudioAttributes(attrs).setWillPauseWhenDucked(true)
                .setOnAudioFocusChangeListener(primary,new android.os.Handler(android.os.Looper.getMainLooper())).build();
            android.media.AudioManager.OnAudioFocusChangeListener secondary=new android.media.AudioManager.OnAudioFocusChangeListener(){
                public void onAudioFocusChange(int delta){throw new AssertionError("主動放棄焦點不可收到遺失通知");}
            };
            check(r.getFocusGain()==1 && r.getAudioAttributes()==attrs && r.willPauseWhenDucked() &&
                mixer.requestAudioFocus(r)==1 && mixer.requestAudioFocus(secondary,3,2)==1 &&
                mixer.abandonAudioFocus(secondary)==1 && audioFocusEvents==0,"同一工作階段的暫時音訊焦點");
            try{new android.media.AudioFocusRequest.Builder(1).setAcceptsDelayedFocusGain(true).build();
                throw new AssertionError("延後焦點必須提供監聽器");}
            catch(IllegalStateException expected){}
        }
        {
            Bitmap dst=Bitmap.createBitmap(10,10,Bitmap.Config.ARGB_8888);
            android.graphics.Canvas c=new android.graphics.Canvas(dst);
            android.graphics.Matrix move=new android.graphics.Matrix(),scale=new android.graphics.Matrix();
            move.setTranslate(3,1);
            scale.setScale(2,3);
            android.graphics.Matrix product=new android.graphics.Matrix();
            check(product.setConcat(move,scale),"矩陣相乘");
            c.translate(1,2);
            int saved=c.save();
            c.setMatrix(product);
            product.reset();
            float[] p={1,1};
            c.getMatrix().mapPoints(p);
            check(p[0]==5 && p[1]==4,"畫布替換矩陣並保存副本");
            c.setMatrix(null);
            c.getMatrix(product);
            check(product.isIdentity(),"畫布清空矩陣");
            c.restoreToCount(saved);
            float[] origin={0,0};
            c.getMatrix().mapPoints(origin);
            check(origin[0]==1 && origin[1]==2,"畫布復原上一層矩陣");
            c.setBitmap(null);
            dst.recycle();
        }
        {
            String[] langs=java.util.Locale.getISOLanguages();
            String[] countries=java.util.Locale.getISOCountries();
            check(langs.length>180 && countries.length>240 &&
                java.util.Arrays.asList(langs).contains("zh") && java.util.Arrays.asList(countries).contains("TW"),
                "ISO 語言與地區清單");
            langs[0]=null;
            java.util.Locale local=new java.util.Locale("zh","TW");
            check(java.util.Locale.getISOLanguages()[0]!=null && local.getISO3Language().equals("zho") &&
                local.getISO3Country().equals("TWN") && new java.util.Locale("he").getISO3Language().equals("heb") &&
                new java.util.Locale("yue").getISO3Language().equals("yue"),"ISO 語系代碼與拷貝");
            try{new java.util.Locale("zz").getISO3Language();throw new AssertionError("未知語言");}
            catch(java.util.MissingResourceException expected){}
        }
        {
            Bitmap bitmap=Bitmap.createBitmap(8,6,Bitmap.Config.ARGB_8888);
            int capacity=bitmap.getAllocationByteCount();
            bitmap.setPremultiplied(false);
            check(!bitmap.isPremultiplied() && bitmap.hasAlpha(),"透明度預乘狀態");
            bitmap.setHasAlpha(false);
            bitmap.setPremultiplied(true);
            check(!bitmap.isPremultiplied() && !bitmap.hasAlpha(),"不透明點陣圖");
            bitmap.setHasAlpha(true);
            check(bitmap.isPremultiplied(),"恢復透明度與預乘狀態");
            bitmap.reconfigure(4,3,Bitmap.Config.RGB_565);
            bitmap.setHasAlpha(true);
            check(bitmap.getRowBytes()==8 && bitmap.getByteCount()==24 && capacity==192 &&
                bitmap.getAllocationByteCount()==capacity && !bitmap.hasAlpha(),"調整點陣圖時保留原始容量");
            bitmap.reconfigure(12,8,Bitmap.Config.RGB_565);
            bitmap.setPixel(11,7,0xffff0000);
            check(bitmap.getPixel(11,7)==0xffff0000,"改換格式後以新尺寸存取");
            try{bitmap.setHeight(9);throw new AssertionError("超出原始點陣圖容量");}
            catch(IllegalArgumentException expected){}
            bitmap.reconfigure(8,6,Bitmap.Config.ARGB_8888);
            check(bitmap.getWidth()==8 && bitmap.getHeight()==6 && bitmap.getByteCount()==capacity &&
                bitmap.hasAlpha() && bitmap.getConfig()==Bitmap.Config.ARGB_8888,"還原點陣圖格式");
            bitmap.recycle();
        }
        {
            java.math.BigInteger a=java.math.BigInteger.valueOf(-3), b=java.math.BigInteger.ONE;
            check(a.pow(3).intValue()==-27 && a.pow(0).equals(b) &&
                a.shiftRight(1).intValue()==-2 && a.shiftLeft(-2).intValue()==-1 &&
                a.shiftRight(-2).intValue()==-12 && a.testBit(400) && !a.testBit(1) &&
                b.shiftLeft(77).or(b).testBit(77) && !b.testBit(101),
                "有號大整數乘方與位元操作");
            try{a.pow(-1);throw new AssertionError("負指數");}
            catch(ArithmeticException expected){}
            try{b.testBit(-1);throw new AssertionError("負位元位置");}
            catch(ArithmeticException expected){}
        }
        {
            java.math.BigInteger p=java.math.BigInteger.valueOf(17),u=java.math.BigInteger.ONE;
            java.security.spec.ECFieldFp field=new java.security.spec.ECFieldFp(p);
            java.security.spec.EllipticCurve curve=new java.security.spec.EllipticCurve(field,u,u);
            java.security.spec.ECPoint point=new java.security.spec.ECPoint(java.math.BigInteger.ZERO,u);
            java.security.spec.ECParameterSpec group=new java.security.spec.ECParameterSpec(curve,point,p,1);
            java.security.spec.ECPublicKeySpec key=new java.security.spec.ECPublicKeySpec(point,group);
            check(group.getCurve().getField().getFieldSize()==5 && group.getOrder()==p &&
                key.getW().equals(new java.security.spec.ECPoint(java.math.BigInteger.ZERO,u)) &&
                key.getParams().getGenerator().getAffineY()==u && group.getCofactor()==1 &&
                curve.equals(new java.security.spec.EllipticCurve(new java.security.spec.ECFieldFp(p),u,u)),
                "公開曲線參數與座標值");
            try { new java.security.spec.EllipticCurve(field,p,u);throw new AssertionError("係數超出欄位"); }
            catch(IllegalArgumentException expected){}
            try { new java.security.spec.ECPublicKeySpec(java.security.spec.ECPoint.POINT_INFINITY,group);
                throw new AssertionError("不允許無窮遠點"); }
            catch(IllegalArgumentException expected){}
        }
        {
            java.util.TreeMap<Integer,Integer> map=new java.util.TreeMap<>();
            java.util.Set<Integer> keys=map.keySet();
            for(int i=0;i<=8;i+=2) map.put(i,i+10);
            java.util.NavigableMap<Integer,Integer> inner=map.subMap(2,false,8,true);
            map.put(3,13);
            check(inner.firstKey()==3 && inner.lastKey()==8 && inner.size()==4 && !inner.containsKey(2),
                "排序區間依更新後的父表取值");
            inner.put(5,15);
            check(map.get(5)==15 && inner.values().size()==5,"區間寫入同步到原表");
            try{inner.put(2,12);throw new AssertionError("不能越界寫入");}
            catch(IllegalArgumentException expected){}
            inner.subMap(3,6).clear();
            check(map.size()==4 && inner.size()==2 && !keys.contains(4) && keys.size()==4 && inner.firstKey()==6,
                "清空巢狀區間，保留兩端與鍵集合");
            map.tailMap(6).clear();
            map.headMap(2).clear();
            check(map.size()==1 && map.firstKey()==2 && inner.isEmpty(),"半開區間清除");
        }
        {
            java.text.SimpleDateFormat httpDate=new java.text.SimpleDateFormat("EEE, dd MMM yyyy HH:mm:ss zzz",java.util.Locale.US);
            httpDate.setTimeZone(java.util.TimeZone.getTimeZone("GMT"));
            String epoch="Thu, 01 Jan 1970 00:00:00 GMT";
            check(httpDate.parse(epoch).getTime()==0L && epoch.equals(httpDate.format(new java.util.Date(0L))),
                "時區和 HTTP 日期");
            try{httpDate.parse("not-a-date");throw new AssertionError("不應接受錯誤的日期");}
            catch(java.text.ParseException expected){}
        }
        try{
            missingNativeMethod();
            throw new AssertionError("未綁定的 JNI 方法不能成功");
        }catch(UnsatisfiedLinkError expected){}
        {
            android.media.AudioTrack p=new android.media.AudioTrack(3,48000,12,2,1024,1,123);
            check(p.getAudioSessionId()==123 && p.getBufferCapacityInFrames()==256,"串流音軌建構");
            android.media.AudioAttributes attrs=new android.media.AudioAttributes.Builder().setUsage(1)
                .setContentType(2).setAllowedCapturePolicy(3).setHapticChannelsMuted(true).build();
            check(attrs.getAllowedCapturePolicy()==3 && attrs.areHapticChannelsMuted(),"媒體擷取與觸覺設定");
            try{new android.media.AudioAttributes.Builder().setAllowedCapturePolicy(4);
                throw new AssertionError("無效擷取政策");}
            catch(IllegalArgumentException expected){}
            android.media.PlaybackParams settings=p.getPlaybackParams();
            check(settings.getSpeed()==1f && settings.getPitch()==1f && !p.isOffloadedPlayback(),"音軌播放預設值");
            p.setPlaybackParams(settings.setPitch(2f).setSpeed(2f));
            settings.setPitch(1f).setSpeed(1f);
            check(p.getPlaybackParams().getSpeed()==2f,"音軌參數快照");
            p.setPlaybackParams(settings);
            android.media.AudioTimestamp ts=new android.media.AudioTimestamp();
            check(!p.getTimestamp(ts),"尚未播放不可提供時間戳");
            p.play();
            check(p.write(new byte[1024],0,1024)==1024,"先播放再送入資料");
            android.os.SystemClock.sleep(2L);
            check(p.getTimestamp(ts) && ts.framePosition>0 && ts.framePosition<=256 && ts.nanoTime>0,"播放時間戳");
            p.stop();
            p.release();
        }
        check(Math.copySign(3.5,-0.0)==-3.5 && Math.copySign(-2.25f,1f)==2.25f &&
            Math.getExponent(0.0)==-1023 && Math.scalb(1.5f,-2)==0.375f &&
            Math.ulp(0f)==Float.MIN_VALUE && Math.ulp(1f)==0.00000011920928955078125f,
            "浮點數符號、指數和精度");
        {
            android.media.AudioTrack track=new android.media.AudioTrack.Builder()
                .setAudioFormat(new android.media.AudioFormat.Builder()
                    .setEncoding(2).setSampleRate(48000).setChannelMask(12).build())
                .setTransferMode(1).setBufferSizeInBytes(16).build();
            check(track.getState()==1 && track.getAudioSessionId()>0 &&
                android.media.AudioTrack.getMinBufferSize(48000,12,2)>0,"串流音軌設定");
            java.nio.ByteBuffer samples=java.nio.ByteBuffer.allocateDirect(24);
            samples.put(new byte[24]);
            samples.flip();
            check(track.write(samples,12,1)==12 && track.write(samples,12,1)==4 &&
                samples.position()==16 && track.write(samples,8,1)==0,"串流容量和分段寫入");
            track.play();
            check(track.getPlayState()==3,"串流播放狀態");
            track.pause();
            track.flush();
            check(track.getPlaybackHeadPosition()==0 && track.write(samples,8,1)==8,"清空及續寫");
            track.stop();
            track.release();
        }
        check(android.os.Debug.getNativeHeapSize()==android.os.Debug.getNativeHeapAllocatedSize()+
            android.os.Debug.getNativeHeapFreeSize() && android.os.Debug.threadCpuTimeNanos()>=0,
            "原生配置統計和執行緒 CPU 時間");
        check(Float.valueOf("-0.0").toString().equals("-0.0") &&
              Float.valueOf(10000000f).toString().equals("1.0E7") &&
              Float.valueOf(Float.NaN).toString().equals("NaN") &&
              Double.valueOf("-Infinity").toString().equals(Double.toString(Double.NEGATIVE_INFINITY)) &&
              Double.valueOf(0.0001).toString().equals("1.0E-4"),"浮點物件及靜態文字格式");
        {
            java.util.regex.Pattern delimiter=java.util.regex.Pattern.compile("x",java.util.regex.Pattern.CASE_INSENSITIVE);
            StringBuilder source=new StringBuilder("AxbX");
            check(Arrays.equals(delimiter.split(source),new String[]{"A","b"}) &&
                Arrays.equals(delimiter.split(source,-1),new String[]{"A","b",""}) &&
                Arrays.equals(delimiter.split(source,2),new String[]{"A","bX"}) &&
                Arrays.equals(java.util.regex.Pattern.compile(".",java.util.regex.Pattern.LITERAL).split("A.B"),new String[]{"A","B"}),
                "使用預編譯樣式分割、尾端空字串及旗標");
        }
        {
            Bitmap old=Bitmap.createBitmap(8,9,Bitmap.Config.ARGB_8888);
            Canvas held=new Canvas(old);
            old.recycle();
            old.recycle();
            check(old.isRecycled() && old.getWidth()==8 && old.getHeight()==9 && old.getByteCount()==0,"點陣圖回收一次並保留尺寸");
            try {old.getPixel(0,0); throw new AssertionError("不應讀取已回收的像素");}
            catch(IllegalStateException expected){}
            Bitmap fresh=Bitmap.createBitmap(4,4,Bitmap.Config.ARGB_8888);
            held.setBitmap(fresh);
            held.drawColor(0xff440022);
            check(fresh.getPixel(1,2)==0xff440022,"重新指定畫布目的地");
        }
        if(CodecFixture.ENABLED){
            codecCheck(ctx,"video/avc",true,"frame.avc");
            codecCheck(ctx,"audio/mp4a-latm",false,"tone.aac");
            final byte[] packet=new byte[4096];
            java.io.InputStream input=ctx.getAssets().open("tone.aac");
            final int count=input.read(packet);
            input.close();
            android.media.MediaCodec decoder=android.media.MediaCodec.createDecoderByType("audio/mp4a-latm");
            decoder.setCallback(new android.media.MediaCodec.Callback(){
                int step;
                public void onError(android.media.MediaCodec c,android.media.MediaCodec.CodecException e){
                    throw new AssertionError(e);
                }
                public void onInputBufferAvailable(android.media.MediaCodec c,int slot){
                    check(step++==0 && count>0,"非同步清空後僅可交付一次輸入");
                    c.getInputBuffer(slot).put(packet,0,count);
                    c.queueInputBuffer(slot,0,count,87654L,4);
                }
                public void onOutputFormatChanged(android.media.MediaCodec c,android.media.MediaFormat f){
                    check(step++==1 && f.getInteger("sample-rate")==48000,"非同步格式及取樣率");
                }
                public void onOutputBufferAvailable(android.media.MediaCodec c,int slot,android.media.MediaCodec.BufferInfo info){
                    if(info.flags==4){
                        check(step==3 && info.size==0,"非同步結束");
                        c.releaseOutputBuffer(slot,false);
                        c.stop();
                        c.release();
                        return;
                    }
                    check(step++==2 && info.presentationTimeUs==87654L && info.size>0 &&
                        c.getOutputBuffer(slot).remaining()==info.size,"非同步 PCM 和時間戳");
                    c.releaseOutputBuffer(slot,false);
                }
            },new Handler(ctx.getMainLooper()));
            decoder.configure(android.media.MediaFormat.createAudioFormat("audio/mp4a-latm",48000,1),null,null,0);
            decoder.start();
            decoder.flush();
            decoder.start();
            try{decoder.dequeueInputBuffer(0);throw new AssertionError("非同步模式不能同步取得緩衝區");}
            catch(IllegalStateException expected){}
        }
        {
            Bitmap src=Bitmap.createBitmap(2,1,Bitmap.Config.ARGB_8888);
            src.setPixel(0,0,0x80ff0000);
            src.setPixel(1,0,0xff0080ff);
            Bitmap dest=Bitmap.createBitmap(2,1,Bitmap.Config.ARGB_8888);
            Paint filter=new Paint();
            filter.setColorFilter(new android.graphics.LightingColorFilter(0x00ff8000,0x000000ff));
            new Canvas(dest).drawBitmap(src,0,0,filter);
            check(dest.getPixel(0,0)==0x80ff00ff && dest.getPixel(1,0)==0xff0040ff,"混色乘加與透明度");
        }
        {
            android.graphics.drawable.AnimatedVectorDrawable motion=(android.graphics.drawable.AnimatedVectorDrawable)ctx.getDrawable(R.drawable.motion);
            android.graphics.Bitmap motionBitmap=android.graphics.Bitmap.createBitmap(8,8,android.graphics.Bitmap.Config.ARGB_8888);
            motion.setBounds(0,0,8,8);
            motion.draw(new android.graphics.Canvas(motionBitmap));
            check(!motion.isRunning() && motion.getIntrinsicWidth()==8 && motionBitmap.getPixel(1,4)==0xff229955 &&
                  motionBitmap.getPixel(6,4)==0,"向量動畫起始圖形");
            ((android.graphics.drawable.Animatable)motion).start();
            check(motion.isRunning(),"開始向量動畫");
            motion.stop();
            motionBitmap.eraseColor(0);
            motion.draw(new android.graphics.Canvas(motionBitmap));
            check(!motion.isRunning() && motionBitmap.getPixel(1,4)==0 && motionBitmap.getPixel(6,4)==0xff229955,"向量動畫結束圖形");
            motion.reset();
            motionBitmap.eraseColor(0);
            android.graphics.drawable.Drawable fade=ctx.getDrawable(R.drawable.fade);
            fade.setBounds(0,0,8,8);
            fade.draw(new android.graphics.Canvas(motionBitmap));
            int topOpacity=motionBitmap.getPixel(2,0)>>>24;
            int middleOpacity=motionBitmap.getPixel(2,4)>>>24;
            int endOpacity=motionBitmap.getPixel(2,7)>>>24;
            check(topOpacity>230 && middleOpacity>140 && middleOpacity<180 && endOpacity<50,"三色垂直漸層與中心位置");
            motionBitmap.eraseColor(0);
            android.graphics.drawable.Drawable xmlLayers=ctx.getDrawable(R.drawable.layer_smoke);
            xmlLayers.setBounds(0,0,8,8);
            xmlLayers.draw(new android.graphics.Canvas(motionBitmap));
            check(motionBitmap.getPixel(6,1)==0xffff0000 && motionBitmap.getPixel(1,6)==0,"XML 圖層繪製到指定畫布");
            android.graphics.drawable.Drawable mark=ctx.getDrawable(R.drawable.icon);
            check(mark.getIntrinsicWidth()==8 && mark.getIntrinsicHeight()==8,"向量圖固有尺寸");
            android.graphics.Bitmap pixels=android.graphics.Bitmap.createBitmap(12,12,android.graphics.Bitmap.Config.ARGB_8888);
            mark.setBounds(2,2,10,10);
            mark.draw(new android.graphics.Canvas(pixels));
            check(pixels.getPixel(8,3)==0xffff0000 && pixels.getPixel(3,8)==0 && pixels.getPixel(10,3)==0,"向量圖轉點陣圖與位移");
            android.graphics.Bitmap mask=pixels.extractAlpha();
            android.graphics.Paint brush=new android.graphics.Paint();
            brush.setColor(0xff00ff00);
            android.graphics.BlurMaskFilter blur=new android.graphics.BlurMaskFilter(2f,android.graphics.BlurMaskFilter.Blur.NORMAL);
            brush.setMaskFilter(blur);
            check(mask.getConfig()==android.graphics.Bitmap.Config.ALPHA_8 && brush.getMaskFilter()==blur,"透明度遮罩");
            android.graphics.Bitmap target=android.graphics.Bitmap.createBitmap(12,12,android.graphics.Bitmap.Config.ARGB_8888);
            new android.graphics.Canvas(target).drawBitmap(mask,0,0,brush);
            check((target.getPixel(10,3)>>>24)>0 && (target.getPixel(8,3)&0xffffff)==0x00ff00,"遮罩擴散和著色");
        }
        {
            IllegalArgumentException warned=new IllegalArgumentException("重複診斷");
            for(int i=0;i<130;i++)warned.printStackTrace();
            check(warned.getMessage().equals("重複診斷"),"診斷紀錄額度不應改變應用程式流程");
        }
        {
            android.graphics.drawable.ColorDrawable base=new android.graphics.drawable.ColorDrawable(0xffcc2200);
            android.graphics.drawable.ColorDrawable tile=new android.graphics.drawable.ColorDrawable(0xff2288bb);
            android.graphics.drawable.LayerDrawable stack=new android.graphics.drawable.LayerDrawable(
                new android.graphics.drawable.Drawable[]{base,base});
            stack.setId(1,android.R.id.progress);
            check(stack.setDrawableByLayerId(android.R.id.progress,tile) && base.getCallback()==stack &&
                tile.getCallback()==stack && stack.getNumberOfLayers()==2 && stack.getDrawable(1)==tile,"更換圖層與共用回呼");
            stack.setLayerInset(1,1,2,3,4);
            stack.setLayerSize(1,6,5);
            stack.setLayerGravity(1,android.view.Gravity.RIGHT|android.view.Gravity.BOTTOM);
            stack.setBounds(0,0,16,16);
            android.graphics.Bitmap bitmap=android.graphics.Bitmap.createBitmap(16,16,android.graphics.Bitmap.Config.ARGB_8888);
            stack.draw(new android.graphics.Canvas(bitmap));
            check(stack.getLayerInsetLeft(1)==1 && stack.getLayerHeight(1)==5 &&
                bitmap.getPixel(7,7)==0xff2288bb && bitmap.getPixel(12,11)==0xff2288bb &&
                bitmap.getPixel(13,11)==0xffcc2200 && bitmap.getPixel(6,6)==0xffcc2200,"多層圖形的大小、位置與順序");
        }
        {
            android.view.View panel=new android.view.View(ctx);
            android.graphics.Rect edge=new android.graphics.Rect(0,2,10,22);
            final android.graphics.Rect[] regions={edge};
            panel.setSystemGestureExclusionRects(new java.util.AbstractList<android.graphics.Rect>(){
                public int size(){return 1;}
                public android.graphics.Rect get(int i){return regions[i];}
            });
            regions[0]=null;
            check(panel.getSystemGestureExclusionRects().size()==1 &&
                panel.getSystemGestureExclusionRects().get(0)==edge,"自訂手勢清單與區域快照");
            panel.setSystemGestureExclusionRects(java.util.Collections.emptyList());
            check(panel.getSystemGestureExclusionRects().isEmpty(),"清空手勢排除區域");
        }
        {
            android.widget.ImageView icon=new android.widget.ImageView(ctx);
            icon.layout(0,0,16,16);
            android.graphics.Bitmap image=android.graphics.Bitmap.createBitmap(16,16,android.graphics.Bitmap.Config.ARGB_8888);
            android.graphics.Canvas canvas=new android.graphics.Canvas(image);
            canvas.drawColor(0xff00cc00);
            android.view.View panel=new android.view.View(ctx);
            panel.layout(0,0,16,16);
            java.text.BreakIterator edges=java.text.BreakIterator.getCharacterInstance();
            edges.setText("中A\u0301\ud83d\ude00文");
            check(edges.first()==0 && edges.next()==1 && edges.next()==3
                && !edges.isBoundary(4) && edges.current()==5 && edges.previous()==3
                && edges.following(4)==5 && edges.preceding(2)==1 && edges.last()==6
                && edges.next()==java.text.BreakIterator.DONE && edges.previous()==5,
                "UTF-16 組合字和代理對邊界");
            edges.setText("");
            check(edges.current()==0 && edges.next()==java.text.BreakIterator.DONE,"空字串分段");
            java.text.BreakIterator words=java.text.BreakIterator.getWordInstance(java.util.Locale.US);
            words.setText("ab cd");
            check(words.following(0)==2 && words.next()==3 && words.last()==5,"英文單字邊界");
            panel.setBackgroundResource(R.drawable.clear_shape);
            android.graphics.drawable.GradientDrawable shape=(android.graphics.drawable.GradientDrawable)panel.getBackground();
            check(shape!=null && shape==panel.getBackground(),"保留 XML 背景實例");
            shape.setColor(0xff123456);
            panel.draw(canvas);
            check(image.getPixel(7,7)==0xff123456,"背景動態填色");
            panel.setBackgroundResource(0);
            check(panel.getBackground()==null,"移除背景");
            canvas.drawColor(0xff00cc00);
            icon.setImageResource(R.drawable.clear_shape);
            icon.draw(canvas);
            check(image.getPixel(7,7)==0xff00cc00,"無填色的形狀保持透明");
            icon.setImageResource(R.drawable.solid_shape);
            icon.draw(canvas);
            check(image.getPixel(7,7)==0xffff0000 && image.getPixel(0,0)==0xff00cc00 && image.getPixel(15,0)==0xffff0000,"XML 形狀的單一圓角");
        }
        {
            android.widget.ImageView poster=new android.widget.ImageView(ctx){
                protected void onDraw(android.graphics.Canvas c){
                    int start=c.save();
                    c.translate(2,1);
                    c.clipRect(0,0,3,2);
                    super.onDraw(c);
                    c.restoreToCount(start);
                }
            };
            poster.layout(0,0,6,5);
            poster.setImageDrawable(new android.graphics.drawable.ColorDrawable(0x80ff0000));
            android.graphics.Bitmap pixels=android.graphics.Bitmap.createBitmap(9,7,android.graphics.Bitmap.Config.ARGB_8888);
            poster.draw(new android.graphics.Canvas(pixels));
            check(pixels.getPixel(2,1)==0x80ff0000 && pixels.getPixel(4,2)==0x80ff0000 &&
                pixels.getPixel(5,2)==0 && pixels.getPixel(1,1)==0,"自訂圖片元件呼叫父類別繪製、位移與裁切");
        }
        {
            check(java.util.regex.Pattern.matches("\\p{InCombiningDiacriticalMarks}+", "\u0300\u036f") &&
                !java.util.regex.Pattern.matches("\\p{InCombiningDiacriticalMarks}", "\u0370") &&
                java.util.regex.Pattern.matches("[\\p{InBasic_Latin}\\p{InEmoticons}]+", "Y😀") &&
                java.util.regex.Pattern.matches("\\P{InBasicLatin}", "字"), "Unicode 區塊邊界、聯集與補集");
            android.graphics.Bitmap srcImage=android.graphics.Bitmap.createBitmap(2,1,android.graphics.Bitmap.Config.ARGB_8888);
            srcImage.setPixel(0,0,0xffff0000);
            srcImage.setPixel(1,0,0xff0000ff);
            srcImage.setDensity(240);
            android.graphics.Bitmap large=android.graphics.Bitmap.createScaledBitmap(srcImage,4,2,false);
            check(large.getWidth()==4 && large.getHeight()==2 && large.getDensity()==240 && large.getPixel(0,0)==0xffff0000 && large.getPixel(3,1)==0xff0000ff,"點陣圖縮放與密度");
            int blend=android.graphics.Bitmap.createScaledBitmap(srcImage,1,1,true).getPixel(0,0);
            check((blend&255)>110 && ((blend>>16)&255)>110,"雙線性縮放");
        }
        {
            android.widget.FrameLayout rootView=new android.widget.FrameLayout(ctx);
            android.widget.FrameLayout middle=new android.widget.FrameLayout(ctx);
            android.view.View leaf=new android.view.View(ctx);
            rootView.addView(middle);
            middle.addView(leaf);
            middle.layout(10,20,170,210);
            leaf.layout(8,7,30,90);
            middle.scrollTo(5,6);
            leaf.scrollTo(1,2);
            android.graphics.Rect box=new android.graphics.Rect(1,2,5,6);
            rootView.offsetDescendantRectToMyCoords(leaf,box);
            check(box.left==13 && box.top==21 && box.bottom==25,"子樹座標累計捲動");
            rootView.offsetRectIntoDescendantCoords(leaf,box);
            check(box.left==1 && box.top==2 && box.bottom==6,"子樹座標反向轉換");
            try {middle.offsetDescendantRectToMyCoords(rootView,box);throw new AssertionError("不可接受祖先");}
            catch(IllegalArgumentException expected){}
        }
        {
            android.widget.ProgressBar bar=new android.widget.ProgressBar(ctx,null,android.R.attr.progressBarStyleHorizontal);
            android.graphics.drawable.ColorDrawable busy=new android.graphics.drawable.ColorDrawable(0xff003344);
            android.graphics.drawable.ColorDrawable track=new android.graphics.drawable.ColorDrawable(0xff110099);
            bar.setProgressDrawable(track);
            bar.setIndeterminateDrawable(busy);
            bar.setMin(10);
            bar.setMax(50);
            bar.setProgress(30);
            bar.setSecondaryProgress(80);
            check(track.getCallback()==bar && busy.getCallback()==bar && bar.getProgress()==30 && track.getLevel()==5000 && bar.getSecondaryProgress()==50, "進度等級、回呼與上下限");
            bar.setIndeterminate(true);
            bar.setProgress(41);
            check(bar.isIndeterminate() && bar.getProgress()==0 && bar.getIndeterminateDrawable()==busy,"等待狀態");
            bar.setIndeterminate(false);
            bar.setIndeterminateDrawable(null);
            check(bar.getProgressDrawable()==track && bar.getProgress()==30 && busy.getCallback()==null,"恢復進度並解除舊回呼");
            android.widget.SeekBar seek=new android.widget.SeekBar(ctx);
            final int[] reported={0};
            seek.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener(){
                public void onProgressChanged(android.widget.SeekBar view,int value,boolean input){reported[0]=input?-1:value;}
                public void onStartTrackingTouch(android.widget.SeekBar view){}
                public void onStopTrackingTouch(android.widget.SeekBar view){}
            });
            seek.setProgress(39);
            check(reported[0]==39,"播放進度回呼");
        }
        {
            android.content.res.Resources strings = ctx.getResources();
            int seconds=R.plurals.seconds;
            String language=java.util.Locale.getDefault().getLanguage();
            boolean singleCategory=java.util.Arrays.asList("zh","ja","ko","vi","th","id","ms").contains(language);
            check((singleCategory ? "1 seconds" : "1 second").equals(strings.getQuantityString(seconds,1,1)) &&
                "4 seconds".equals(strings.getQuantityString(seconds,4,4)) &&
                "%1$d seconds".equals(strings.getQuantityText(seconds,0)) &&
                "items".equals(strings.getQuantityString(R.plurals.fallback_count,1)), "數量字串選擇、參照、格式與預設值");
            try {strings.getQuantityText(R.string.one_second,1);throw new AssertionError("文字不可作為數量資源");}
            catch (android.content.res.Resources.NotFoundException expected) {}
        }
        {
            java.util.TreeSet<Integer> dataSet=new java.util.TreeSet<Integer>();
            dataSet.add(2);dataSet.add(6);dataSet.add(10);
            java.util.SortedSet<Integer> range=dataSet.subSet(2,10);
            dataSet.add(8);
            check(range.size()==3 && range.first()==2 && range.last()==8 && range.add(4) && dataSet.contains(4),"有序集合共用範圍");
            java.util.NavigableSet<Integer> openSet=dataSet.subSet(2,false,8,true);
            check(openSet.ceiling(0)==4 && openSet.floor(10)==8 && openSet.lower(4)==null &&
                openSet.higher(6)==8 && openSet.tailSet(8,false).isEmpty() && dataSet.subSet(6,false,6,false).isEmpty(),"端點與鄰近鍵");
            java.util.Iterator<Integer> cursor=range.tailSet(4).iterator();
            check(cursor.next()==4,"有序集合檢視的首項");
            cursor.remove();
            check(!dataSet.contains(4) && openSet.size()==2 && cursor.next()==6,"迭代器移除回寫");
            try {range.add(10);throw new AssertionError("範圍上限不含端點");}
            catch(IllegalArgumentException expected){}
            try {openSet.tailSet(2,true);throw new AssertionError("巢狀檢視越界");}
            catch(IllegalArgumentException expected){}
            range.headSet(8).clear();
            check(dataSet.size()==2 && dataSet.first()==8 && dataSet.last()==10,"子集清空");
        }
        {
            android.util.SparseBooleanArray left = new android.util.SparseBooleanArray();
            android.util.SparseBooleanArray right = new android.util.SparseBooleanArray();
            left.put(8,true);left.put(-2,false);
            right.put(-2,false);right.put(8,true);
            check(left.equals(right) && right.equals(left) && left.hashCode()==1869 && right.hashCode()==1869,
                "稀疏布林鍵序與雜湊");
            android.util.SparseBooleanArray copy = right.clone();
            copy.put(-2,true);
            check(!copy.equals(right) && !right.equals(null) && !left.equals("other"), "稀疏布林比較與複製");
        }
        {
            android.content.ClipboardManager localClips = (android.content.ClipboardManager)ctx.getSystemService(Context.CLIPBOARD_SERVICE);
            check(!localClips.hasPrimaryClip(),"初始剪貼簿應為空");
            Intent empty = new Intent();
            android.content.ClipData link = android.content.ClipData.newIntent("本機",empty);
            link.addItem(new android.content.ClipData.Item("文字"));
            check(link.getItemCount()==2 && link.getItemAt(0).getIntent()==empty &&
                "文字".equals(link.getItemAt(1).getText()) && link.getDescription().hasMimeType("text/*") &&
                "text/vnd.android.intent".equals(link.getDescription().getMimeType(0)), "剪貼項目及型別");
            android.content.ClipData html = android.content.ClipData.newHtmlText("測試","原文","<b>原文</b>");
            localClips.setPrimaryClip(html);
            check(localClips.hasPrimaryClip() && "<b>原文</b>".equals(localClips.getPrimaryClip().getItemAt(0).getHtmlText()) &&
                "測試".equals(localClips.getPrimaryClipDescription().getLabel()) &&
                localClips.getPrimaryClipDescription().hasMimeType("text/plain"), "剪貼資料的純文字及 HTML");
            localClips.clearPrimaryClip();
            check(localClips.getPrimaryClip()==null,"清空工作階段剪貼簿");
        }
        {
            Bitmap art = Bitmap.createBitmap(2,1,Bitmap.Config.ARGB_8888);
            String titleKey = android.media.MediaMetadata.METADATA_KEY_TITLE;
            String lengthKey = android.media.MediaMetadata.METADATA_KEY_DURATION;
            String coverKey = android.media.MediaMetadata.METADATA_KEY_ART;
            android.media.MediaMetadata.Builder input = new android.media.MediaMetadata.Builder()
                .putText(titleKey,"第一段").putLong(lengthKey,0x432123456L).putBitmap(coverKey,art);
            android.media.MediaMetadata snapshot=input.build();
            input.putString(titleKey,"第二段");
            check(snapshot.containsKey(titleKey) && "第一段".equals(snapshot.getString(titleKey)) &&
                snapshot.getLong(lengthKey)==0x432123456L && snapshot.size()==3 && snapshot.getBitmap(coverKey)==art &&
                snapshot.getBitmap(titleKey)==null && snapshot.getLong("absent")==0, "媒體資料快照");
            try { input.putLong(titleKey,3); throw new AssertionError("未拒絕錯誤的媒體資料型別"); }
            catch (IllegalArgumentException expected) {}
        }
        {
            android.os.Bundle detail = new android.os.Bundle();
            detail.putString("mode","abc");
            android.media.session.PlaybackState.Builder stateBuilder=new android.media.session.PlaybackState.Builder()
                .setState(3,0x1234567812L,1.25f,510L).setBufferedPosition(0x1234567814L)
                .setExtras(detail).setActions(0xabcdef1234L).setActiveQueueItemId(45)
                .addCustomAction("jump","Jump",2);
            android.media.session.PlaybackState state=stateBuilder.build();
            stateBuilder.setState(2,3L,0).addCustomAction("new","New",1);
            detail.putString("mode","changed");
            check(state.getState()==3 && state.getPosition()==0x1234567812L && state.getBufferedPosition()==0x1234567814L &&
                state.getActiveQueueItemId()==45 && state.getActions()==0xabcdef1234L && state.getPlaybackSpeed()==1.25f &&
                state.getLastPositionUpdateTime()==510L && "abc".equals(state.getExtras().getString("mode")),"播放狀態快照");
            check(state.getCustomActions().size()==1 && "jump".equals(state.getCustomActions().get(0).getAction()) &&
                state.getCustomActions().get(0).getIcon()==2,"自訂播放操作");
        }
        {
            final android.os.Binder binderKey = new android.os.Binder();
            android.os.IInterface a = new android.os.IInterface(){
                public android.os.IBinder asBinder(){return binderKey;}
            };
            android.os.IInterface b = new android.os.IInterface(){
                public android.os.IBinder asBinder(){return binderKey;}
            };
            android.os.RemoteCallbackList<android.os.IInterface> callbacks = new android.os.RemoteCallbackList<>();
            check(callbacks.register(a) && callbacks.register(b,"tag") && callbacks.getRegisteredCallbackCount()==1,
                "同一 Binder 保留最後登記");
            check(callbacks.beginBroadcast()==1 && callbacks.unregister(a) &&
                callbacks.getBroadcastItem(0)==b && "tag".equals(callbacks.getBroadcastCookie(0)) &&
                callbacks.getRegisteredCallbackCount()==0, "變更回呼不影響廣播快照");
            callbacks.finishBroadcast();
            try {callbacks.finishBroadcast();throw new AssertionError("重複結束廣播");}
            catch (IllegalStateException expected) {}
            callbacks.kill();
            check(!callbacks.register(a) && !callbacks.unregister(b) && callbacks.beginBroadcast()==0,"停用回呼");
            callbacks.finishBroadcast();
        }
        {
            android.widget.FrameLayout group=new android.widget.FrameLayout(ctx);
            android.widget.LinearLayout nested = new android.widget.LinearLayout(ctx);
            View targetView = new View(ctx);
            targetView.setId(0x3501);
            nested.addView(targetView);
            group.addView(nested);
            check(group.requireViewById(0x3501)==targetView && nested.requireViewById(0x3501)==targetView,
                "必要的巢狀檢視");
            try { group.requireViewById(0x3502); throw new AssertionError("必要檢視缺失未拒絕"); }
            catch (IllegalArgumentException expected) {}
            check(group.findViewById(View.NO_ID)==null,"缺少檢視 ID");
        }
        {
            android.text.SpannableString label=new android.text.SpannableString("A中B");
            label.setSpan(new android.text.style.ForegroundColorSpan(0xffff0000),0,1,33);
            android.text.style.ForegroundColorSpan greenInk=new android.text.style.ForegroundColorSpan(0xff00ff00);
            label.setSpan(greenInk,1,2,33);
            CharSequence joined=android.text.TextUtils.concat("😀",label,null,"好");
            check(joined instanceof android.text.Spanned && joined.toString().equals("😀A中Bnull好") &&
                ((android.text.Spanned)joined).getSpanStart(greenInk)==3 &&
                ((android.text.Spanned)joined).getSpanEnd(greenInk)==4 &&
                android.text.TextUtils.concat(label)==label &&
                android.text.TextUtils.concat().length()==0,"合併文字樣式與 UTF-16 範圍");
            android.text.TextPaint brush=new android.text.TextPaint();
            brush.setColor(0xff0000ff);
            brush.setTextSize(18f);
            android.text.StaticLayout layout=android.text.StaticLayout.Builder.obtain(label,0,3,brush,100).build();
            Bitmap pixels=Bitmap.createBitmap(100,layout.getHeight(),Bitmap.Config.ARGB_8888);
            layout.draw(new Canvas(pixels));
            int red=-1,green=-1,blue=-1;
            for(int x=0;x<80;x++) for(int y=0;y<pixels.getHeight();y++){
                int c=pixels.getPixel(x,y);
                if((c>>>24)<100) continue;
                if((c&0xffffff)==0xff0000) red=x;
                if((c&0xffffff)==0x00ff00) green=x;
                if((c&0xffffff)==0x0000ff) blue=x;
            }
            check(red>=0 && green>red && blue>green && brush.getColor()==0xff0000ff,"混合文字顏色、字素順序與原畫筆還原");
        }
        {
            Bitmap square=Bitmap.createBitmap(8,6,Bitmap.Config.ARGB_8888);
            square.eraseColor(0xffea3122);
            android.text.style.ImageSpan tile=new android.text.style.ImageSpan(ctx,square);
            android.text.SpannableString textBlock=new android.text.SpannableString("XY");
            textBlock.setSpan(tile,0,2,33);
            android.text.TextPaint brush=new android.text.TextPaint();
            android.text.StaticLayout layout=android.text.StaticLayout.Builder.obtain(textBlock,0,2,brush,8)
                .setIncludePad(false).build();
            check(layout.getLineCount()==1 && layout.getLineWidth(0)==8f && layout.getLineEnd(0)==2,"內嵌圖片佔位與碼元範圍");
            Bitmap pixels=Bitmap.createBitmap(10,layout.getHeight()+1,Bitmap.Config.ARGB_8888);
            layout.draw(new Canvas(pixels));
            check(pixels.getPixel(7,layout.getHeight()-1)==0xffea3122 && pixels.getPixel(8,layout.getHeight()-1)==0,"文字行中的內嵌圖形");
        }
        {
            Bitmap tile = Bitmap.createBitmap(5,3,Bitmap.Config.ARGB_8888);
            tile.eraseColor(0xff2d9854);
            android.text.style.ImageSpan embedded = new android.text.style.ImageSpan(ctx,tile);
            Paint.FontMetricsInt metrics = new Paint.FontMetricsInt();
            Paint pen = new Paint();
            check(embedded.getSize(pen,"X",0,1,metrics)==5 && metrics.ascent==-3 &&
                metrics.top==-3 && metrics.descent==0 && metrics.bottom==0,"內嵌圖片度量");
            android.text.style.ImageSpan tagged = new android.text.style.ImageSpan(embedded.getDrawable(),"icon",0);
            check(tagged.getDrawable()==embedded.getDrawable() && "icon".equals(tagged.getSource()) &&
                tagged.getVerticalAlignment()==0,"內嵌圖片來源");
            Bitmap output = Bitmap.createBitmap(12,12,Bitmap.Config.ARGB_8888);
            Canvas line = new Canvas(output);
            int saved = line.getSaveCount();
            tagged.draw(line,"X",0,1,2,0,6,8,pen);
            check(line.getSaveCount()==saved && output.getPixel(2,5)==0xff2d9854 &&
                output.getPixel(6,7)==0xff2d9854 && output.getPixel(2,4)==0 && output.getPixel(7,5)==0,
                "內嵌圖片定位與畫布恢復");
        }
        java.util.Map<String,String> livePairs=new java.util.LinkedHashMap<>(3,0.75f,true);
        livePairs.put("alpha","1");
        livePairs.put("beta","2");
        java.util.Map.Entry<String,String> liveEntry=livePairs.entrySet().iterator().next();
        check("1".equals(liveEntry.setValue("3")) && "alpha".equals(livePairs.keySet().iterator().next())
              && "3".equals(livePairs.get("alpha")),"項目回寫及存取順序");
        livePairs.put("alpha","4");
        check("4".equals(liveEntry.getValue()),"讀取項目目前值");
        try {
            java.util.Collections.unmodifiableMap(livePairs).entrySet().iterator().next().setValue("X");
            throw new AssertionError("唯讀對照表不應透過項目修改");
        } catch (UnsupportedOperationException expected) {}
        java.util.Map.Entry<String,String> ownPair=new java.util.AbstractMap.SimpleEntry<>("a","b");
        check("b".equals(ownPair.setValue(null)) && ownPair.getValue()==null,"獨立可寫項目");
        try {
            new java.util.AbstractMap.SimpleImmutableEntry<>("a","b").setValue(null);
            throw new AssertionError("不可修改的項目");
        } catch (UnsupportedOperationException expected) {}
        android.graphics.Paint layerProbe=new android.graphics.Paint();
        layerProbe.setShadowLayer(2f,1f,1f,0xff123456);
        layerProbe.setShadowLayer(Float.NaN,Float.NaN,Float.NaN,0xff000000);
        check(layerProbe.getShadowLayerRadius()==0,"無效的陰影半徑不可進入繪圖器");
        android.text.TextPaint widthPaint=new android.text.TextPaint();
        widthPaint.setTextSize(24);
        String grouped="é🙂";
        String longText=grouped+"WW中文WW";
        float widthLimit=widthPaint.measureText(grouped+"…")+0.1f;
        CharSequence shortText=android.text.TextUtils.ellipsize(longText,widthPaint,widthLimit,android.text.TextUtils.TruncateAt.END);
        check((grouped+"…").equals(shortText.toString()),"字素和表情符號結尾省略");
        check(android.text.TextUtils.ellipsize(longText,widthPaint,0,android.text.TextUtils.TruncateAt.START).length()==0 &&
                android.text.TextUtils.ellipsize(longText,widthPaint,2000,android.text.TextUtils.TruncateAt.END)==longText,"不足或充足的字寬");
        final int[] removedUnits={-1,-1};
        CharSequence retained=android.text.TextUtils.ellipsize(longText,widthPaint,widthLimit,android.text.TextUtils.TruncateAt.END,true,
                new android.text.TextUtils.EllipsizeCallback(){public void ellipsized(int a,int b){removedUnits[0]=a;removedUnits[1]=b;}});
        check(retained.length()==longText.length() && removedUnits[0]==grouped.length() && removedUnits[1]==longText.length(),"保留 UTF-16 索引");
        String repeated="WWWWWWWWWWWW";
        float gap=widthPaint.measureText("WW…WW")+0.1f;
        check("WW…WW".equals(android.text.TextUtils.ellipsize(repeated,widthPaint,gap,android.text.TextUtils.TruncateAt.MIDDLE).toString()) &&
              "…WWWW".equals(android.text.TextUtils.ellipsize(repeated,widthPaint,gap,android.text.TextUtils.TruncateAt.START).toString()),"開頭與中間省略");
        class ChildParams extends android.widget.FrameLayout.LayoutParams {
            ChildParams() {super(41,33);}
            ChildParams(android.view.ViewGroup.LayoutParams other) {super(other);}
        }
        android.widget.FrameLayout specialized=new android.widget.FrameLayout(ctx){
            protected boolean checkLayoutParams(android.view.ViewGroup.LayoutParams p){return p instanceof ChildParams;}
            protected ChildParams generateDefaultLayoutParams(){return new ChildParams();}
            protected ChildParams generateLayoutParams(android.view.ViewGroup.LayoutParams p){return new ChildParams(p);}
        };
        android.view.View adopted=new android.view.View(ctx);
        android.view.ViewGroup.LayoutParams oldParentParams=new android.widget.LinearLayout.LayoutParams(32,17);
        adopted.setLayoutParams(oldParentParams);
        specialized.addView(adopted);
        check(adopted.getLayoutParams() instanceof ChildParams && adopted.getLayoutParams().width==32 &&
              adopted.getLayoutParams().height==17 && adopted.getLayoutParams()!=oldParentParams,"更換父層需轉換參數");
        android.view.View fresh=new android.view.View(ctx);
        specialized.addView(fresh);
        check(fresh.getLayoutParams() instanceof ChildParams && fresh.getLayoutParams().width==41,"容器預設參數");
        final int[] jumped = {0};
        android.graphics.drawable.StateListDrawable switcher=new android.graphics.drawable.StateListDrawable();
        switcher.addState(new int[0],new android.graphics.drawable.ColorDrawable(0xffaa0011){
            public void jumpToCurrentState(){jumped[0]++;}
        });
        switcher.jumpToCurrentState();
        new android.graphics.drawable.InsetDrawable(switcher,1).jumpToCurrentState();
        check(jumped[0]==2,"狀態圖示應轉送至選取的子圖示");
        final android.media.session.MediaSession media=new android.media.session.MediaSession(ctx,"佇列測試");
        android.media.session.MediaController control=new android.media.session.MediaController(ctx,media.getSessionToken());
        ctx.setMediaController(control);
        check(control==ctx.getWindow().getMediaController() && ctx.getMediaController()==control && !media.isActive() &&
             control.getSessionToken()==media.getController().getSessionToken(),"視窗和控制器權杖");
        media.setCallback(new android.media.session.MediaSession.Callback(){
            public void onPlay(){mediaEvents++;media.release();media.release();}
        });
        control.registerCallback(new android.media.session.MediaController.Callback(){
            public void onSessionDestroyed(){mediaEvents+=10;}
        });
        media.setActive(true);
        control.getTransportControls().play();
        ctx.setMediaController(null);
        check(ctx.getMediaController()==null && mediaEvents==0 && media.isActive(),"非同步媒體指令");
        android.animation.Keyframe k0 = android.animation.Keyframe.ofInt(0f, 0);
        android.animation.Keyframe k1 = android.animation.Keyframe.ofInt(0.25f, 12);
        android.animation.Keyframe k2 = android.animation.Keyframe.ofInt(1f, 60);
        k2.setInterpolator(new android.view.animation.AccelerateInterpolator());
        android.animation.PropertyValuesHolder distanceKeys = android.animation.PropertyValuesHolder.ofKeyframe("distance",k0,k1,k2);
        android.animation.PropertyValuesHolder zoomKeys = android.animation.PropertyValuesHolder.ofKeyframe("zoom",
                android.animation.Keyframe.ofFloat(0f,0f),android.animation.Keyframe.ofFloat(0.25f,1f),
                android.animation.Keyframe.ofFloat(1f,3f));
        android.animation.PropertyValuesHolder copiedKeys=zoomKeys.clone();
        zoomKeys.setFloatValues(0f,20f);
        android.animation.ValueAnimator keys=android.animation.ValueAnimator.ofPropertyValuesHolder(distanceKeys,copiedKeys);
        keys.setInterpolator(null);
        keys.setCurrentFraction(0.625f);
        check((Integer)keys.getAnimatedValue("distance")==24 && (Float)keys.getAnimatedValue("zoom")==2f &&
              keys.getAnimatedValue("absent")==null,"非等距關鍵畫格與區段插值");
        keys.setCurrentFraction(1f);
        check((Integer)keys.getAnimatedValue()==60 && (Float)keys.getAnimatedValue("zoom")==3f,"關鍵畫格終點");
        check(Boolean.compare(false,true)<0 && Boolean.compare(true,true)==0 && Boolean.compare(true,false)>0 &&
              Boolean.logicalXor(false,true) && Boolean.logicalOr(true,false) && !Boolean.logicalAnd(false,true), "布林比較和邏輯");
        javax.xml.parsers.SAXParserFactory xmlFactory = javax.xml.parsers.SAXParserFactory.newInstance();
        xmlFactory.setNamespaceAware(true);
        javax.xml.parsers.SAXParser parser = xmlFactory.newSAXParser();
        org.xml.sax.XMLReader xmlReader = parser.getXMLReader();
        String validationFeature="http://xml.org/sax/features/validation";
        xmlReader.setFeature(validationFeature,false);
        check(!xmlReader.getFeature(validationFeature) && !xmlFactory.getFeature(validationFeature),"停用 XML 驗證");
        try { xmlReader.setFeature(validationFeature,true);throw new AssertionError("不可啟用驗證"); }
        catch(org.xml.sax.SAXNotSupportedException expected){}
        final StringBuilder sequence = new StringBuilder();
        xmlReader.setContentHandler(new org.xml.sax.helpers.DefaultHandler(){
            public void startElement(String uri,String local,String qualified,org.xml.sax.Attributes attrs){
                if (local.equals("top")) {
                    check(uri.equals("urn:x") && attrs.getLength()==1 && attrs.getIndex("key")==0 &&
                        "v".equals(attrs.getValue("","key")) && attrs.getValue(2)==null,"SAX 命名空間與屬性");
                }
                sequence.append(qualified);
            }
            public void characters(char[] text,int off,int n){sequence.append(text,off,n);}
            public void endDocument(){sequence.append("!");}
        });
        String sampleXml = "<x:top xmlns:x='urn:x' key='v'><tag>文&amp;字</tag></x:top>";
        xmlReader.parse(new org.xml.sax.InputSource(new java.io.ByteArrayInputStream(sampleXml.getBytes("UTF-8"))));
        check("x:toptag文&字!".equals(sequence.toString()),"SAX 事件順序");
        try {
            xmlReader.parse(new org.xml.sax.InputSource(new java.io.ByteArrayInputStream("<!DOCTYPE tag><tag/>".getBytes("UTF-8"))));
            throw new AssertionError("XML 不允許 DTD");
        } catch (org.xml.sax.SAXException expected) { }
        try {
            xmlFactory.setFeature("http://xml.org/sax/features/external-general-entities",true);
            throw new AssertionError("不可啟用外部實體");
        } catch (org.xml.sax.SAXNotSupportedException expected) { }
        android.graphics.Bitmap ramp=android.graphics.Bitmap.createBitmap(21,11,android.graphics.Bitmap.Config.ARGB_8888);
        android.graphics.drawable.StateListDrawable colorStates = new android.graphics.drawable.StateListDrawable();
        colorStates.addState(new int[]{android.R.attr.state_pressed}, new android.graphics.drawable.ColorDrawable(0xff229944));
        colorStates.addState(new int[0], new android.graphics.drawable.ColorDrawable(0xff335577));
        android.graphics.drawable.LayerDrawable colorLayers = new android.graphics.drawable.LayerDrawable(
            new android.graphics.drawable.Drawable[]{colorStates});
        android.graphics.Bitmap statePixels=android.graphics.Bitmap.createBitmap(6,6,android.graphics.Bitmap.Config.ARGB_8888);
        android.graphics.Canvas stateCanvas=new android.graphics.Canvas(statePixels);
        colorLayers.setBounds(1,1,5,5);
        colorLayers.draw(stateCanvas);
        check(statePixels.getPixel(3,3)==0xff335577 && statePixels.getPixel(0,0)==0,"圖層內預設狀態與邊界");
        colorStates.setState(new int[]{android.R.attr.state_pressed});
        colorLayers.draw(stateCanvas);
        check(statePixels.getPixel(3,3)==0xff229944,"按下後的狀態圖層");
        android.graphics.drawable.ColorDrawable rippleMask = new android.graphics.drawable.ColorDrawable(0xff000000);
        android.graphics.drawable.RippleDrawable rippleLayers = new android.graphics.drawable.RippleDrawable(
                android.content.res.ColorStateList.valueOf(0xff0099aa),colorLayers,rippleMask);
        check(rippleLayers.getNumberOfLayers()==2 && rippleLayers.getDrawable(0)==colorLayers &&
                rippleLayers.findDrawableByLayerId(android.R.id.mask)==rippleMask,"漣漪圖層內容與遮罩");
        rippleLayers.setBounds(1,1,5,5);
        rippleLayers.draw(stateCanvas);
        check(statePixels.getPixel(3,3)==0xff229944,"遮罩不覆蓋內容");
        android.graphics.Canvas gradCanvas=new android.graphics.Canvas(ramp);
        int[] palette={0xffff0000,0xff0000ff};
        android.graphics.drawable.GradientDrawable grad=new android.graphics.drawable.GradientDrawable(
                android.graphics.drawable.GradientDrawable.Orientation.LEFT_RIGHT,palette);
        palette[0]=0;
        check(grad.getIntrinsicWidth()==-1 && grad.getIntrinsicHeight()==-1,"未指定漸層固有尺寸");
        grad.setSize(15,8);
        check(grad.getIntrinsicWidth()==15 && grad.getIntrinsicHeight()==8,"漸層固有尺寸");
        int[] changedPalette=grad.getColors();
        changedPalette[1]=0;
        grad.setBounds(0,0,21,11);
        android.graphics.Rect gradientBounds=grad.copyBounds();
        grad.setHotspotBounds(1,2,3,4);
        grad.getHotspotBounds(gradientBounds);
        check(gradientBounds.left==1 && gradientBounds.bottom==4 && grad.getBounds().bottom==11,"繪製與熱點邊界分離");
        grad.copyBounds(gradientBounds);
        android.graphics.drawable.StateListDrawable activeShape=new android.graphics.drawable.StateListDrawable();
        activeShape.addState(new int[0],new android.graphics.drawable.InsetDrawable(
                new android.graphics.drawable.GradientDrawable(),1,2,3,4));
        activeShape.setHotspot(1f,2f);
        check(gradientBounds.bottom==11 && grad.getOpticalInsets()==android.graphics.Insets.NONE &&
              activeShape.getOpticalInsets().right==3,"光學邊界跟隨選取圖示");
        gradCanvas.save();
        gradCanvas.clipRect(0,0,21,10);
        grad.draw(gradCanvas);
        gradCanvas.restore();
        check(android.graphics.Color.red(ramp.getPixel(0,0))>235 && android.graphics.Color.blue(ramp.getPixel(20,9))>235 &&
              ramp.getPixel(5,10)==0,"漸層方向、顏色快照和裁切");
        grad.setGradientType(android.graphics.drawable.GradientDrawable.RADIAL_GRADIENT);
        grad.setGradientRadius(4);
        grad.draw(gradCanvas);
        check(android.graphics.Color.red(ramp.getPixel(10,5))>245 && ramp.getPixel(20,10)==0xff0000ff &&
              grad.getGradientRadius()==4,"放射狀漸層半徑和中心");
        check(Integer.decode("-0x80000000")==Integer.MIN_VALUE && Integer.decode("+077")==63 &&
              Byte.decode("-#80")==Byte.MIN_VALUE && Short.decode("0X7fff")==Short.MAX_VALUE &&
              Long.decode("-0x8000000000000000")==Long.MIN_VALUE && Long.decode("0")==0L,"整數前綴與有號邊界");
        for(String badNumber:new String[]{"0x-2","#","09","2147483648"," 23","+"}){
            try {Integer.decode(badNumber);throw new AssertionError("錯誤的整數格式");}
            catch(NumberFormatException expected){}
        }
        checkCompression();
        checkMac();
        byte[] streamedInput=new byte[130];
        for (int i=0;i<streamedInput.length;i++)streamedInput[i]=(byte)(i*107);
        for(int encodingFlags:new int[]{0,1,4,11,16}){
            final int[] closeCount={0};
            java.io.ByteArrayOutputStream byteSink=new java.io.ByteArrayOutputStream(){
                public void close(){closeCount[0]++;}
            };
            java.io.OutputStream b64=new android.util.Base64OutputStream(byteSink,encodingFlags);
            b64.write(streamedInput[0]);
            b64.write(streamedInput,1,56);
            b64.flush();
            b64.write(streamedInput,57,72);
            b64.write(streamedInput[129]);
            b64.close();
            b64.close();
            check(Arrays.equals(byteSink.toByteArray(),android.util.Base64.encode(streamedInput,encodingFlags)) &&
                  closeCount[0]==((encodingFlags&16)==0?1:0),"分段 Base64 串流與關閉選項");
        }
        java.util.HashMap<String,Object> jsonSource=new java.util.HashMap<>();
        jsonSource.put("title","example");
        jsonSource.put("size",38);
        JSONObject selectedKeys=new JSONObject(new JSONObject(jsonSource),new String[]{"title","size","absent"});
        check(selectedKeys.keys().hasNext() && selectedKeys.remove("size").equals(38) && selectedKeys.length()==1 &&
              "example".equals(new JSONObject(selectedKeys.toString(2)).getString("title")),"JSON 對照表與子集");
        StackTraceElement frameA=new StackTraceElement("pkg.Source","read","Src.java",17);
        StackTraceElement frameB=new StackTraceElement("pkg.Source","read","Src.java",17);
        StackTraceElement frameC=new StackTraceElement("pkg.Source","read",null,-2);
        Exception savedTrace=new Exception();
        StackTraceElement[] traceInput={frameA};
        savedTrace.setStackTrace(traceInput);
        traceInput[0]=frameC;
        check(frameA.equals(frameB) && !frameA.equals(frameC) && frameA.hashCode()==frameB.hashCode() &&
              savedTrace.getStackTrace()[0]==frameA && frameA.getLineNumber()==17 && "Src.java".equals(frameA.getFileName()) &&
              "pkg.Source.read(Src.java:17)".equals(frameA.toString()) && frameC.isNativeMethod() &&
              "pkg.Source.read(Native Method)".equals(frameC.toString()),"堆疊元素和例外快照");
        try {new StackTraceElement(null,"bad",null,-1);throw new AssertionError("未拒絕空類別");}
        catch (NullPointerException expected){}
        check(ctx.getSystemService(Example.class)==null && ctx.getSystemServiceName(Example.class)==null &&
              ctx.getSystemService("org.example.missing")==null && ctx.getSystemService("Landroid/os/PowerManager;")==null &&
              ctx.getSystemService(android.os.PowerManager.class)==ctx.getSystemService(android.content.Context.POWER_SERVICE) &&
              android.content.Context.POWER_SERVICE.equals(ctx.getSystemServiceName(android.os.PowerManager.class)),
              "依名稱或類別查詢已登記和未提供的服務");
        java.security.MessageDigest streamed=java.security.MessageDigest.getInstance("SHA-256");
        java.nio.ByteBuffer bounded=java.nio.ByteBuffer.wrap(new byte[]{9,2,3,4,9},1,3).asReadOnlyBuffer();
        streamed.update(bounded);
        byte[] destination=new byte[34];
        destination[0]=1; destination[33]=2;
        try {streamed.digest(destination,0,20);throw new AssertionError("摘要長度不足");}
        catch(java.security.DigestException expected){}
        check(streamed.digest(destination,1,33)==32 && bounded.position()==4 && destination[0]==1 && destination[33]==2 &&
              java.security.MessageDigest.isEqual(java.util.Arrays.copyOfRange(destination,1,33),streamed.digest(new byte[]{2,3,4})) &&
              !java.security.MessageDigest.isEqual(destination,new byte[]{1}),"指定範圍的摘要和重設");
        Exception outerCause=new Exception("外層");
        Exception innerCause=new Exception("內層");
        try {outerCause.initCause(outerCause);throw new AssertionError("不可循環引用自己");}
        catch(IllegalArgumentException expected){}
        check(outerCause.initCause(innerCause)==outerCause && outerCause.getCause()==innerCause,"例外原因");
        try {outerCause.initCause(null);throw new AssertionError("已設定過原因");}
        catch(IllegalStateException expected){}
        try {new Exception("空原因",null).initCause(innerCause);throw new AssertionError("已指定空原因");}
        catch(IllegalStateException expected){}
        android.content.pm.PackageInfo scratchPkg=new android.content.pm.PackageInfo();
        check(scratchPkg.getLongVersionCode()==0 && scratchPkg.signatures==null && scratchPkg.packageName==null,
              "新套件資訊不沿用已安裝資料");
        scratchPkg.setLongVersionCode(0x2fedcba98L);
        check(scratchPkg.getLongVersionCode()==0x2fedcba98L && scratchPkg.versionCode==0xfedcba98,"套件長版本碼");
        String[] orderedWords={"a","c","e","g"};
        check(Arrays.binarySearch(orderedWords,"e")==2 && Arrays.binarySearch(orderedWords,"b")==-2 &&
              Arrays.binarySearch(orderedWords,1,3,"g")==-4 && Arrays.binarySearch(orderedWords,2,2,"f")==-3 &&
              Arrays.binarySearch(orderedWords,1,4,"G",String.CASE_INSENSITIVE_ORDER)==3 &&
              Arrays.binarySearch(orderedWords,"C",String.CASE_INSENSITIVE_ORDER)==1,"物件陣列二分搜尋");
        try {Arrays.binarySearch(orderedWords,3,1,"a");throw new AssertionError("搜尋範圍反向");}
        catch(IllegalArgumentException expected){}
        try {Arrays.binarySearch(orderedWords,-1,2,"a");throw new AssertionError("搜尋範圍超界");}
        catch(ArrayIndexOutOfBoundsException expected){}
        ClassLoader androidBoot=String.class.getClassLoader();
        ClassLoader androidSystem=ClassLoader.getSystemClassLoader();
        ClassLoader localApk=ctx.getClassLoader();
        check(androidBoot!=null && androidBoot.getParent()==null && androidSystem!=localApk &&
              androidSystem.getParent()==androidBoot && localApk.getParent()==androidBoot &&
              PlatformChecks.class.getClassLoader()==localApk &&
              Class.forName("java.lang.String",false,androidSystem)==String.class,"平台和套件載入器");
        try {androidSystem.loadClass(PlatformChecks.class.getName());throw new AssertionError("系統範圍看見 APK");}
        catch(ClassNotFoundException expected) {}
        java.security.MessageDigest originalDigest=java.security.MessageDigest.getInstance("SHA-256");
        originalDigest.update((byte)1);
        java.security.MessageDigest copyDigest=(java.security.MessageDigest)originalDigest.clone();
        check(originalDigest!=copyDigest && "SHA-256".equals(copyDigest.getAlgorithm()) &&
              java.util.Arrays.equals(originalDigest.digest(new byte[]{2}),
                  java.security.MessageDigest.getInstance("SHA-256").digest(new byte[]{1,2})) &&
              java.util.Arrays.equals(copyDigest.digest(new byte[]{3}),
                  java.security.MessageDigest.getInstance("SHA-256").digest(new byte[]{1,3})),"摘要快照獨立更新");
        String formattedTable=java.text.MessageFormat.format("{1} ''{0}'' '{2}' {1} {3} {4,number,integer}",
                "field", "table", 0, null, 1234);
        check("table 'field' {2} table null 1,234".equals(formattedTable)
                && "{3}".equals(java.text.MessageFormat.format("{3}", "missing"))
                && java.text.MessageFormat.format("X{0}Y", new Object(){
                    public String toString(){return "item";}
                }).equals("XitemY"), "訊息格式的編號、空值、跳脫及物件");
        try {
            java.text.MessageFormat.format("bad {", "x");
            throw new AssertionError("未拒絕未封閉括號");
        } catch(IllegalArgumentException expected) {}
        android.widget.FrameLayout stageRoot = new android.widget.FrameLayout(ctx);
        View leaving = new View(ctx);
        android.view.ViewTreeObserver listenerTree=stageRoot.getViewTreeObserver();
        listenerTree.removeOnPreDrawListener(null);
        listenerTree.removeOnGlobalLayoutListener(null);
        stageRoot.addView(leaving);
        stageRoot.startViewTransition(leaving);
        stageRoot.removeView(leaving);
        check(leaving.getParent() == stageRoot && stageRoot.getChildCount()==0, "轉場時保留父容器");
        stageRoot.endViewTransition(leaving);
        check(leaving.getParent()==null, "轉場後解除父容器");
        stageRoot.addView(leaving);
        stageRoot.removeAllViews();
        android.view.Window stageWindow = ctx.getWindow();
        android.view.WindowManager.LayoutParams attrsBefore = stageWindow.getAttributes();
        int oldWidth = attrsBefore.width, oldHeight = attrsBefore.height, oldFlags = attrsBefore.flags;
        stageWindow.setLayout(320,240);
        stageWindow.setFlags(0x20,0x30);
        check(stageWindow.getAttributes()==attrsBefore && attrsBefore.width==320 && attrsBefore.height==240
                && (attrsBefore.flags & 0x30) == 0x20, "視窗共享參數與旗標遮罩");
        stageWindow.setLayout(oldWidth,oldHeight);
        stageWindow.setFlags(oldFlags,-1);
        android.os.Parcel items = android.os.Parcel.obtain();
        ParcelItem original = new ParcelItem(41);
        items.writeParcelable(original, 1);
        items.writeParcelable(null, 0);
        items.writeParcelable(new Intent("open"), 0);
        items.writeTypedObject(original, 0);
        items.writeTypedObject(null, 0);
        items.writeValue(original);
        ParcelItem[] valuesToWrite={null, original};
        Intent carried=new Intent().putExtra("array",valuesToWrite).putExtra("wide",new long[]{42L})
                .putExtra("bool",new boolean[]{false,true}).putExtra("char",'中').putExtra("short",(short)-4)
                .putParcelableArrayListExtra("objects",new java.util.ArrayList<>(java.util.Arrays.asList(original)));
        check(carried.getParcelableArrayExtra("array")[0]==null && carried.getParcelableArrayExtra("array")[1]==original
                && carried.getLongArrayExtra("wide")[0]==42L && carried.getBooleanArrayExtra("bool")[1]
                && carried.getCharExtra("char",'X')=='中' && carried.getShortExtra("short",(short)0)==-4
                && carried.getParcelableArrayListExtra("objects").get(0)==original,"Intent 陣列和清單");
        items.writeTypedArray(valuesToWrite, 1);
        items.writeTypedArray((ParcelItem[])null,0);
        items.writeTypedArray(new ParcelItem[0],0);
        items.writeTypedArray(valuesToWrite,0);
        items.writeTypedList(java.util.Arrays.asList(original, null));
        items.writeTypedList(null);
        items.setDataPosition(0);
        ParcelItem restoredItem = items.readParcelable(ParcelItem.class.getClassLoader());
        check(restoredItem != original && restoredItem.value == 42 && items.readParcelable(null) == null,
                "Parcelable 類別名稱、旗標與空值");
        Intent openItem = items.readParcelable(null);
        check("open".equals(openItem.getAction()) && items.readTypedObject(ParcelItem.CREATOR).value == 41
                && items.readTypedObject(ParcelItem.CREATOR) == null
                && ((ParcelItem)items.readValue(ParcelItem.class.getClassLoader())).value == 41,
                "平台 Parcelable 與指定 Creator");
        ParcelItem[] valuesRestored=items.createTypedArray(ParcelItem.CREATOR);
        check(valuesRestored.length==2 && valuesRestored[0]==null && valuesRestored[1].value==42
                && items.createTypedArray(ParcelItem.CREATOR)==null
                && items.createTypedArray(ParcelItem.CREATOR).length==0, "型別陣列、空項目與空陣列");
        items.readTypedArray(valuesRestored, ParcelItem.CREATOR);
        java.util.ArrayList<ParcelItem> listRestored=items.createTypedArrayList(ParcelItem.CREATOR);
        check(valuesRestored[1].value==41 && listRestored.size()==2 && listRestored.get(0).value==41
                && listRestored.get(1)==null && items.createTypedArrayList(ParcelItem.CREATOR)==null
                && items.dataAvail()==0, "還原至既有陣列與型別清單");
        items.recycle();
        android.util.SparseArray<ParcelItem> stateItems = new android.util.SparseArray<>();
        stateItems.put(10, null);
        stateItems.put(-7, original);
        android.os.Bundle savedItems = new android.os.Bundle();
        savedItems.setClassLoader(ParcelItem.class.getClassLoader());
        savedItems.putSparseParcelableArray("states", stateItems);
        savedItems.putFloatArray("coords", new float[]{1.0f, 2.0f});
        android.os.Bundle copyItems = new android.os.Bundle(savedItems);
        check(copyItems.getSparseParcelableArray("states").get(-7) == original
                && copyItems.getClassLoader() == savedItems.getClassLoader()
                && copyItems.getFloatArray("coords")[1] == 2.0f, "Bundle 狀態與載入器");
        android.os.Parcel savedParcel = android.os.Parcel.obtain();
        savedItems.remove("coords");
        savedItems.putParcelableArray("items", new ParcelItem[] {null, original});
        java.util.ArrayList<ParcelItem> itemList = new java.util.ArrayList<>();
        itemList.add(original);
        savedItems.putParcelableArrayList("list", itemList);
        android.os.Bundle stateEnvelope = new android.os.Bundle();
        stateEnvelope.putBundle("page", savedItems);
        savedParcel.writeBundle(stateEnvelope);
        savedParcel.writeInt(923);
        byte[] encodedState = savedParcel.marshall();
        savedParcel.recycle();
        savedParcel = android.os.Parcel.obtain();
        savedParcel.unmarshall(encodedState, 0, encodedState.length);
        savedParcel.setDataPosition(0);
        android.os.Bundle restoredPage = savedParcel.readBundle(ParcelItem.class.getClassLoader()).getBundle("page");
        android.util.SparseArray<ParcelItem> rows = restoredPage.getSparseParcelableArray("states");
        check(rows.size()==2 && rows.keyAt(0)==-7 && rows.get(-7)!=original && rows.get(-7).value==41
                && rows.valueAt(1)==null && ((ParcelItem)restoredPage.getParcelableArray("items")[1]).value==41
                && ((ParcelItem)restoredPage.getParcelableArrayList("list").get(0)).value==41
                && savedParcel.readInt()==923 && savedParcel.dataAvail()==0,"巢狀 Bundle 與稀疏陣列往返");
        savedParcel.recycle();
        Context restricted = ctx.createPackageContext(ctx.getPackageName(), Context.CONTEXT_RESTRICTED);
        check(!ctx.isRestricted() && new ContextWrapper(restricted).isRestricted()
                && restricted.createDeviceProtectedStorageContext().isRestricted(), "套件環境限制與委派");
        copyItems.putInt("states", 3);
        check(copyItems.getSparseParcelableArray("states") == null && stateItems.size() == 2,
                "Bundle 覆寫後檢查型別");
        android.widget.EditText selectionProbe = new android.widget.EditText(ctx) {};
        check(selectionProbe.onCheckIsTextEditor() && selectionProbe.getInputType()==1 &&
                !new android.view.View(ctx).onCheckIsTextEditor(), "預設文字編輯欄狀態");
        selectionProbe.setRawInputType(0);
        check(!selectionProbe.onCheckIsTextEditor(), "TYPE_NULL 停用輸入法");
        selectionProbe.setInputType(1);
        check(selectionProbe.isFocusableInTouchMode() && selectionProbe.requestFocus()
                && selectionProbe.hasFocus(), "自訂編輯器掛接前可取得焦點");
        selectionProbe.clearFocus();
        selectionProbe.setFocusable(false);
        check(!selectionProbe.requestFocus(), "停用焦點時拒絕請求");
        selectionProbe.setFocusableInTouchMode(true);
        selectionProbe.setText("A🙂B");
        selectionProbe.setSelection(3,1);
        check(selectionProbe.getSelectionStart()==3 && android.text.Selection.getSelectionEnd(selectionProbe.getText())==1,
                "選取方向與 UTF-16 位置");
        android.text.Selection.setSelection(selectionProbe.getText(),3);
        selectionProbe.getText().insert(1,"XX");
        check(selectionProbe.getSelectionEnd()==5 && !selectionProbe.hasSelection(),"更新游標");
        try {
            selectionProbe.setSelection(20);
            throw new AssertionError("選取超過文字末端");
        } catch(IndexOutOfBoundsException expected) {}
        android.widget.TextView editorOptions = new android.widget.EditText(ctx);
        editorOptions.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH
                | android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        editorOptions.setPrivateImeOptions("test");
        editorOptions.setOnEditorActionListener(null);
        check((editorOptions.getImeOptions() & 255) == 3 && "test".equals(editorOptions.getPrivateImeOptions()),
                "編輯器搜尋動作與自訂鍵盤選項");
        // 2×2 PNG，左上至右下依序為紅、綠、藍、白。
        byte[] encodedPixels={-119,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,
            8,2,0,0,0,-3,-44,-102,115,0,0,0,18,73,68,65,84,120,-100,99,-8,-49,-64,-64,0,-62,
            12,-1,-127,0,0,31,-18,5,-5,11,-39,104,-117,0,0,0,0,73,69,78,68,-82,66,96,-126};
        android.graphics.BitmapFactory.Options decodeOpt=new android.graphics.BitmapFactory.Options();
        decodeOpt.inJustDecodeBounds=true;
        check(android.graphics.BitmapFactory.decodeByteArray(encodedPixels,0,encodedPixels.length,decodeOpt)==null &&
            decodeOpt.outWidth==2&&decodeOpt.outHeight==2&&"image/png".equals(decodeOpt.outMimeType),"僅取圖像尺寸");
        decodeOpt.inJustDecodeBounds=false;
        decodeOpt.inMutable=true;
        Bitmap canvasPixels=android.graphics.BitmapFactory.decodeStream(new java.io.ByteArrayInputStream(encodedPixels),null,decodeOpt);
        check(canvasPixels.isMutable()&&canvasPixels.getPixel(0,0)==0xffff0000&&canvasPixels.getPixel(1,0)==0xff00ff00&&
              canvasPixels.getPixel(0,1)==0xff0000ff&&canvasPixels.getPixel(1,1)==0xffffffff,"串流圖片解碼像素");
        android.graphics.drawable.BitmapDrawable decodedImage=new android.graphics.drawable.BitmapDrawable(ctx.getResources(),canvasPixels);
        check(decodedImage.getBitmap()==canvasPixels&&decodedImage.getIntrinsicWidth()==2&&decodedImage.getPaint()!=null,"解碼圖片封裝");
        Bitmap verifyCopy=Bitmap.createBitmap(4,4,Bitmap.Config.ARGB_8888);
        decodedImage.setBounds(1,1,3,3);
        decodedImage.draw(new Canvas(verifyCopy));
        check(verifyCopy.getPixel(0,0)==0&&verifyCopy.getPixel(1,1)==0xffff0000&&verifyCopy.getPixel(2,1)==0xff00ff00&&
                verifyCopy.getPixel(1,2)==0xff0000ff&&verifyCopy.getPixel(2,2)==0xffffffff,"圖片繪製區域與像素");
        canvasPixels.setDensity(320);
        check(canvasPixels.getScaledWidth(160)==1,"來源圖片密度");
        java.io.File rgbaFile=new java.io.File(ctx.getCacheDir(),"read-test.png");
        java.io.FileOutputStream rgbaOut=new java.io.FileOutputStream(rgbaFile);
        rgbaOut.write(encodedPixels);
        rgbaOut.close();
        java.io.FileInputStream rgbaIn=new java.io.FileInputStream(rgbaFile);
        Bitmap fdImage=android.graphics.BitmapFactory.decodeFileDescriptor(rgbaIn.getFD(),null,null);
        check(fdImage.getPixel(1,0)==0xff00ff00 && !fdImage.isMutable() && rgbaIn.read()==137,"從描述符解碼後保留原始位置");
        rgbaIn.close();
        try{
            fdImage.setPixel(0,0,0);
            throw new AssertionError("唯讀圖片不可修改");
        }catch(IllegalStateException expected){}
        Bitmap editedImage=fdImage.copy(Bitmap.Config.ARGB_8888,true);
        editedImage.setPixel(0,0,0xff112244);
        check(editedImage.getPixel(0,0)==0xff112244&&fdImage.getPixel(0,0)==0xffff0000,"可寫圖片與原圖分離");
        Bitmap monoImage=fdImage.copy(Bitmap.Config.RGB_565,false);
        check(monoImage.getConfig()==Bitmap.Config.RGB_565&&!monoImage.isMutable()&&
              monoImage.getRowBytes()==4&&monoImage.getPixel(1,0)==0xff00ff00,"複製圖片格式");
        android.graphics.Matrix fitImage=new android.graphics.Matrix();
        android.graphics.RectF boundsSeed=new android.graphics.RectF(Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY,
                Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY);
        android.graphics.RectF boundsCopy=new android.graphics.RectF(boundsSeed);
        check(boundsCopy.isEmpty() && boundsCopy.width()==Float.NEGATIVE_INFINITY
                && boundsCopy.left==Float.POSITIVE_INFINITY && !boundsCopy.contains(2f,3f),"初始浮點邊界");
        boundsCopy.set(-Float.MAX_VALUE,0,Float.MAX_VALUE,100);
        check(boundsCopy.contains(1f,3f) && boundsCopy.width()==Float.POSITIVE_INFINITY,"擴充浮點邊界");
        boundsCopy.set(-1f,-1f,4f,7f);
        check(boundsCopy.width()==5f && boundsCopy.height()==8f && boundsSeed.isEmpty(),"實際浮點邊界與複製");
        android.graphics.RectF fitSource=new android.graphics.RectF(1,1,3,3);
        android.graphics.RectF fitDest=new android.graphics.RectF(0,0,12,6);
        check(fitImage.setRectToRect(fitSource,fitDest,android.graphics.Matrix.ScaleToFit.CENTER)&&fitImage.mapRect(fitDest,fitSource)
            &&fitDest.left==3f&&fitDest.right==9f&&fitDest.top==0f&&fitDest.bottom==6f,"維持比例的矩形置中");
        android.graphics.RectF innerRect=new android.graphics.RectF(0,0,5,3);
        check(innerRect.intersect(1,1,4,4)&&innerRect.left==1&&innerRect.bottom==3&&
              !innerRect.intersect(4,3,5,5)&&innerRect.right==4,"浮點矩形交集與相鄰邊界");
        android.graphics.Paint brushImage=new android.graphics.Paint();
        brushImage.setColor(0xff00ccff);
        new Canvas(verifyCopy).drawRect(innerRect,brushImage);
        check(verifyCopy.getPixel(0,0)==0&&verifyCopy.getPixel(1,1)==0xff00ccff&&verifyCopy.getPixel(3,2)==0xff00ccff&&
              verifyCopy.getPixel(1,3)==0,"浮點矩形繪製像素");
        decodedImage.setAutoMirrored(true);
        check(decodedImage.isAutoMirrored(),"圖片自動鏡像");
        check(rgbaFile.delete(),"清除解碼資料");
        decodeOpt.inBitmap=canvasPixels;
        check(android.graphics.BitmapFactory.decodeByteArray(encodedPixels,0,encodedPixels.length,decodeOpt)==canvasPixels,"重用點陣圖");
        decodeOpt.inBitmap=Bitmap.createBitmap(4,4,Bitmap.Config.ARGB_8888);
        int originalBytes=decodeOpt.inBitmap.getAllocationByteCount();
        decodeOpt.inSampleSize=2;
        Bitmap shrunk=android.graphics.BitmapFactory.decodeByteArray(encodedPixels,0,encodedPixels.length,decodeOpt);
        check(shrunk==decodeOpt.inBitmap && shrunk.getWidth()==1 && shrunk.getAllocationByteCount()==originalBytes,
            "降採樣後保留原始配置");
        decodeOpt.inSampleSize=1;
        check(android.graphics.BitmapFactory.decodeByteArray(encodedPixels,0,encodedPixels.length,decodeOpt)==shrunk &&
            shrunk.getWidth()==2 && shrunk.getAllocationByteCount()==originalBytes,"同一點陣圖重新放大");
        shrunk.recycle();
        decodeOpt.inBitmap=null;
        decodeOpt.inSampleSize=2;
        check(android.graphics.BitmapFactory.decodeByteArray(encodedPixels,0,encodedPixels.length,decodeOpt).getWidth()==1,"圖片降採樣");
        check(android.graphics.BitmapFactory.decodeByteArray(encodedPixels,1,3,decodeOpt)==null&&decodeOpt.outWidth==-1,"無效圖片無尺寸");
        android.widget.FrameLayout cropBox=new android.widget.FrameLayout(ctx);
        View cropChild=new View(ctx);
        cropBox.addView(cropChild);
        cropBox.layout(0,0,80,60);
        cropChild.layout(-10,8,90,72);
        android.graphics.Rect visibleCrop=new android.graphics.Rect();
        android.graphics.Point originCrop=new android.graphics.Point();
        check(cropChild.getGlobalVisibleRect(visibleCrop,originCrop)&&visibleCrop.left==0&&
              visibleCrop.top==8&&visibleCrop.right==80&&visibleCrop.bottom==60&&
              originCrop.x==-10&&originCrop.y==8,"父層裁切與全域原點");
        check(cropChild.getLocalVisibleRect(visibleCrop)&&visibleCrop.left==10&&
              visibleCrop.top==0&&visibleCrop.right==90&&visibleCrop.bottom==52,"局部可見矩形");
        android.graphics.Rect windowArea=new android.graphics.Rect();
        cropChild.getWindowVisibleDisplayFrame(windowArea);
        check(windowArea.left==0&&windowArea.top==0&&windowArea.width()==960&&windowArea.height()==540,"視窗與局部可見矩形應分離");
        cropChild.invalidate(visibleCrop);
        cropChild.postInvalidate(0,1,2,3);
        cropChild.postInvalidateOnAnimation(0,0,20,10);
        cropBox.setSelected(true);
        cropChild.setDuplicateParentStateEnabled(true);
        check(cropChild.isDuplicateParentStateEnabled() &&
             java.util.Arrays.equals(cropBox.getDrawableState(),cropChild.getDrawableState()),"沿用父層繪製狀態");
        cropChild.setDuplicateParentStateEnabled(false);
        check(!java.util.Arrays.equals(cropBox.getDrawableState(),cropChild.getDrawableState()),"獨立繪製狀態");
        check(!cropBox.addStatesFromChildren(), "預設不合併子檢視狀態");
        cropChild.setActivated(true);
        cropBox.setAddStatesFromChildren(true);
        boolean childActive = false;
        for (int state : cropBox.getDrawableState()) if (state==android.R.attr.state_activated) childActive=true;
        check(cropBox.addStatesFromChildren() && childActive, "合併子檢視啟用狀態");
        try {
            cropChild.setDuplicateParentStateEnabled(true);
            throw new AssertionError("狀態繼承形成循環");
        } catch(IllegalStateException expected) {}
        cropBox.setAddStatesFromChildren(false);
        cropChild.offsetLeftAndRight(100);
        check(!cropChild.getLocalVisibleRect(visibleCrop),"超出父層的檢視");
        View transientChild=new View(ctx);
        android.widget.FrameLayout transientRoot=new android.widget.FrameLayout(ctx);
        transientRoot.addView(transientChild);
        transientChild.setHasTransientState(true);
        transientChild.setHasTransientState(true);
        transientChild.setHasTransientState(false);
        check(transientChild.hasTransientState()&&transientRoot.hasTransientState(),"暫態計數與祖先狀態");
        transientRoot.removeView(transientChild);
        transientChild.setHasTransientState(false);
        check(!transientChild.hasTransientState()&&!transientRoot.hasTransientState(),"暫態清除");
        check(transientChild.getOutlineAmbientShadowColor()==0xff000000,"初始陰影顏色");
        transientChild.setOutlineAmbientShadowColor(0xffcc4411);
        transientChild.setOutlineSpotShadowColor(0xff1133aa);
        check(transientChild.getOutlineAmbientShadowColor()==0xffcc4411 &&
              transientChild.getOutlineSpotShadowColor()==0xff1133aa,"兩種陰影顏色獨立");
        class PointerView extends View {
            PointerView(Context c){super(c);}
            boolean hover(android.view.MotionEvent event){return super.dispatchHoverEvent(event);}
        }
        final PointerView pointerProbe=new PointerView(ctx);
        check(!pointerProbe.isContextClickable() && !pointerProbe.isHovered(),"初始指標狀態");
        pointerProbe.setTransitionName("banner");
        pointerProbe.setOnContextClickListener(new View.OnContextClickListener(){
            public boolean onContextClick(View target){return target==pointerProbe;}
        });
        check(pointerProbe.isContextClickable() && pointerProbe.performContextClick() &&
              "banner".equals(pointerProbe.getTransitionName()),"次要按鍵回呼");
        android.view.MotionEvent crossing=android.view.MotionEvent.obtain(0L,0L,9,0f,1f,0);
        pointerProbe.setOnHoverListener(new View.OnHoverListener(){
            public boolean onHover(View v,android.view.MotionEvent e){return e.getAction()==9;}
        });
        check(pointerProbe.hover(crossing)&& !pointerProbe.isHovered(),"懸停監聽器優先");
        pointerProbe.setOnHoverListener(null);
        check(pointerProbe.hover(crossing)&&pointerProbe.isHovered(),"指標進入");
        crossing.recycle();
        crossing=android.view.MotionEvent.obtain(0L,1L,10,0f,1f,0);
        check(pointerProbe.hover(crossing)&&!pointerProbe.isHovered(),"指標離開");
        crossing.recycle();
        pointerProbe.setOnContextClickListener(null);
        pointerProbe.setContextClickable(false);
        check(!pointerProbe.isContextClickable()&&!pointerProbe.performContextClick(),"清除次要按鍵回呼");
        android.graphics.Typeface fontAsset=android.graphics.Typeface.createFromAsset(ctx.getAssets(),"fonts/test.ttf");
        check(fontAsset==android.graphics.Typeface.createFromAsset(ctx.getAssets(),"fonts/test.ttf") &&
              android.graphics.Typeface.create(fontAsset,1).isBold(),"資產字型快取與衍生樣式");
        android.graphics.Paint fontProbe=new android.graphics.Paint();
        fontProbe.setTextSize(100);
        CharSequence wordRange="1abc2";
        check(fontProbe.measureText(wordRange,1,4)==fontProbe.measureText("abc") &&
                fontProbe.measureText("1abc2".toCharArray(),1,3)==fontProbe.measureText("abc"),"畫筆區間與字元數");
        float fallbackAdvance=fontProbe.measureText("中");
        fontProbe.setTypeface(fontAsset);
        check(fontProbe.measureText("W")==93 && fallbackAdvance==fontProbe.measureText("中"),"載入字型的字寬與缺字回退");
        try {
            android.graphics.Typeface.createFromAsset(ctx.getAssets(),"../classes.dex");
            throw new AssertionError("越出資產路徑");
        } catch(RuntimeException expected) { }
        try {
            android.graphics.Typeface.createFromAsset(ctx.getAssets(),"fonts/OFL.txt");
            throw new AssertionError("無效的字型");
        } catch(RuntimeException expected) { }
        check(Character.getDirectionality('中')==0 && Character.getDirectionality('א')==1 &&
            Character.getDirectionality('ب')==2 && Character.getDirectionality(0x0660)==6 &&
            Character.getDirectionality(0x2068)==21 && Character.getDirectionality(0x110000)==-1 &&
            Character.getDirectionality(0x1f600)==13, "雙向文字類別");
        android.content.res.AssetManager extraPaths=android.content.res.AssetManager.class
            .getDeclaredConstructor().newInstance();
        java.lang.reflect.Method addPath=android.content.res.AssetManager.class
            .getMethod("addAssetPath",String.class);
        int mainCookie=(Integer)addPath.invoke(extraPaths,ctx.getApplicationInfo().sourceDir);
        check(mainCookie>0 && ((Integer)addPath.invoke(extraPaths,ctx.getApplicationInfo().sourceDir))==mainCookie &&
            ((Integer)addPath.invoke(extraPaths,"/outside/unavailable.apk"))==0,"資產索引和工作階段界線");
        android.content.res.XmlResourceParser mainManifest=extraPaths.openXmlResourceParser(mainCookie,"AndroidManifest.xml");
        check(mainManifest.next()==org.xmlpull.v1.XmlPullParser.START_DOCUMENT &&
              mainManifest.nextTag()==org.xmlpull.v1.XmlPullParser.START_TAG && "manifest".equals(mainManifest.getName()) &&
            ctx.getPackageName().equals(mainManifest.getAttributeValue(null,"package")),"資產管理器讀取二進位清單");
        mainManifest.close();
        java.io.File moduleFile=new java.io.File(ctx.getCacheDir(),"module.zip");
        java.util.zip.ZipFile outerZip=new java.util.zip.ZipFile(ctx.getApplicationInfo().sourceDir);
        java.io.InputStream moduleStream=outerZip.getInputStream(outerZip.getEntry("test/nested.zip"));
        java.io.FileOutputStream moduleOut=new java.io.FileOutputStream(moduleFile);
        byte[] moduleBuffer=new byte[1024];
        for (int n; (n=moduleStream.read(moduleBuffer))>0;) moduleOut.write(moduleBuffer,0,n);
        moduleOut.close(); moduleStream.close(); outerZip.close();
        checkZipStream(moduleFile);
        java.util.zip.ZipFile moduleZip=new java.util.zip.ZipFile(moduleFile);
        java.util.Enumeration<? extends java.util.zip.ZipEntry> moduleList=moduleZip.entries();
        check(moduleZip.size()==3 && "AndroidManifest.xml".equals(moduleList.nextElement().getName())
                && moduleList.nextElement().isDirectory(),"壓縮檔目錄及項目順序");
        java.util.zip.ZipEntry moduleValue=moduleList.nextElement();
        java.io.InputStream valueStream=moduleZip.getInputStream(moduleValue);
        check(moduleValue.getSize()==1 && valueStream.read()=='X' && !moduleList.hasMoreElements()
                && moduleZip.getEntry("../data/value")==null,"私有壓縮檔範圍與項目讀取");
        valueStream.close(); moduleZip.close();
        try { moduleZip.size(); throw new AssertionError("關閉後不應讀取壓縮檔"); }
        catch (IllegalStateException expected) {}
        int nestedCookie=(Integer)addPath.invoke(extraPaths,moduleFile.getAbsolutePath());
        check(nestedCookie>0 && nestedCookie!=mainCookie,"私有資產索引");
        android.content.res.XmlResourceParser nestedManifest=extraPaths.openXmlResourceParser(nestedCookie,"AndroidManifest.xml");
        check(nestedManifest.next()==org.xmlpull.v1.XmlPullParser.START_DOCUMENT &&
                nestedManifest.nextTag()==org.xmlpull.v1.XmlPullParser.START_TAG &&
                ctx.getPackageName().equals(nestedManifest.getAttributeValue(null,"package")),"私有模組清單");
        nestedManifest.close();
        extraPaths.close();
        check(moduleFile.delete(),"清除私有模組");
        android.content.UriMatcher uriRoutes = new android.content.UriMatcher(-1);
        uriRoutes.addURI("demo","/item/#",10);
        uriRoutes.addURI("demo","item/*",11);
        uriRoutes.addURI("demo",null,12);
        uriRoutes.addURI("demo","item/#",13);
        android.net.Uri opaque=android.net.Uri.fromParts("demo","/a?x#","片 段");
        check(opaque.isOpaque() && opaque.getPath()==null && "/a?x#".equals(opaque.getSchemeSpecificPart()) &&
            "片 段".equals(opaque.getFragment()) && opaque.toString().startsWith("demo:%2Fa%3Fx%23#") &&
            "demo:abc".equals(android.net.Uri.fromParts("demo","abc",null).toString()),"不透明 URI 組合和編碼");
        check(uriRoutes.match(android.net.Uri.parse("content://demo/item/%31?a=1"))==13 &&
              uriRoutes.match(android.net.Uri.parse("content://demo/item/xyz"))==11 &&
              uriRoutes.match(android.net.Uri.parse("content://demo"))==12 &&
              uriRoutes.match(android.net.Uri.parse("content://demo/item"))==-1 &&
              uriRoutes.match(android.net.Uri.parse("content://other/item/3"))==-1,"URI 比對樹和分支順序");
        check(String.format("%b/%B/%.3b/%b",false,true,null,0).equals("false/TRUE/fal/true"),
            "布林格式與空參數");
        android.webkit.WebView.setDataDirectorySuffix("separate");
        try {
            android.webkit.WebView.setDataDirectorySuffix("a/b");
            throw new AssertionError("後綴不可含有目錄分隔符");
        } catch(IllegalArgumentException expected) {}
        java.util.Set<Integer> proxySet = new java.util.AbstractSet<Integer>() {
            private final java.util.Set<Integer> backing = new java.util.HashSet<>();
            public boolean add(Integer v){ return backing.add(v); }
            public int size(){return backing.size();}
            public java.util.Iterator<Integer> iterator(){return backing.iterator();}
        };
        check(proxySet.addAll(java.util.Arrays.asList(3,4,3)) &&
            !proxySet.addAll(java.util.Arrays.asList(4,3)) && proxySet.size()==2,
            "抽象集合應呼叫子類別 add");
        java.io.File specialPath = new java.io.File(ctx.getCacheDir(),"中文 a#b?c");
        android.net.Uri encodedFile = android.net.Uri.fromFile(specialPath);
        check(encodedFile.toString().startsWith("file:///") &&
              encodedFile.toString().endsWith("%E4%B8%AD%E6%96%87%20a%23b%3Fc") &&
              specialPath.getAbsolutePath().equals(encodedFile.getPath()) &&
              encodedFile.getFragment()==null && encodedFile.getQuery()==null,"檔案 URI 編碼");
        java.io.File generated = java.io.File.createTempFile("tst",null);
        java.io.File secondTemp = java.io.File.createTempFile("tst",".dat",ctx.getCacheDir());
        check(generated.isFile() && !generated.equals(secondTemp) && generated.getName().endsWith(".tmp")
            && secondTemp.isFile() && secondTemp.getName().endsWith(".dat"),"暫存檔名稱或類型錯誤");
        android.system.Os.chmod(generated.getAbsolutePath(),0400);
        android.system.StructStat beforeMode=android.system.Os.stat(generated.getAbsolutePath());
        check(android.system.OsConstants.S_ISREG(beforeMode.st_mode) &&
              beforeMode.st_uid==android.os.Process.myUid() && (beforeMode.st_mode&0777)==0400 &&
              generated.canRead() && !generated.canWrite(),"私人檔案讀取模式");
        android.system.Os.chmod(generated.getAbsolutePath(),0600);
        android.system.StructStat afterMode=android.system.Os.stat(generated.getAbsolutePath());
        check(beforeMode.st_ino==afterMode.st_ino && (afterMode.st_mode&0777)==0600 &&
              generated.canWrite() && generated.delete() && secondTemp.delete(),"私人檔案還原及清理");
        java.io.File deDir=new java.io.File(ctx.getApplicationInfo().deviceProtectedDataDir);
        check(deDir.equals(ctx.createDeviceProtectedStorageContext().getDataDir()) &&
              android.system.OsConstants.S_ISDIR(android.system.Os.stat(deDir.getAbsolutePath()).st_mode),
              "裝置儲存區的應用程式目錄");
        try {
            android.system.Os.chmod(generated.getAbsolutePath(),0600);
            throw new AssertionError("已刪除檔案不應可更改存取權");
        } catch(android.system.ErrnoException error) {
            check(error.errno==android.system.OsConstants.ENOENT,"錯誤的檔案狀態");
        }
        check(new StringBuilder("a🐕ba").indexOf("b")==3 &&
            new StringBuffer("a🐕ba").lastIndexOf("a",3)==0,"可變字串 UTF-16 索引");
        Context migration = ctx.createDeviceProtectedStorageContext();
        ctx.getSharedPreferences("move",0).edit().putInt("m",37).commit();
        migration.getSharedPreferences("move",0).edit().putBoolean("old",true).commit();
        check(migration.moveSharedPreferencesFrom(ctx,"move") &&
            ctx.getSharedPreferences("move",0).getAll().isEmpty() &&
            migration.getSharedPreferences("move",0).getInt("m",0)==37 &&
            !migration.getSharedPreferences("move",0).contains("old") &&
            migration.moveSharedPreferencesFrom(ctx,"move") &&
            migration.getSharedPreferences("move",0).getInt("m",0)==37 &&
            migration.deleteSharedPreferences("move") &&
            migration.getSharedPreferences("move",0).getAll().isEmpty(),"搬移及刪除儲存區的偏好設定");
        check(ctx.getMenuInflater()!=null && ctx.getMenuInflater()==ctx.getMenuInflater() &&
            !ctx.onCreatePanelMenu(android.view.Window.FEATURE_CONTEXT_MENU,null) &&
            ctx.onCreatePanelMenu(android.view.Window.FEATURE_OPTIONS_PANEL,null) &&
            ctx.onPreparePanel(android.view.Window.FEATURE_OPTIONS_PANEL,null,null) &&
            ctx.onCreatePanelView(android.view.Window.FEATURE_OPTIONS_PANEL)==null,"選單面板回呼");
        android.widget.FrameLayout stateRoot=new android.widget.FrameLayout(ctx);
        android.widget.EditText stateEdit=new android.widget.EditText(ctx);
        android.widget.CheckBox stateCheck=new android.widget.CheckBox(ctx);
        android.widget.CheckBox stateSkip=new android.widget.CheckBox(ctx);
        stateEdit.setId(8661);stateCheck.setId(8662);stateSkip.setId(8663);
        stateRoot.addView(stateEdit);stateRoot.addView(stateCheck);stateRoot.addView(stateSkip);
        stateEdit.setText("測試文字");stateCheck.setChecked(true);stateSkip.setChecked(true);
        stateSkip.setSaveFromParentEnabled(false);
        android.util.SparseArray<android.os.Parcelable> stateBag=new android.util.SparseArray<>();
        stateRoot.saveHierarchyState(stateBag);
        check(stateBag.size()==2&&stateBag.get(8663)==null,"保存子檢視");
        stateEdit.setText("changed");stateCheck.setChecked(false);stateSkip.setChecked(false);
        stateRoot.restoreHierarchyState(stateBag);
        check("測試文字".equals(stateEdit.getText().toString())&&stateCheck.isChecked()&&!stateSkip.isChecked(),"還原控制項狀態");
        stateEdit.setSaveEnabled(false);
        stateBag.clear();
        stateRoot.saveHierarchyState(stateBag);
        check(stateBag.size()==1&&stateBag.get(8662)!=null,"停用狀態保存");
        android.view.animation.Animation opacity=android.view.animation.AnimationUtils.loadAnimation(ctx,R.anim.opacity);
        android.view.animation.Transformation tick=new android.view.animation.Transformation();
        opacity.setStartTime(1000);
        check(opacity.getDuration()==120 && opacity.getStartOffset()==20 && opacity.getFillAfter()
             && opacity.getTransformation(1080,tick) && Math.abs(tick.getAlpha()-0.5f)<0.001f, "XML 檢視動畫");
        android.view.animation.Animation zoom=android.view.animation.AnimationUtils.loadAnimation(ctx,R.anim.zoom);
        zoom.initialize(120,80,240,160);
        zoom.setStartTime(300);
        tick.clear();
        check(zoom.getDuration()==120&&zoom.getTransformation(330,tick)&&Math.abs(tick.getAlpha()-0.5f)<0.001f,"組合動畫時間");
        float[] corners={0,0,120,80};
        tick.getMatrix().mapPoints(corners);
        check(Math.abs(corners[0]-45)<0.01f && Math.abs(corners[1]-30)<0.01f &&
              Math.abs(corners[2]-75)<0.01f && Math.abs(corners[3]-50)<0.01f, "組合動畫中心與比例");
        android.widget.TextView sampleLabel = new android.widget.TextView(ctx);
        check(!sampleLabel.isShown() && sampleLabel.getWindowVisibility()==android.view.View.GONE,"未掛載的檢視");
        sampleLabel.setTextAppearance(ctx,R.style.LabelBase);
        check(sampleLabel.getCurrentTextColor()==0xff112233 && sampleLabel.getTextSize()==19f, "文字外觀");
        android.graphics.drawable.Drawable filtered = new android.graphics.drawable.ColorDrawable(0xffffffff);
        android.graphics.ColorFilter iconFilter = new android.graphics.PorterDuffColorFilter(0xff223344,android.graphics.PorterDuff.Mode.SRC_IN);
        filtered.setTint(0xff010203);
        filtered.setColorFilter(iconFilter);
        check(filtered.getColorFilter()==iconFilter,"圖像濾鏡參照");
        filtered.clearColorFilter();
        check(filtered.getColorFilter()==null,"清除圖像濾鏡");
        java.util.Locale deviceLanguage=java.util.Locale.getDefault();
        String langCode=deviceLanguage.getLanguage();
        String countryCode=deviceLanguage.getCountry();
        String expectedResource="zh".equals(langCode) && "TW".equals(countryCode) ? "繁體" :
            "zh".equals(langCode) && "CN".equals(countryCode) ? "简体" :
            "ja".equals(langCode) ? "日本語" : "ko".equals(langCode) ? "한국어" : "default";
        check(deviceLanguage.equals(ctx.getResources().getConfiguration().locale) &&
              deviceLanguage.equals(android.os.LocaleList.getDefault().get(0)) &&
              expectedResource.equals(ctx.getString(R.string.language_probe)),"系統語系與多語資源");
        sampleLabel.setTextColor(0);
        sampleLabel.setTextAppearance(R.style.LabelChild);
        check(sampleLabel.getCurrentTextColor()==0xff112233 && sampleLabel.getCurrentHintTextColor()==0xff445566 &&
              sampleLabel.isAllCaps() && sampleLabel.getTypeface().isBold(), "文字外觀繼承");
        check(!ctx.getPackageManager().isInstantApp() &&
                !ctx.getPackageManager().isInstantApp(ctx.getPackageName()),"完整 APK 身分");
        check(Long.valueOf(-128L)==Long.valueOf(-128L) && Long.valueOf(127L)==Long.valueOf(127L) &&
                Long.valueOf(-128L).longValue()==-128L,"長整數裝箱快取範圍");
        java.util.Locale variantPlace=new java.util.Locale("EN","us","POSIX");
        java.util.Locale oldCalendar=new java.util.Locale("ja","JP","JP");
        check(variantPlace.getCountry().equals("US") && variantPlace.getVariant().equals("POSIX") &&
                variantPlace.toLanguageTag().equals("en-US-POSIX") && oldCalendar.getScript().isEmpty() &&
                oldCalendar.toLanguageTag().equals("ja-JP-u-ca-japanese-x-lvariant-JP") &&
                new java.util.Locale("de","","1996").toLanguageTag().equals("de-1996"),"語系變體與舊日曆");
        android.media.AudioManager audioSessions=(android.media.AudioManager)ctx.getSystemService(Context.AUDIO_SERVICE);
        int sessionOne=audioSessions.generateAudioSessionId(), sessionTwo=audioSessions.generateAudioSessionId();
        check(sessionOne>0 && sessionTwo>0 && sessionOne!=sessionTwo,"混音器產生獨立工作階段編號");
        Matrix mapping=new Matrix();
        android.graphics.RectF originalBox=new android.graphics.RectF(1,2,5,9);
        android.graphics.RectF mappedBox=new android.graphics.RectF();
        mapping.setRotate(90f);
        mapping.postTranslate(12f,3f);
        check(mapping.mapRect(mappedBox,originalBox) && mappedBox.left==3f && mappedBox.right==10f &&
                mappedBox.top==4f && mappedBox.bottom==8f && originalBox.left==1f,"直角旋轉後取包圍矩形");
        float[] directions={1f,2f};
        mapping.mapVectors(directions);
        check(directions[0]==-2f && directions[1]==1f,"向量忽略平移");
        mapping.setScale(-2f,3f);
        check(mapping.mapRect(originalBox) && originalBox.top==6f && originalBox.right==-2f &&
                originalBox.left==-10f && originalBox.bottom==27f,"反向縮放與原位映射");
        mapping.setSkew(2f,0f);
        check(!mapping.mapRect(originalBox) && originalBox.left==2f && originalBox.right==52f,"斜切包圍矩形");
        View shifted=new View(ctx);
        shifted.layout(2,3,12,19);
        shifted.offsetTopAndBottom(-8);
        shifted.offsetLeftAndRight(-4);
        check(shifted.getTop()==-5 && shifted.getLeft()==-2 && shifted.getRight()==8 &&
                shifted.getBottom()==11 && shifted.getWidth()==10 && shifted.getHeight()==16,"負方向位移保留寬高");
        class SizingGroup extends android.view.ViewGroup {
            SizingGroup(Activity a){super(a);}
            protected void onLayout(boolean changed,int l,int t,int r,int b){}
            void checkSizes(){
                int x=View.MeasureSpec.makeMeasureSpec(100,View.MeasureSpec.EXACTLY);
                int y=View.MeasureSpec.makeMeasureSpec(80,View.MeasureSpec.EXACTLY);
                setPadding(3,4,7,6);
                View child=new View(getContext());
                MarginLayoutParams lp=new MarginLayoutParams(-1,-2);
                lp.setMargins(2,3,4,5);
                addView(child,lp);
                child.setVisibility(View.INVISIBLE);
                View skipped=new View(getContext());
                addView(skipped,new MarginLayoutParams(40,30));
                skipped.setVisibility(View.GONE);
                measureChildren(x,y);
                check(child.getMeasuredWidth()==90 && child.getMeasuredHeight()==70 &&
                        skipped.getMeasuredWidth()==0,"批次量測略過 GONE 並保留 INVISIBLE");
                measureChildWithMargins(child,x,8,y,10);
                check(child.getMeasuredWidth()==76 && child.getMeasuredHeight()==52,"量測扣除已使用空間與邊距");
            }
        }
        new SizingGroup(ctx).checkSizes();
        android.view.View spaced=new android.view.View(ctx);
        spaced.setPaddingRelative(11,12,13,14);
        spaced.setLayoutDirection(android.view.View.LAYOUT_DIRECTION_RTL);
        check(spaced.isPaddingRelative() && spaced.getPaddingLeft()==13 && spaced.getPaddingRight()==11 &&
                spaced.getPaddingStart()==11 && spaced.getPaddingEnd()==13 && spaced.getPaddingTop()==12 &&
                spaced.getPaddingBottom()==14,"相對內距反轉");
        spaced.setPadding(3,5,7,9);
        check(!spaced.isPaddingRelative() && spaced.getPaddingStart()==7 && spaced.getPaddingEnd()==3,
                "切回實體內距");
        spaced.setLayoutDirection(android.view.View.LAYOUT_DIRECTION_LTR);
        check(spaced.getPaddingStart()==3 && spaced.getPaddingEnd()==7,"內距依方向解析");
        android.widget.TextView singleLine=new android.widget.TextView(ctx);
        check(singleLine.isSaveEnabled() && singleLine.isSaveFromParentEnabled(),"預設儲存旗標");
        singleLine.setSaveFromParentEnabled(false);
        check(singleLine.isSaveEnabled() && !singleLine.isSaveFromParentEnabled(),"父層儲存旗標獨立");
        singleLine.setSingleLine();
        check(singleLine.getMinLines()==1 && singleLine.getMaxLines()==1,"單行文字");
        singleLine.setSingleLine(false);
        check(singleLine.getMaxLines()==Integer.MAX_VALUE,"恢復多行文字");
        android.widget.TextView aligned=new android.widget.TextView(ctx);
        check(aligned.getGravity()==(android.view.Gravity.TOP|android.view.Gravity.START),"預設文字對齊");
        aligned.setGravity(android.view.Gravity.END);
        check(aligned.getGravity()==(android.view.Gravity.TOP|android.view.Gravity.END),"單軸對齊補足垂直方向");
        aligned.setGravity(android.view.Gravity.CENTER);
        check(aligned.getGravity()==android.view.Gravity.CENTER,"兩軸置中");
        int exactSize=android.view.View.MeasureSpec.makeMeasureSpec(120,android.view.View.MeasureSpec.EXACTLY);
        check(android.view.ViewGroup.getChildMeasureSpec(exactSize,20,-1)==0x40000064 &&
            android.view.ViewGroup.getChildMeasureSpec(exactSize,20,-2)==0x80000064 &&
            android.view.ViewGroup.getChildMeasureSpec(0x80000004,8,-1)==0x80000000 &&
            android.view.ViewGroup.getChildMeasureSpec(120,20,-2)==100 &&
            android.view.ViewGroup.getChildMeasureSpec(120,20,31)==0x4000001f,"子檢視量測規格");
        android.appwidget.AppWidgetManager widgetService=android.appwidget.AppWidgetManager.getInstance(ctx);
        check(widgetService==ctx.getSystemService(android.appwidget.AppWidgetManager.class)
            && widgetService.getInstalledProviders().isEmpty() && widgetService.getAppWidgetOptions(99).isEmpty()
            && !widgetService.isRequestPinAppWidgetSupported(),"工作階段尚未綁定桌面小工具");
        File observedDirectory = new File(ctx.getFilesDir(),"observed");
        check(observedDirectory.mkdir(),"建立監看目錄");
        LinkedBlockingQueue<String> fileChanges=new LinkedBlockingQueue<>();
        android.os.FileObserver filesListener=new android.os.FileObserver(observedDirectory.getPath(),
            android.os.FileObserver.CREATE | android.os.FileObserver.DELETE | android.os.FileObserver.MOVED_TO | android.os.FileObserver.CLOSE_WRITE) {
            @Override public void onEvent(int mask,String path) {
                check(Thread.currentThread()!=Looper.getMainLooper().getThread(),"監看工作不能阻塞主執行緒");
                fileChanges.add(mask+"-"+path);
            }
        };
        filesListener.startWatching();
        filesListener.startWatching();
        File createdFile = new File(observedDirectory,"source");
        java.io.FileOutputStream changeStream = new java.io.FileOutputStream(createdFile);
        changeStream.write(4);
        changeStream.close();
        File renamedFile = new File(observedDirectory,"dest");
        check(createdFile.renameTo(renamedFile) && renamedFile.delete(),"移動及刪除監看的檔案");
        check("256-source".equals(fileChanges.take()) && "8-source".equals(fileChanges.take()) &&
            "128-dest".equals(fileChanges.take()) && "512-dest".equals(fileChanges.take()),"檔案監看事件與遮罩");
        filesListener.stopWatching();
        check(createdFile.createNewFile() && fileChanges.poll(2,TimeUnit.MILLISECONDS)==null,"停止監看");
        check(createdFile.delete() && observedDirectory.delete(),"清除監看測試檔案");
        checkVolumes(ctx);
        legacyHttp();
        final android.graphics.SurfaceTexture texture=new android.graphics.SurfaceTexture(false);
        texture.setDefaultBufferSize(4,3);
        final android.view.Surface surface=new android.view.Surface(texture);
        check(surface.isValid() && !texture.isReleased(),"已建立軟體 Surface");
        final android.os.Handler delivery=new android.os.Handler(ctx.getMainLooper());
        texture.setOnFrameAvailableListener(new android.graphics.SurfaceTexture.OnFrameAvailableListener(){
            public void onFrameAvailable(android.graphics.SurfaceTexture src){
                check(src==texture,"畫格來源");
                surfaceEvents++;
            }
        },delivery);
        final android.graphics.Bitmap firstCopy=android.graphics.Bitmap.createBitmap(4,3,android.graphics.Bitmap.Config.ARGB_8888);
        final android.graphics.Bitmap nextCopy=android.graphics.Bitmap.createBitmap(2,2,android.graphics.Bitmap.Config.ARGB_8888);
        android.view.PixelCopy.OnPixelCopyFinishedListener copiedFrame=new android.view.PixelCopy.OnPixelCopyFinishedListener(){
            public void onPixelCopyFinished(int code){
                check(code==android.view.PixelCopy.SUCCESS,"畫格像素複製");
                surfaceEvents+=10;
                if(surfaceEvents==22){
                    check(firstCopy.getPixel(2,1)==0xff991122 && nextCopy.getPixel(1,0)==0xff4477cc,"畫格呈交與縮放");
                    surface.release();
                    check(!surface.isValid() && !texture.isReleased(),"畫格來源與輸出分別釋放");
                    texture.release();
                    check(texture.isReleased(),"紋理釋放");
                }
            }
        };
        android.graphics.Canvas locked=surface.lockCanvas(null);
        check(locked.getWidth()==4 && locked.getHeight()==3,"畫格尺寸");
        locked.drawColor(0xff991122);
        surface.unlockCanvasAndPost(locked);
        locked=surface.lockCanvas(null);
        locked.drawColor(0xff4477cc);
        android.view.PixelCopy.request(surface,firstCopy,copiedFrame,delivery);
        surface.unlockCanvasAndPost(locked);
        android.view.PixelCopy.request(surface,nextCopy,copiedFrame,delivery);
        check(surfaceEvents==0,"畫格回呼必須經過 Handler");
        android.content.IntentFilter actions=new android.content.IntentFilter();
        actions.addAction("org.test.REFRESH");
        actions.addAction("org.test.REFRESH");
        actions.addCategory("local");
        {
            android.content.IntentFilter links=new android.content.IntentFilter(actions);
            check("local".equals(links.categoriesIterator().next()) && links.schemesIterator()==null
                    && links.authoritiesIterator()==null && links.pathsIterator()==null,"空篩選條件");
            android.content.IntentFilter packages = new android.content.IntentFilter();
            packages.addDataScheme("package");
            check(packages.schemeSpecificPartsIterator()==null,"空的 URI 特定部分");
            packages.addDataSchemeSpecificPart("org.example.app",android.os.PatternMatcher.PATTERN_LITERAL);
            android.content.IntentFilter copiedPackages = new android.content.IntentFilter(packages);
            check(copiedPackages.countDataSchemeSpecificParts()==1
                && copiedPackages.getDataSchemeSpecificPart(0).getType()==0
                && "org.example.app".equals(copiedPackages.schemeSpecificPartsIterator().next().getPath())
                && copiedPackages.hasDataSchemeSpecificPart("org.example.app")
                && !copiedPackages.hasDataSchemeSpecificPart("org.example.app.demo")
                && copiedPackages.matchData(null,"package",android.net.Uri.parse("package:org.example%2Eapp"))>0
                && copiedPackages.matchData(null,"package",android.net.Uri.parse("package:org.example.other"))==android.content.IntentFilter.NO_MATCH_DATA,
                "套件廣播篩選與複製");
            links.addDataScheme("https");
            links.addDataAuthority("*.example.org","8080");
            links.addDataPath("/頻道/",android.os.PatternMatcher.PATTERN_PREFIX);
            android.net.Uri matchUri=android.net.Uri.parse("https://news.example.org:8080/%E9%A0%BB%E9%81%93/12");
            check(links.hasDataPath("/頻道/12") && links.getDataPath(0).match("/頻道/12")
                && links.authoritiesIterator().next().getPort()==8080 && links.getDataPath(0).getType()==1
                && "https".equals(links.schemesIterator().next())
                && links.matchData(null,"https",matchUri)==(android.content.IntentFilter.MATCH_CATEGORY_PATH|android.content.IntentFilter.MATCH_ADJUSTMENT_NORMAL)
                && links.matchData("text/plain","https",matchUri)==android.content.IntentFilter.NO_MATCH_TYPE
                && links.matchData(null,"https",android.net.Uri.parse("https://news.example.org/頻道/12"))==android.content.IntentFilter.NO_MATCH_DATA
                && links.matchData(null,"https",android.net.Uri.parse("https://news.example.org:8080/other"))==android.content.IntentFilter.NO_MATCH_DATA,
                "廣播網址條件");
        }
        check(actions.countActions()==1 && actions.hasAction("org.test.REFRESH") && actions.hasCategory("local"),
            "廣播動作和類別");
        android.content.BroadcastReceiver receiver=new android.content.BroadcastReceiver(){
            public void onReceive(Context source,android.content.Intent event) {
                check(source==ctx && "org.test.REFRESH".equals(event.getAction()) && event.getIntExtra("seq",-1)==12,
                    "本機事件的內容快照");
                localBroadcasts++;
                source.unregisterReceiver(this);
            }
        };
        ctx.registerReceiver(receiver,actions,"android.permission.WAKE_LOCK",null);
        ctx.registerReceiver(new android.content.BroadcastReceiver(){
            public void onReceive(Context source,Intent event){throw new AssertionError("未授權的發送者");}
        },actions,"org.example.DENIED",null,0);
        ctx.sendBroadcast(new Intent("org.test.REFRESH"),"org.example.DENIED");
        ctx.sendBroadcast(new android.content.Intent("org.test.REFRESH").addCategory("external"));
        long stamp=0x7fedcba987654321L;
        android.content.Intent envelope=new android.content.Intent();
        check(envelope.getLongExtra("stamp",stamp)==stamp && envelope.putExtra("stamp",stamp)==envelope &&
                envelope.putExtra("weight",-2.75).getLongExtra("stamp",0)==stamp &&
                envelope.getDoubleExtra("weight",0)==-2.75 && envelope.getLongExtra("weight",-stamp)==-stamp &&
                new android.content.Intent(envelope).getExtras().getLong("stamp")==stamp,
                "Intent 保留 64 位元資料與不同型別的預設值");
        android.content.Intent event=new android.content.Intent("org.test.REFRESH").addCategory("local").putExtra("seq",12);
        int imm=android.app.PendingIntent.FLAG_IMMUTABLE;
        android.app.PendingIntent deferred=android.app.PendingIntent.getBroadcast(ctx,4,event,imm);
        event.putExtra("seq",13);
        check(deferred.equals(android.app.PendingIntent.getBroadcast(ctx,4,event,
            imm|android.app.PendingIntent.FLAG_NO_CREATE)),"額外資料不參與待送意圖識別");
        android.app.AlarmManager alarm=ctx.getSystemService(android.app.AlarmManager.class);
        alarm.set(android.app.AlarmManager.ELAPSED_REALTIME,0,deferred);
        alarm.cancel(deferred);
        alarm.setInexactRepeating(android.app.AlarmManager.ELAPSED_REALTIME,0,60000L,deferred);
        alarm.setRepeating(android.app.AlarmManager.ELAPSED_REALTIME,0,60000L,deferred);
        alarm.cancel(deferred);
        alarm.setWindow(android.app.AlarmManager.ELAPSED_REALTIME,0,30000L,deferred);
        alarm.setExact(android.app.AlarmManager.ELAPSED_REALTIME,0,deferred);
        android.app.PendingIntent revoked=android.app.PendingIntent.getBroadcast(ctx,5,event,imm);
        revoked.cancel();
        check(android.app.PendingIntent.getBroadcast(ctx,5,event,imm|android.app.PendingIntent.FLAG_NO_CREATE)==null,"取消待送意圖");
        try { revoked.send();check(false,"已取消事件不可發送"); }
        catch(android.app.PendingIntent.CanceledException expected) { }
        final android.media.AudioManager mixer=(android.media.AudioManager)ctx.getSystemService(Context.AUDIO_SERVICE);
        android.media.AudioDeviceInfo[] outputs=mixer.getDevices(android.media.AudioManager.GET_DEVICES_OUTPUTS);
        check(outputs.length==1 && outputs[0].isSink() && !outputs[0].isSource() &&
              outputs[0].getType()==android.media.AudioDeviceInfo.TYPE_BUILTIN_SPEAKER &&
              outputs[0].getEncodings()[0]==android.media.AudioFormat.ENCODING_PCM_16BIT &&
              outputs[0].getChannelCounts()[0]==2 && outputs[0].getSampleRates()[0]==48000 &&
              mixer.getDevices(android.media.AudioManager.GET_DEVICES_INPUTS).length==0,"混音器端點和格式");
        final int outputId=outputs[0].getId();
        android.media.AudioDeviceCallback listener=new android.media.AudioDeviceCallback(){
            @Override public void onAudioDevicesAdded(android.media.AudioDeviceInfo[] devices){
                check(devices.length==1 && devices[0].getId()==outputId,"輸出端點識別碼");
                audioEvents++;
            }
        };
        mixer.registerAudioDeviceCallback(listener,null);
        mixer.unregisterAudioDeviceCallback(listener);
        mixer.registerAudioDeviceCallback(listener,new android.os.Handler(ctx.getMainLooper()));
        mixer.registerAudioDeviceCallback(listener,null);
        check(audioEvents==0,"混音器回呼不可同步派送");
        check(localBroadcasts==0,"廣播需由事件佇列派送");
        check(ctx.getBaseContext() != null && ctx.getBaseContext() != ctx &&
                new ContextWrapper(ctx).getBaseContext() == ctx, "環境物件沒有連接");
        Context moduleContext=new ContextWrapper(ctx) {
            @Override public Context getApplicationContext(){return this;}
        };
        check(new ContextWrapper(new ContextWrapper(moduleContext)).getApplicationContext()==moduleContext
                && new ContextWrapper(ctx).getApplicationContext()==ctx.getApplicationContext(),
                "多層環境須委派給模組自訂的應用程式");
        Configuration config = new Configuration();
        config.densityDpi = 320;
        Context child = ctx.createConfigurationContext(config);
        config.densityDpi = 480;
        check(child.getResources().getConfiguration().densityDpi == 320 &&
                ctx.getResources().getConfiguration().densityDpi == 160, "資源覆寫互相污染");
        android.util.DisplayMetrics childMetrics = child.getResources().getDisplayMetrics();
        check(childMetrics.density==2f && childMetrics.densityDpi==320, "個別資源密度");
        Configuration updatedConfig=new Configuration(child.getResources().getConfiguration());
        updatedConfig.fontScale=1.25f;
        android.util.DisplayMetrics fromDisplay=new android.util.DisplayMetrics();
        fromDisplay.setTo(childMetrics);
        fromDisplay.widthPixels=222;
        child.getResources().updateConfiguration(updatedConfig,fromDisplay);
        check(child.getResources().getDisplayMetrics()==childMetrics && childMetrics.widthPixels==222 &&
                childMetrics.scaledDensity==2.5f && fromDisplay.scaledDensity==2.0f &&
                android.util.TypedValue.applyDimension(2,4f,childMetrics)==10f &&
                ctx.getResources().getDisplayMetrics().density==1f, "顯示資源更新與字體縮放");
        android.content.ContentResolver resolver=ctx.getContentResolver();
        final int[] contentEvents={0};
        android.database.ContentObserver watch=new android.database.ContentObserver(null) {
            @Override public void onChange(boolean own) {contentEvents[0]+=own ? 100 : 1;}
        };
        android.net.Uri origin=android.net.Uri.parse("content://local/items");
        android.net.Uri changed=android.net.Uri.parse("content://local/items/1?query=aa");
        check(resolver.acquireUnstableContentProviderClient(origin)==null &&
                resolver.acquireContentProviderClient("local")==null,"沒有註冊的內容提供者");
        resolver.registerContentObserver(origin,true,watch);
        resolver.notifyChange(changed,watch);
        resolver.notifyChange(android.net.Uri.parse("content://local/items2"),null);
        resolver.notifyChange(android.net.Uri.parse("content://local/items%2F1"),null);
        resolver.notifyChange(changed,null);
        resolver.unregisterContentObserver(watch);
        resolver.notifyChange(changed,null);
        check(contentEvents[0]==1,"工作階段內容通知、區段與取消");
        final StringBuilder dialogEvents=new StringBuilder();
        android.app.AlertDialog prompt=new android.app.AlertDialog.Builder(ctx).setTitle("test")
                .setCancelable(false).setOnCancelListener(d->dialogEvents.append("C")).create();
        prompt.setOnShowListener(d->dialogEvents.append("S"));
        prompt.setOnDismissListener(d->dialogEvents.append("D"));
        prompt.setCanceledOnTouchOutside(true);
        prompt.show();
        check(prompt.isShowing(),"對話框顯示");
        prompt.cancel();
        prompt.setCanceledOnTouchOutside(false);
        prompt.show();
        prompt.dismiss();
        prompt.dismiss();
        check(!prompt.isShowing() && "SCDSD".equals(dialogEvents.toString()),"對話框回呼與重開");
        String name = ctx.getPackageName();
        PackageManager packages = ctx.getPackageManager();
        android.content.ComponentName reminder=new android.content.ComponentName(name,name+".Reminder");
        android.content.pm.ActivityInfo receiverInfo=packages.getReceiverInfo(reminder,
            PackageManager.MATCH_DISABLED_COMPONENTS|PackageManager.GET_META_DATA);
        check(!receiverInfo.enabled && !receiverInfo.exported && receiverInfo.metaData.getInt("receiver")==49,
            "取得接收器的宣告");
        PackageInfo components=packages.getPackageInfo(name,PackageManager.GET_RECEIVERS|PackageManager.GET_SERVICES|
            PackageManager.GET_ACTIVITIES|PackageManager.GET_PROVIDERS|PackageManager.MATCH_DISABLED_COMPONENTS|
            PackageManager.GET_META_DATA);
        check(components.receivers.length==1 && components.services.length==2 && components.activities.length==3
            && components.providers.length==2 && components.receivers[0].name.equals(receiverInfo.name)
            && !components.receivers[0].enabled && !components.receivers[0].isEnabled() && components.services[0].isEnabled()
            && components.receivers[0].metaData.getInt("receiver")==49
            && components.services[0].applicationInfo==components.applicationInfo &&
            components.services[0].processName.equals(name),"套件清單批次查詢元件");
        check(packages.getPackageInfo(name,PackageManager.GET_RECEIVERS).receivers==null,"預設不列出停用接收器");
        Intent remindQuery=new Intent("org.example.REMIND");
        check(packages.queryBroadcastReceivers(remindQuery,0).isEmpty()
            && packages.queryBroadcastReceivers(remindQuery,PackageManager.MATCH_DISABLED_COMPONENTS).size()==1,
            "停用的接收器與查詢旗標");
        packages.setComponentEnabledSetting(reminder,PackageManager.COMPONENT_ENABLED_STATE_ENABLED,PackageManager.DONT_KILL_APP);
        check(packages.getReceiverInfo(reminder,0).enabled
            && packages.queryBroadcastReceivers(remindQuery,0).get(0).activityInfo.name.equals(name+".Reminder")
            && packages.queryBroadcastReceivers(new Intent().setComponent(reminder),0).size()==1
            && packages.queryBroadcastReceivers(new Intent("org.example.REMIND").setPackage("org.example.absent"),0).isEmpty(),
            "明確及隱含查詢啟用的接收器");
        packages.setComponentEnabledSetting(reminder,PackageManager.COMPONENT_ENABLED_STATE_DEFAULT,PackageManager.DONT_KILL_APP);
        Context localPackage = ctx.createPackageContext(name, Context.CONTEXT_INCLUDE_CODE);
        check(name.equals(localPackage.getPackageName()) && localPackage.getApplicationContext()==ctx.getApplicationContext()
            && localPackage.getFilesDir().getPath().equals(ctx.getFilesDir().getPath()),"本機套件工作階段");
        try {
            ctx.createPackageContext("org.example.absent",0);
            check(false,"未安裝套件不可取得環境");
        } catch(PackageManager.NameNotFoundException expected) { }
        android.app.job.JobScheduler jobs=ctx.getSystemService(android.app.job.JobScheduler.class);
        android.os.PersistableBundle details=new android.os.PersistableBundle();
        details.putInt("seq",17);
        details.putLong("tag",0x323123456789abL);
        android.content.ComponentName worker=new android.content.ComponentName(name,"Worker");
        android.app.job.JobInfo.Builder definition=new android.app.job.JobInfo.Builder(72,worker)
            .setExtras(details).setMinimumLatency(0x100000001L).setRequiresCharging(true);
        android.app.job.JobInfo firstJob=definition.build();
        android.app.job.JobInfo.Builder immediate=new android.app.job.JobInfo.Builder(73,worker)
            .setOverrideDeadline(100).setImportantWhileForeground(true);
        check(immediate.build().isImportantWhileForeground() &&
            !immediate.setImportantWhileForeground(false).build().isImportantWhileForeground(),"前景工作旗標");
        try {
            immediate.setImportantWhileForeground(true).setMinimumLatency(0).build();
            throw new AssertionError();
        } catch (IllegalArgumentException expected) {}
        details.putInt("seq",19);
        check(jobs==ctx.getSystemService(Context.JOB_SCHEDULER_SERVICE) &&
            jobs.schedule(firstJob)==1 && jobs.getPendingJob(72).getService().equals(worker)
            && jobs.getPendingJob(72).getExtras().getInt("seq")==17
            && firstJob.getExtras().getLong("tag")==0x323123456789abL
            && firstJob.getExtras().getLong("seq",-99L)==-99L
            && firstJob.getMinLatencyMillis()==0x100000001L && firstJob.isRequireCharging(),
            "排程條件與資料快照");
        check(jobs.schedule(definition.setRequiresCharging(false).build())==1 &&
            jobs.getAllPendingJobs().size()==1 && !jobs.getPendingJob(72).isRequireCharging() &&
            jobs.getPendingJob(72).getExtras().get("seq").equals(19),"同一工作編號覆寫");
        jobs.cancel(72);
        check(jobs.getAllPendingJobs().isEmpty() && jobs.getPendingJob(72)==null,"取消工作");
        try {
            definition.setPeriodic(900000L).build();
            check(false,"週期與延後條件衝突");
        } catch(IllegalArgumentException expected) { }
        android.content.ComponentName screen=new android.content.ComponentName(name,name+".First$Next");
        check(packages.getComponentEnabledSetting(screen)==PackageManager.COMPONENT_ENABLED_STATE_DEFAULT,"元件原始狀態");
        packages.setComponentEnabledSetting(screen, PackageManager.COMPONENT_ENABLED_STATE_DISABLED,
            PackageManager.DONT_KILL_APP);
        check(packages.getComponentEnabledSetting(screen)==PackageManager.COMPONENT_ENABLED_STATE_DISABLED
            && !packages.getActivityInfo(screen,PackageManager.MATCH_DISABLED_COMPONENTS).enabled,
            "停用元件仍可查詢");
        try{
            packages.getActivityInfo(screen,0);
            check(false,"停用元件不列入一般查詢");
        } catch(PackageManager.NameNotFoundException expected) { }
        packages.setComponentEnabledSetting(screen,PackageManager.COMPONENT_ENABLED_STATE_DEFAULT,PackageManager.DONT_KILL_APP);
        check(packages.getActivityInfo(screen,0).enabled && packages.getApplicationEnabledSetting(name)==0,
            "依清單恢復元件設定");
        check(!ctx.isDeviceProtectedStorage() && !ctx.getApplicationContext().isDeviceProtectedStorage(),"應用程式資料在使用者目錄");
        java.io.File extraFile=new java.io.File(ctx.getCodeCacheDir(),"extra.jar");
        try(android.content.res.AssetFileDescriptor handle=ctx.getAssets().openFd("extra.jar");
                java.io.FileInputStream assetSource=handle.createInputStream()){
            check(handle.getLength()==handle.getDeclaredLength() && handle.getLength()>2 &&
                handle.getStartOffset()==0L && assetSource.getChannel().position()==0L &&
                assetSource.read()==80 && assetSource.read()==75 && assetSource.getChannel().position()==2L,
                "資產描述符共用唯讀位置");
        }
        try{
            ctx.getAssets().openFd("fonts/test.ttf");
            throw new AssertionError("不可直接定位壓縮資產");
        }catch(java.io.FileNotFoundException expected){}
        java.io.InputStream extraStream=ctx.getAssets().open("extra.jar");
        java.io.FileOutputStream extraOutput=new java.io.FileOutputStream(extraFile);
        byte[] transfer=new byte[1024];
        int received;
        while((received=extraStream.read(transfer))!=-1) extraOutput.write(transfer,0,received);
        extraOutput.close();
        extraStream.close();
        ClassLoader parentLoader=ctx.getClassLoader();
        ClassLoader childLoader=new dalvik.system.DexClassLoader(extraFile.getPath(),null,"/no-host-libraries",parentLoader);
        java.io.File pathFile=new java.io.File(ctx.getCodeCacheDir(),"path.jar");
        try(java.io.InputStream input=ctx.getAssets().open("path.jar");
            java.io.FileOutputStream output=new java.io.FileOutputStream(pathFile)) {
            while((received=input.read(transfer))!=-1)output.write(transfer,0,received);
        }
        final int[] passedThrough={0,0};
        ClassLoader pathLoader=new dalvik.system.PathClassLoader("/no-such.jar:"+pathFile.getPath(),"/no-host-libraries",childLoader) {
            protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
                passedThrough[0]++;
                Class<?> found=findLoadedClass(name);
                if(found!=null){resolveClass(found);passedThrough[1]++;return found;}
                try {return findClass(name);}
                catch (ClassNotFoundException missing) {return getParent().loadClass(name);}
            }
        };
        check(extraFile.delete() && pathFile.delete(),"已開啟的 DEX 不再需要原始檔");
        String pathName="org.example.child.PathExtra";
        Class<?> pathType=Class.forName(pathName,true,pathLoader);
        check(pathType.getClassLoader()==pathLoader && pathLoader.loadClass(pathName)==pathType &&
              passedThrough[1]==1,"路徑載入器查找私有類別及已載入的類別");
        try {childLoader.loadClass(pathName);throw new AssertionError("父載入器看見路徑類別");}
        catch(ClassNotFoundException expected){}
        String extraName="org.example.child.Extra";
        Class<?> extraType=childLoader.loadClass(extraName);
        check(pathLoader.getParent()==childLoader && Class.forName(extraName,false,pathLoader)==extraType &&
              passedThrough[0]>0,"自訂路徑載入器找不到時委派給父載入器");
        check(extraType.getClassLoader()==childLoader && childLoader.getParent()==parentLoader &&
            Class.forName(extraName,true,childLoader)==extraType &&
            extraType.getMethod("count").invoke(null).equals(83) &&
            childLoader.loadClass("org.example.navigation.First")==First.class,"子載入器與類別初始化");
        try{
            parentLoader.loadClass(extraName);
            check(false,"子載入器類別不可經父載入器取得");
        }catch(ClassNotFoundException expected){ }
        java.util.ServiceLoader<Runnable> loader=java.util.ServiceLoader.load(Runnable.class,ctx.getClassLoader());
        Iterator<Runnable> servicesIt=loader.iterator();
        check(servicesIt.hasNext() && serviceInstances==0,"延至取用時實例化服務");
        Runnable providerInstance=servicesIt.next();
        check(providerInstance instanceof ServiceExample && !servicesIt.hasNext() &&
            providerInstance==loader.iterator().next() && serviceInstances==1,"服務去重及快取");
        loader.reload();
        check(providerInstance!=loader.iterator().next() && serviceInstances==2,"重建服務");
        Context device=ctx.createDeviceProtectedStorageContext();
        check(device.isDeviceProtectedStorage() && new ContextWrapper(device).isDeviceProtectedStorage() &&
            !device.getFilesDir().getPath().equals(ctx.getFilesDir().getPath()) &&
            !device.getDatabasePath("samples").getPath().equals(ctx.getDatabasePath("samples").getPath()),"區分兩種資料目錄");
        device.getSharedPreferences("separate",0).edit().putInt("value",7).apply();
        check(ctx.createDeviceProtectedStorageContext().getSharedPreferences("separate",0).getInt("value",0)==7
            && !ctx.getSharedPreferences("separate",0).contains("value"),"裝置保護設定隔離");
        java.io.FileOutputStream deviceFile=device.openFileOutput("separate",0);
        deviceFile.write(73);deviceFile.close();
        check(!ctx.getFileStreamPath("separate").exists() && device.openFileInput("separate").read()==73
            && device.deleteFile("separate"),"分離的工作階段檔案");
        screenCapabilities(ctx);
        java.util.Comparator<Integer> descending=java.util.Collections.reverseOrder();
        java.util.List<Integer> scores=java.util.Arrays.asList(4,-5,9,2);
        java.util.Collections.sort(scores,descending);
        check(scores.get(0)==9 && scores.get(3)==-5 && java.util.Collections.min(scores,descending)==9 &&
            java.util.Collections.max(scores)==9 && java.util.Collections.binarySearch(scores,2,descending)==2 &&
            java.util.Collections.binarySearch(scores,3,descending)==-3,"反向比較、極值和搜尋插入點");
        java.util.Comparator<Integer> custom=new java.util.Comparator<Integer>(){
            public int compare(Integer a,Integer b) { return a<b?Integer.MIN_VALUE:a>b?1:0; }
        };
        java.util.Comparator<Integer> inverse=java.util.Collections.reverseOrder(custom);
        check(inverse.compare(5,8)>0 && inverse.compare(8,5)<0 && java.util.Collections.reverseOrder(inverse)==custom,
            "反轉自訂比較器");
        try { java.util.Collections.min(new java.util.ArrayList<Integer>()); check(false,"空集合沒有最小值"); }
        catch (java.util.NoSuchElementException expected) {}
        android.hardware.camera2.CameraManager cameras=ctx.getSystemService(android.hardware.camera2.CameraManager.class);
        check(cameras==ctx.getSystemService(Context.CAMERA_SERVICE) && cameras.getCameraIdList().length==0 &&
              android.hardware.Camera.getNumberOfCameras()==0 && android.hardware.Camera.open()==null &&
              !android.media.CamcorderProfile.hasProfile(android.media.CamcorderProfile.QUALITY_HIGH),"工作階段不存取主機相機");
        try { cameras.getCameraCharacteristics("0");check(false,"不可查詢不存在的鏡頭"); }
        catch (IllegalArgumentException expected) {}
        try { android.hardware.Camera.open(0);check(false,"不可開啟不存在的相機"); }
        catch (RuntimeException expected) {}
        android.hardware.camera2.CameraManager.AvailabilityCallback watcher=
            new android.hardware.camera2.CameraManager.AvailabilityCallback(){};
        cameras.registerAvailabilityCallback(watcher,null);
        cameras.unregisterAvailabilityCallback(watcher);
        check(android.media.MediaCodecList.getCodecCount()==
            new android.media.MediaCodecList(android.media.MediaCodecList.ALL_CODECS).getCodecInfos().length,
            "編解碼器介面應與已實作的端點相符");
        android.telephony.TelephonyManager modem=ctx.getSystemService(android.telephony.TelephonyManager.class);
        android.telephony.PhoneStateListener calls=new android.telephony.PhoneStateListener() {
            public void onCallStateChanged(int state,String number){ throw new IllegalStateException("無電信訂閱"); }
        };
        modem.listen(calls,android.telephony.PhoneStateListener.LISTEN_CALL_STATE);
        modem.listen(calls,android.telephony.PhoneStateListener.LISTEN_NONE);
        android.telephony.TelephonyManager scoped=modem.createForSubscriptionId(7);
        check(scoped!=modem && scoped.getSimCarrierId()==-1 && scoped.getSimCarrierIdName()==null &&
            scoped.getDataState()==android.telephony.TelephonyManager.DATA_DISCONNECTED,"無電信訂閱時的狀態");
        android.media.PlaybackParams playback=new android.media.PlaybackParams();
        try {playback.getSpeed();check(false,"不可讀取未設定的倍速");}
        catch(IllegalStateException expected){}
        check(playback.setSpeed(1.5f).allowDefaults()==playback && playback.getPitch()==1f &&
            playback.getAudioFallbackMode()==0 && playback.getSpeed()==1.5f,"播放參數預設值與保留倍速");
        try {playback.setPitch(-1f);check(false,"不可設定負音高");}
        catch(IllegalArgumentException expected){}
        playback.setPitch(0.75f).setAudioFallbackMode(android.media.PlaybackParams.AUDIO_FALLBACK_MODE_MUTE);
        check(playback.getPitch()==0.75f && playback.getAudioFallbackMode()==1,"音高與無法播放時的靜音選項");
        java.nio.ByteBuffer direct=java.nio.ByteBuffer.allocateDirect(8);
        direct.put(new byte[]{1,2,3,4,5,6}).flip();
        direct.position(1);
        java.nio.ByteBuffer overlap=direct.slice();
        overlap.limit(3);
        direct.position(2);
        direct.put(overlap);
        check(direct.isDirect() && direct.asReadOnlyBuffer().isDirect() && overlap.isDirect() &&
              overlap.position()==3 && direct.position()==5 && direct.get(4)==4,"直接緩衝區重疊寫入");
        direct.position(2);
        direct.compact();
        check(direct.position()==4 && direct.limit()==8 && direct.get(0)==2 && direct.get(3)==6,"壓緊未讀資料");
        try { direct.put(direct); check(false,"同一緩衝區寫入"); } catch(IllegalArgumentException expected){}
        try { direct.asReadOnlyBuffer().compact(); check(false,"唯讀壓緊"); } catch(java.nio.ReadOnlyBufferException expected){}
        android.media.MediaCodec.BufferInfo infoFrame=new android.media.MediaCodec.BufferInfo();
        infoFrame.set(3,42,0x200000001L,4);
        check(infoFrame.offset==3 && infoFrame.size==42 && infoFrame.flags==4 &&
              infoFrame.presentationTimeUs==0x200000001L,"媒體輸入欄位與時間戳");
        android.media.MediaCodec.CryptoInfo header=new android.media.MediaCodec.CryptoInfo();
        int[] clearCounts=new int[]{11};
        header.set(1,clearCounts,null,null,null,0);
        android.media.MediaCodec.CryptoInfo.Pattern layout=new android.media.MediaCodec.CryptoInfo.Pattern(0,0);
        layout.set(2,3);
        header.setPattern(layout);
        check(header.numSubSamples==1 && header.numBytesOfClearData==clearCounts && layout.getEncryptBlocks()==2 &&
              layout.getSkipBlocks()==3,"媒體資料區段描述");
        android.media.MediaFormat stream=android.media.MediaFormat.createVideoFormat("video/test",960,540);
        stream.setLong("durationUs",0x100000002L);
        stream.setByteBuffer("data",direct);
        stream.setFloat("frame-rate",24f);
        check(stream.getInteger("width")==960 && stream.getInteger("height")==540 &&
            stream.getString("mime").equals("video/test") && stream.getByteBuffer("data")==direct &&
            stream.getLong("durationUs")==0x100000002L && stream.getFloat("frame-rate")==24f,"媒體格式型別");
        try {stream.getInteger("frame-rate");check(false,"格式型別不符");} catch(ClassCastException expected){}
        android.util.Range<Integer> levels=android.util.Range.create(2,8);
        android.util.Range<Integer> partial=new android.util.Range<>(4,10);
        check(levels.getLower()==2 && levels.contains(8) && !levels.contains(9) &&
              levels.clamp(0)==2 && levels.clamp(9)==8 && levels.intersect(partial).equals(new android.util.Range<>(4,8)) &&
              levels.extend(partial).contains(partial) && "[2, 8]".equals(levels.toString()) &&
              levels.hashCode()==new android.util.Range<>(2,8).hashCode(),"包含端點與交集");
        try { levels.intersect(9,12);check(false,"交集不可為空"); } catch (IllegalArgumentException expected) {}
        try { new android.util.Range<Integer>(3,2);check(false,"上下限不可顛倒"); } catch(IllegalArgumentException expected) {}
        Number largeBox=Long.valueOf(0x1ffffffffL), negativeBox=Integer.valueOf(-97);
        Number beyond=Double.valueOf(1.0e30), smaller=Float.valueOf(-123.75f);
        check(largeBox.intValue()==-1 && largeBox.shortValue()==-1 && largeBox.floatValue()==(float)0x1ffffffffL &&
             negativeBox.longValue()==-97L && negativeBox.doubleValue()==-97.0 && beyond.intValue()==Integer.MAX_VALUE &&
             beyond.byteValue()==-1 && smaller.longValue()==-123 && Double.valueOf(Double.NaN).intValue()==0,
             "整數低位、浮點截斷與超界");
        java.util.Locale arabic=java.util.Locale.forLanguageTag("ar-SA");
        java.util.Locale traditional=java.util.Locale.forLanguageTag("zh-Hant-TW");
        check(android.text.TextUtils.getLayoutDirectionFromLocale(null)==0 &&
             android.text.TextUtils.getLayoutDirectionFromLocale(arabic)==1 &&
             android.text.TextUtils.getLayoutDirectionFromLocale(java.util.Locale.forLanguageTag("ar-Latn"))==0 &&
             android.text.TextUtils.getLayoutDirectionFromLocale(java.util.Locale.forLanguageTag("az-IR"))==1 &&
             android.text.TextUtils.getLayoutDirectionFromLocale(traditional)==0 &&
             "Hant".equals(traditional.getScript()) && "TW".equals(traditional.getCountry()) &&
             "zh-Hant-TW".equals(traditional.toLanguageTag()),"文字方向、書寫系統和地域");
        android.content.res.Configuration localized=new android.content.res.Configuration();
        localized.setLocale(arabic);
        check(localized.getLayoutDirection()==1 && localized.locale.equals(arabic),"語系決定版面方向");
        localized.setLayoutDirection(traditional);
        check(localized.getLayoutDirection()==0 && localized.locale.equals(arabic),"只改版面方向");
        android.content.pm.PackageManager resolverPM=ctx.getPackageManager();
        Intent link=new Intent(Intent.ACTION_VIEW,android.net.Uri.parse("https://m.example.org:8443/open/123?q=2"));
        check(resolverPM.resolveActivity(link,PackageManager.MATCH_DEFAULT_ONLY)!=null,"合併清單中的網址篩選條件");
        android.content.ComponentName resolvedLink = link.resolveActivity(resolverPM);
        check(resolvedLink != null && resolvedLink.getClassName().equals(link.resolveActivityInfo(resolverPM,0).name),
                "隱式 Intent 解析元件及資料");
        Intent explicitLink = new Intent(ctx,ctx.getClass());
        check(explicitLink.resolveActivity(resolverPM) == explicitLink.getComponent(),
                "明確指定的 Intent 保留元件");
        check(android.text.TextUtils.getTrimmedLength("  A🙂 	")==3
                && android.text.TextUtils.getTrimmedLength("   ")==1,"移除頭尾控制字元及空白");
        link.setData(android.net.Uri.parse("https://m.example.org:8443/watch/%31"));
        check(resolverPM.resolveActivity(link,0)!=null,"路徑樣式");
        link.setData(android.net.Uri.parse("https://m.example.org:80/watch/1"));
        check(resolverPM.resolveActivity(link,0)==null && link.resolveActivity(resolverPM)==null,"通訊埠不同");
        link.setData(android.net.Uri.parse("https://m.example.org:8443/other"));
        check(resolverPM.resolveActivity(link,0)==null,"路徑不符");
        link.setDataAndType(android.net.Uri.parse("content://local/a"),"video/mp4");
        check(resolverPM.resolveActivity(link,0)!=null,"內容媒體類型萬用字元");
        link.setDataAndType(android.net.Uri.parse("https://m.example.org:8443/open/1"),"video/mp4");
        check(resolverPM.resolveActivity(link,0)==null,"不同篩選器條件不可互相拼接");
        Object[] generic=new Object[]{55,"abc","尾"};
        String[] typed=java.util.Arrays.copyOfRange(generic,1,4,String[].class);
        check(typed.getClass()==String[].class && typed.length==3 && typed[0].equals("abc") && typed[1].equals("尾") &&
            typed[2]==null && java.util.Arrays.copyOf(typed,1,Object[].class).getClass()==Object[].class,
            "指定目的類別、複製區間與補空值");
        try {java.util.Arrays.copyOf(generic,3,String[].class);check(false,"不相容的元素");}
        catch (ArrayStoreException expected){}
        java.util.ArrayDeque<String> ends=new java.util.ArrayDeque<>(java.util.Arrays.asList("a","b","a"));
        check(ends.removeLastOccurrence("a") && ends.contains("b") && ends.peekLast().equals("b"),"從尾端移除");
        ends.addAll(java.util.Arrays.asList("a","b"));
        java.util.Iterator<String> reverseIt=ends.descendingIterator();
        check(reverseIt.next().equals("b") && reverseIt.next().equals("a"),"雙端佇列逆序走訪");
        reverseIt.remove();
        check(ends.toArray(new String[0])[1].equals("b") && ends.removeFirstOccurrence("a") && ends.size()==2,"走訪時刪除");
        ends.clear();
        check(ends.isEmpty() && ends.pollLast()==null,"雙端佇列清除");
        final java.util.concurrent.ConcurrentSkipListSet<Integer> orderedJobs=
            new java.util.concurrent.ConcurrentSkipListSet<Integer>(java.util.Collections.<Integer>reverseOrder());
        orderedJobs.addAll(java.util.Arrays.asList(2,5,2,1));
        java.util.Iterator<Integer> snapshotJobs=orderedJobs.iterator();
        check(snapshotJobs.next()==5,"並行有序集合比較器");
        Thread jobWriter=new Thread(new Runnable(){ public void run(){orderedJobs.add(8);} });
        jobWriter.start();
        jobWriter.join();
        snapshotJobs.remove();
        check(orderedJobs.first()==8 && orderedJobs.last()==1 && !orderedJobs.contains(5) && snapshotJobs.next()==2 &&
            orderedJobs.descendingIterator().next()==1,"背景插入和走訪刪除");
        try{orderedJobs.add(null);check(false,"並行有序集合禁止空值");} catch(NullPointerException expected){}
        java.util.concurrent.ConcurrentSkipListMap<Integer,String> orderedPairs=new java.util.concurrent.ConcurrentSkipListMap<>();
        orderedPairs.put(4,"d");
        orderedPairs.put(2,"b");
        check(orderedPairs.firstKey()==2 && orderedPairs.get(4).equals("d"),"並行有序對照表");
        android.support.example.PackagedView packaged=new android.support.example.PackagedView(ctx);
        check(packaged.extra()==23 && android.support.example.PackagedView.calls==1 && packaged.getContext()==ctx &&
            android.view.View.class.isAssignableFrom(packaged.getClass()),"執行套件自帶的支援類別與父類別");
        android.widget.FrameLayout focusGroup=new android.widget.FrameLayout(ctx);
        android.view.View focusChild=new android.view.View(ctx);
        focusGroup.addView(focusChild);
        focusGroup.setFocusable(true);
        focusChild.setFocusable(true);
        focusGroup.setLayoutDirection(android.view.View.LAYOUT_DIRECTION_RTL);
        focusGroup.setFitsSystemWindows(true);
        check(focusGroup.getFitsSystemWindows() && focusChild.getLayoutDirection()==1,"方向繼承與系統視窗設定");
        focusGroup.setDescendantFocusability(android.view.ViewGroup.FOCUS_AFTER_DESCENDANTS);
        check(focusGroup.requestFocus() && focusGroup.getFocusedChild()==focusChild && focusChild.isFocused() &&
              focusGroup.findFocus()==focusChild,"子控制項優先");
        focusGroup.clearFocus();
        focusGroup.setVisibility(android.view.View.INVISIBLE);
        check(!focusGroup.requestFocus() && focusChild.requestFocus(),"隱藏容器內的顯式焦點請求");
        focusGroup.clearFocus();
        focusGroup.setVisibility(android.view.View.VISIBLE);
        focusGroup.setDescendantFocusability(android.view.ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        check(!focusGroup.hasFocus() && !focusChild.requestFocus() && focusGroup.requestFocus() &&
              focusGroup.isFocused(),"禁止子控制項取得焦點");
        focusGroup.clearFocus();
        try {focusGroup.setDescendantFocusability(13);check(false,"焦點順序越界");}
        catch(IllegalArgumentException expected){}
        check(focusGroup.isMotionEventSplittingEnabled(),"多指事件分派預設值");
        focusGroup.setMotionEventSplittingEnabled(false);
        check(!focusGroup.isMotionEventSplittingEnabled(),"多指事件分派設定");
        int[] styleKeys={android.R.attr.windowNoTitle};
        android.content.res.TypedArray styleValues=ctx.obtainStyledAttributes(styleKeys);
        boolean previousStyle=styleValues.hasValue(0);
        packaged.saveAttributeDataForStyleable(ctx,styleKeys,null,styleValues,0,0);
        check(previousStyle==styleValues.hasValue(0),"版面偵錯設定不可消耗屬性");
        styleValues.recycle();
        android.util.TypedValue fraction=new android.util.TypedValue();
        ctx.getResources().getValue(R.fraction.parent_ratio,fraction,true);
        android.content.res.TypedArray proportions=ctx.obtainStyledAttributes(new int[]{R.attr.testRatio});
        check(ctx.getResources().getFraction(R.fraction.own_ratio,40,60)==10f &&
              ctx.getResources().getFraction(R.fraction.parent_ratio,40,60)==30f &&
              fraction.getFraction(40,60)==30f && proportions.getFraction(0,40,60,0)==30f &&
              android.util.TypedValue.complexToFloat(fraction.data)==0.5f,"比例資源計算基準");
        proportions.recycle();
        android.view.View raised=new android.view.View(ctx);
        raised.setTranslationZ(2f);
        android.animation.StateListAnimator buttonState=new android.animation.StateListAnimator();
        android.animation.PropertyValuesHolder depthValue=android.animation.PropertyValuesHolder.ofFloat("translationZ",9f);
        android.animation.PropertyValuesHolder shift=android.animation.PropertyValuesHolder.ofFloat("translationX",0f,5f);
        buttonState.addState(new int[]{android.R.attr.state_pressed,android.R.attr.state_enabled},
             android.animation.ObjectAnimator.ofPropertyValuesHolder(raised,depthValue,shift));
        buttonState.addState(new int[]{-android.R.attr.state_enabled},
             android.animation.ObjectAnimator.ofFloat(raised,"translationZ",0f));
        buttonState.addState(new int[0],android.animation.ObjectAnimator.ofFloat(raised,"translationZ",2f));
        raised.setStateListAnimator(buttonState);
        raised.setPressed(true);
        buttonState.jumpToCurrentState();
        check(raised.getTranslationZ()==9f && raised.getTranslationX()==5f,"按壓狀態與多屬性動畫");
        raised.setEnabled(false);
        buttonState.jumpToCurrentState();
        check(raised.getTranslationZ()==0f,"負向狀態條件");
        raised.setPressed(false);
        raised.setEnabled(true);
        buttonState.jumpToCurrentState();
        check(raised.getTranslationZ()==2f && raised.getStateListAnimator()==buttonState,"還原預設狀態");
        raised.setStateListAnimator(null);
        android.widget.ImageView scaledIcon=new android.widget.ImageView(ctx);
        if(scaledIcon.getScaleType()!=android.widget.ImageView.ScaleType.FIT_CENTER) throw new AssertionError("image default");
        for(android.widget.ImageView.ScaleType mode:android.widget.ImageView.ScaleType.values()){
            scaledIcon.setScaleType(mode);
            if (scaledIcon.getScaleType()!=mode) throw new AssertionError("image scale");
        }
        View outlineTest=new View(ctx);
        outlineTest.layout(8,9,48,59);
        outlineTest.setPadding(1,2,3,4);
        android.graphics.Outline outer=new android.graphics.Outline();
        android.graphics.Rect edgesCheck=new android.graphics.Rect();
        if(outlineTest.getOutlineProvider()!=android.view.ViewOutlineProvider.BACKGROUND) throw new AssertionError("background outline");
        outlineTest.setOutlineProvider(android.view.ViewOutlineProvider.PADDED_BOUNDS);
        outlineTest.getOutlineProvider().getOutline(outlineTest,outer);
        if(!outer.getRect(edgesCheck)||edgesCheck.left!=1||edgesCheck.top!=2||edgesCheck.right!=37||edgesCheck.bottom!=46) throw new AssertionError("padding outline");
        outlineTest.setOutlineProvider(null);
        if(outlineTest.getOutlineProvider()!=null) throw new AssertionError("clear outline");
        android.graphics.drawable.ColorDrawable solid=new android.graphics.drawable.ColorDrawable(0x80ff0011);
        solid.setAlpha(128);
        if(solid.getColor()!=0x40ff0011||solid.getAlpha()!=64) throw new IllegalStateException("alpha");
        solid.setAlpha(255);
        if(solid.getColor()!=0x80ff0011) throw new IllegalStateException("alpha restore");
        View xmlElevated=new View(ctx);
        xmlElevated.setStateListAnimator(android.animation.AnimatorInflater.loadStateListAnimator(ctx,R.animator.select_height));
        xmlElevated.getStateListAnimator().jumpToCurrentState();
        if(xmlElevated.getElevation()!=2.0f) throw new IllegalStateException("state xml");
        xmlElevated.setPressed(true);
        xmlElevated.getStateListAnimator().jumpToCurrentState();
        if(xmlElevated.getElevation()!=7.0f) throw new IllegalStateException("state ref");
        xmlElevated.setPressed(false);
        xmlElevated.getStateListAnimator().jumpToCurrentState();
        if(xmlElevated.getElevation()!=2.0f) throw new IllegalStateException("restore xml");
        android.graphics.Region region=new android.graphics.Region(-2,-1,5,6);
        android.graphics.Path box=new android.graphics.Path();
        box.addRect(1,2,8,8,android.graphics.Path.Direction.CW);
        android.graphics.Region clipped=new android.graphics.Region();
        if(!clipped.setPath(box,region)||!clipped.isRect()||!clipped.contains(1,2)||clipped.contains(5,6)) throw new IllegalStateException("region");
        if(!region.op(clipped, android.graphics.Region.Op.DIFFERENCE)||region.contains(1,2)||!region.contains(0,2)||!region.isComplex()) throw new IllegalStateException("region diff");
        android.graphics.PointF pt=new android.graphics.PointF(1.5f,2);
        pt.offset(1.5f,2);
        android.graphics.PointF copyPt=new android.graphics.PointF();
        copyPt.set(pt);
        if(!pt.equals(3,4)||pt.length()!=5||!copyPt.equals(pt)||copyPt.hashCode()!=pt.hashCode()) throw new IllegalStateException("point");
        android.graphics.drawable.Drawable.ConstantState savedColor=new android.graphics.drawable.Drawable.ConstantState(){
            @Override public android.graphics.drawable.Drawable newDrawable(){ return new android.graphics.drawable.ColorDrawable(0xff662200); }
            @Override public int getChangingConfigurations(){return 0;}
        };
        if(savedColor.canApplyTheme()||((android.graphics.drawable.ColorDrawable)savedColor.newDrawable(ctx.getResources(),ctx.getTheme())).getColor()!=0xff662200) throw new IllegalStateException("constant state");
        android.content.res.ColorStateList selectable=new android.content.res.ColorStateList(
            new int[][]{{-android.R.attr.state_enabled},{android.R.attr.state_pressed},{}},
            new int[]{0xff111111,0xff222222,0xff333333});
        android.widget.EditText stateEditor = new android.widget.EditText(ctx);
        stateEditor.setTextColor(selectable);
        stateEditor.setHintTextColor(selectable);
        stateEditor.setEnabled(false);
        check(stateEditor.getTextColors()==selectable && stateEditor.getHintTextColors()==selectable
                && stateEditor.getCurrentHintTextColor()==0xff111111 && stateEditor.getCurrentTextColor()==0xff111111,
                "停用編輯器時的文字狀態顏色");
        stateEditor.setTextColor(0xff765432);
        check(stateEditor.getTextColors().getDefaultColor()==0xff765432,"替換狀態顏色");
        if(!selectable.isStateful()||selectable.getDefaultColor()!=0xff333333||
           selectable.getColorForState(new int[]{android.R.attr.state_pressed},0)!=0xff111111||
           selectable.withAlpha(32).getColorForState(new int[]{android.R.attr.state_enabled,android.R.attr.state_pressed},0)!=0x20222222||
           selectable.getColorForState(new int[]{android.R.attr.state_enabled},0)!=0xff333333) throw new IllegalStateException("state color");
        int atMost=View.MeasureSpec.makeMeasureSpec(101,View.MeasureSpec.AT_MOST);
        if(View.resolveSize(200,atMost)!=101 || View.resolveSizeAndState(200,atMost,0x2000000)!=0x3000065 ||
           View.resolveSizeAndState(45,atMost,0)!=45||View.getDefaultSize(50,atMost)!=101) throw new IllegalStateException("measure");
        android.widget.FrameLayout implicitFrame=new android.widget.FrameLayout(ctx);
        View plainChild=new View(ctx);
        implicitFrame.addView(plainChild);
        implicitFrame.measure(View.MeasureSpec.makeMeasureSpec(160,View.MeasureSpec.EXACTLY),View.MeasureSpec.makeMeasureSpec(60,View.MeasureSpec.EXACTLY));
        check(plainChild.getMeasuredWidth()==160&&plainChild.getMeasuredHeight()==60,"預設框架內容填滿父容器");
        android.widget.FrameLayout sizing=new android.widget.FrameLayout(ctx);
        sizing.setPadding(2,3,4,5);
        View symbol=new View(ctx);
        android.widget.FrameLayout.LayoutParams iconParams=new android.widget.FrameLayout.LayoutParams(24,24);
        iconParams.setMargins(1,2,3,4);
        sizing.addView(symbol,iconParams);
        sizing.measure(atMost,atMost);
        check(sizing.getMeasuredWidth()==34&&sizing.getMeasuredHeight()==38,"容器依內距、邊距與子尺寸量測");
        android.widget.Space spaceView=new android.widget.Space(ctx);
        spaceView.setMinimumHeight(4);
        spaceView.measure(atMost,atMost);
        check(spaceView.getMeasuredWidth()==0&&spaceView.getMeasuredHeight()==4,"空白檢視最小尺寸");
        android.widget.LinearLayout rowLayout=new android.widget.LinearLayout(ctx);
        rowLayout.setOrientation(android.widget.LinearLayout.HORIZONTAL);
        android.widget.TextView rowText=new android.widget.TextView(ctx);
        rowText.setText("test");
        rowText.measure(atMost,atMost);
        check(rowText.getMeasuredHeight()>0&&rowText.getMeasuredHeight()<101&&rowText.getMeasuredWidth()>0&&rowText.getMeasuredWidth()<101,"文字依內容量測");
        rowLayout.addView(rowText,new android.widget.LinearLayout.LayoutParams(0,-2,1f));
        rowLayout.addView(sizing,new android.widget.LinearLayout.LayoutParams(0,-2,2f));
        rowLayout.measure(View.MeasureSpec.makeMeasureSpec(150,View.MeasureSpec.EXACTLY),atMost);
        check(rowText.getMeasuredWidth()==50&&sizing.getMeasuredWidth()==100
            && rowLayout.getMeasuredHeight()==Math.max(38,rowText.getMeasuredHeight()),"依權重分配剩餘寬度");
        android.widget.FrameLayout touchGate=new android.widget.FrameLayout(ctx);
        View gateChild=new View(ctx);
        gateChild.setFocusable(true);
        touchGate.addView(gateChild);
        touchGate.setTouchscreenBlocksFocus(true);
        if(!touchGate.getTouchscreenBlocksFocus()||gateChild.requestFocus()) throw new IllegalStateException("touch block");
        gateChild.setFocusableInTouchMode(true);
        if(!touchGate.requestFocus()||!gateChild.isFocused()) throw new IllegalStateException("touch focus");
        gateChild.clearFocus();
        if(android.view.Gravity.getAbsoluteGravity(android.view.Gravity.START|android.view.Gravity.TOP,View.LAYOUT_DIRECTION_RTL)!=(android.view.Gravity.RIGHT|android.view.Gravity.TOP) ||
            android.view.Gravity.getAbsoluteGravity(android.view.Gravity.END,View.LAYOUT_DIRECTION_LTR)!=android.view.Gravity.RIGHT) throw new IllegalStateException("gravity");
        android.content.res.ColorStateList colorResource=ctx.getResources().getColorStateList(R.color.selector,ctx.getTheme());
        if(!colorResource.isStateful()||colorResource.getColorForState(new int[]{},0)!=0x80112233||
           colorResource.getDefaultColor()!=ctx.getColor(R.color.theme_color) || ctx.getColor(R.color.selector)!=colorResource.getDefaultColor()) throw new IllegalStateException("xml color");
        View trackedBounds=new View(ctx);
        final int[] movedCount={0};
        View.OnLayoutChangeListener moved=new View.OnLayoutChangeListener(){
            @Override public void onLayoutChange(View v,int left,int top,int right,int bottom,int a,int b,int c,int d){
                if(movedCount[0]==0&&(left!=3||a!=0||c!=0)) throw new IllegalStateException("first edges");
                if(movedCount[0]==1){
                    if(a!=3||b!=4||c!=7||d!=9||left!=13||right!=17) throw new IllegalStateException("old edges");
                    v.removeOnLayoutChangeListener(this);
                }
                movedCount[0]++;
            }
        };
        trackedBounds.addOnLayoutChangeListener(moved);
        trackedBounds.addOnLayoutChangeListener(moved);
        trackedBounds.layout(3,4,7,9);
        trackedBounds.layout(3,4,7,9);
        trackedBounds.layout(13,4,17,9);
        trackedBounds.layout(23,4,27,9);
        if(movedCount[0]!=2) throw new IllegalStateException("layout listener");
        solid.setCallback(trackedBounds);
        solid.setBounds(1,2,5,6);
        solid.invalidateSelf();
        if(solid.isStateful()||solid.getBounds().left!=1||solid.getCallback()!=trackedBounds) throw new IllegalStateException("drawable base");
        class ScrollProbe extends View{
            ScrollProbe(){super(ctx);}
            @Override protected int computeVerticalScrollExtent(){return 24;}
            @Override protected int computeVerticalScrollRange(){return 200;}
            boolean wake(){return awakenScrollBars(300,false);}
        }
        ScrollProbe probeBar=new ScrollProbe();
        check(!probeBar.wake(),"停用的捲軸不播放淡出");
        probeBar.setVerticalScrollBarEnabled(true);
        check(probeBar.wake()&&probeBar.canScrollVertically(1)&&!probeBar.canScrollVertically(-1),"啟用捲軸後可喚醒與查詢捲動範圍");
        probeBar.setScrollbarFadingEnabled(false);
        probeBar.forceLayout();
        check(!probeBar.wake()&&probeBar.isLayoutRequested(),"常駐捲軸與強制量測");
        android.widget.HorizontalScrollView scroller=new android.widget.HorizontalScrollView(ctx);
        View insideScroll=new View(ctx);
        scroller.addView(insideScroll);
        scroller.setFillViewport(true);
        scroller.setPadding(10,0,5,0);
        scroller.setHorizontalScrollBarEnabled(false);
        scroller.setNestedScrollingEnabled(true);
        scroller.measure(View.MeasureSpec.makeMeasureSpec(200,View.MeasureSpec.EXACTLY),View.MeasureSpec.makeMeasureSpec(20,View.MeasureSpec.EXACTLY));
        if(insideScroll.getMeasuredWidth()!=185||!scroller.isFillViewport()||scroller.isHorizontalScrollBarEnabled()||!scroller.isNestedScrollingEnabled()) throw new IllegalStateException("scroll viewport");
        android.graphics.Rect firstBox=new android.graphics.Rect(3,7,12,17);
        android.graphics.Rect otherBox=new android.graphics.Rect(firstBox);
        otherBox.offsetTo(8,9);
        android.graphics.Rect commonBox=new android.graphics.Rect();
        if(!commonBox.setIntersect(firstBox,otherBox)||commonBox.exactCenterX()!=10.0f||!firstBox.contains(commonBox)) throw new IllegalStateException("rect overlap");
        if(!otherBox.intersect(firstBox)||!otherBox.equals(commonBox)||otherBox.hashCode()!=commonBox.hashCode()||
            otherBox.intersect(12,17,16,20)||!otherBox.toShortString().equals("[8,9][12,17]")) throw new IllegalStateException("rect same");
        otherBox.union(firstBox);
        if(!otherBox.equals(firstBox)) throw new IllegalStateException("rect union");
        final int[] detected={0,0,0,0,0};
        android.view.GestureDetector gesture=new android.view.GestureDetector(ctx,new android.view.GestureDetector.SimpleOnGestureListener(){
            @Override public boolean onDown(android.view.MotionEvent e){detected[0]++;return true;}
            @Override public boolean onSingleTapUp(android.view.MotionEvent e){detected[1]++;return true;}
            @Override public boolean onDoubleTap(android.view.MotionEvent e){detected[2]++;return true;}
            @Override public boolean onScroll(android.view.MotionEvent a,android.view.MotionEvent b,float dx,float dy){if(dx==-40.0f) detected[3]++;return true;}
            @Override public boolean onFling(android.view.MotionEvent a,android.view.MotionEvent b,float vx,float vy){if(vx==500.0f&&b.getDownTime()==500&&b.getEventTime()==600) detected[4]++;return true;}
        });
        if(!gesture.isLongpressEnabled()) throw new IllegalStateException("press default");
        gesture.setIsLongpressEnabled(false);
        gesture.onTouchEvent(android.view.MotionEvent.obtain(10,10,0,3,5,0));
        gesture.onTouchEvent(android.view.MotionEvent.obtain(10,20,1,3,5,0));
        gesture.onTouchEvent(android.view.MotionEvent.obtain(110,110,0,4,5,0));
        gesture.onTouchEvent(android.view.MotionEvent.obtain(110,120,1,4,5,0));
        gesture.onTouchEvent(android.view.MotionEvent.obtain(500,500,0,0,5,0));
        gesture.onTouchEvent(android.view.MotionEvent.obtain(500,580,2,40,5,0));
        gesture.onTouchEvent(android.view.MotionEvent.obtain(500,600,1,50,5,0));
        if(gesture.isLongpressEnabled()||detected[0]!=3||detected[1]!=1||detected[2]!=1||detected[3]!=1||detected[4]!=1) throw new IllegalStateException("gesture");
        check(android.view.ViewConfiguration.get(ctx).getScaledMinimumScalingSpan()==170, "雙指縮放最小間距");
        if(android.view.ViewConfiguration.get(ctx).shouldShowMenuShortcutsWhenKeyboardPresent()) throw new IllegalStateException("keyboard menu shortcuts");
        View rolling=new View(ctx);
        rolling.setScrollContainer(true);
        rolling.setScrollIndicators(View.SCROLL_INDICATOR_TOP|View.SCROLL_INDICATOR_BOTTOM);
        rolling.setScrollIndicators(0,View.SCROLL_INDICATOR_BOTTOM);
        final int[] distance={0};
        rolling.setOnScrollChangeListener(new View.OnScrollChangeListener(){
            @Override public void onScrollChange(View v,int x,int y,int lastX,int lastY){distance[0]+=y-lastY;}
        });
        rolling.scrollBy(0,8);
        rolling.scrollBy(0,4);
        if(distance[0]!=12||!rolling.isScrollContainer()||rolling.getScrollIndicators()!=View.SCROLL_INDICATOR_TOP) throw new IllegalStateException("scroll changes");
        android.widget.OverScroller glide=new android.widget.OverScroller(ctx);
        if(!glide.isFinished()||glide.computeScrollOffset()) throw new IllegalStateException("idle glide");
        glide.startScroll(3,5,25,40,250);
        glide.forceFinished(true);
        if(glide.getCurrX()!=3||glide.getFinalX()!=28||!glide.isFinished()) throw new IllegalStateException("force finish");
        glide.abortAnimation();
        if(glide.getCurrY()!=45||glide.getCurrX()!=28) throw new IllegalStateException("abort");
        glide.fling(20,20,3000,-3000,0,200,0,200);
        if(glide.isFinished()||glide.getFinalX()!=200||glide.getFinalY()!=0) throw new IllegalStateException("bounded");
        if(!glide.springBack(-1,65,0,50,0,50)||glide.getFinalX()!=0||glide.getFinalY()!=50) throw new IllegalStateException("spring");
        glide.startScroll(2,4,11,8,0);
        if(!glide.computeScrollOffset()||glide.getCurrX()!=13||glide.computeScrollOffset()) throw new IllegalStateException("offset");
        final android.database.DataSetObservable changes=new android.database.DataSetObservable();
        final int[] records={0};
        android.database.DataSetObserver firstObserver=new android.database.DataSetObserver(){
            @Override public void onChanged(){records[0]=records[0]*10+1;}
            @Override public void onInvalidated(){records[0]=records[0]*10+3;}
        };
        changes.registerObserver(firstObserver);
        try{changes.registerObserver(firstObserver);throw new IllegalStateException("missing error");}
        catch(IllegalStateException expected){if("missing error".equals(expected.getMessage()))throw expected;}
        changes.registerObserver(new android.database.DataSetObserver(){
            @Override public void onChanged(){records[0]=records[0]*10+2;changes.unregisterObserver(this);}
        });
        changes.notifyChanged();
        changes.notifyInvalidated();
        changes.unregisterAll();
        changes.notifyChanged();
        if(records[0]!=213)throw new IllegalStateException("data observers");
        final int[] visibilityFlags={0,0};
        View.OnSystemUiVisibilityChangeListener windowListener=new View.OnSystemUiVisibilityChangeListener(){
            @Override public void onSystemUiVisibilityChange(int flags){visibilityFlags[0]++;visibilityFlags[1]=flags;}
        };
        android.widget.FrameLayout uiRoot=new android.widget.FrameLayout(ctx);
        View uiChild=new View(ctx);
        uiRoot.addView(uiChild);
        uiChild.setOnSystemUiVisibilityChangeListener(windowListener);
        uiRoot.dispatchSystemUiVisibilityChanged(View.SYSTEM_UI_FLAG_FULLSCREEN|0x40000000);
        uiChild.setOnSystemUiVisibilityChangeListener(null);
        uiRoot.dispatchSystemUiVisibilityChanged(0);
        if(visibilityFlags[0]!=1||visibilityFlags[1]!=View.SYSTEM_UI_FLAG_FULLSCREEN) throw new IllegalStateException("window ui");
        if(((Integer)new android.animation.ArgbEvaluator().evaluate(0.5f,0xff000000,0xffffffff)).intValue()!=0xffbababa||
           new android.animation.IntEvaluator().evaluate(0.5f,7,-2).intValue()!=2||
           new android.animation.FloatEvaluator().evaluate(0.25f,2,8.0f).floatValue()!=3.5f) throw new IllegalStateException("evaluators");
        ctx.setDefaultKeyMode(Activity.DEFAULT_KEYS_SEARCH_LOCAL);
        try {ctx.setDefaultKeyMode(8);throw new IllegalStateException("bad default mode");}
        catch(IllegalArgumentException expected){}
        ctx.setDefaultKeyMode(Activity.DEFAULT_KEYS_DISABLE);
        int absentCalls=0;
        for(int attempt=0;attempt<2;attempt++){
            try {org.example.optional.OptionalComponent.version();}
            catch(NoClassDefFoundError expected) {absentCalls++;}
        }
        if(absentCalls!=2) throw new IllegalStateException("missing class");
        try{ Class.forName("org.example.optional.OptionalComponent");throw new IllegalStateException("missing lookup"); }
        catch(ClassNotFoundException expected){}
        android.hardware.input.InputManager inputService=ctx.getSystemService(android.hardware.input.InputManager.class);
        int[] ids=inputService.getInputDeviceIds();
        android.view.InputDevice desktopDevice=inputService.getInputDevice(ids[0]);
        android.view.MotionEvent inputSample=android.view.MotionEvent.obtain(0,0,0,0,0,0);
        if(inputService!=ctx.getSystemService(Context.INPUT_SERVICE)||ids.length!=1||!desktopDevice.isVirtual()||
            inputService.getInputDevice(-19)!=null||desktopDevice!=inputSample.getDevice()||desktopDevice!=android.view.InputDevice.getDevice(inputSample.getDeviceId())||
            desktopDevice.getMotionRange(0,inputSample.getSource()).getMax()!=959||desktopDevice.getMotionRange(1).getMax()!=539||
            !desktopDevice.supportsSource(android.view.InputDevice.SOURCE_KEYBOARD)) throw new IllegalStateException("input manager");
        if(ctx.getResources().getInteger(android.R.integer.config_shortAnimTime)!=200||
           ctx.getResources().getInteger(android.R.integer.config_longAnimTime)!=500||
           ctx.getResources().getDimensionPixelSize(android.R.dimen.app_icon_size)!=48) throw new IllegalStateException("platform values");
        android.view.animation.Interpolator anticipate=new android.view.animation.AnticipateInterpolator(2.0f);
        android.view.animation.Interpolator overshoot=new android.view.animation.OvershootInterpolator(2.0f);
        if(anticipate.getInterpolation(0.5f)!=-0.125f||overshoot.getInterpolation(0.5f)!=1.125f||
           overshoot.getInterpolation(1.0f)!=1.0f||anticipate.getInterpolation(0.0f)!=0.0f) throw new IllegalStateException("curve");
        android.util.TypedValue rawValue=new android.util.TypedValue();
        rawValue.type=android.util.TypedValue.TYPE_FLOAT;
        rawValue.data=0xbfc00000;
        android.util.TypedValue copyValue=new android.util.TypedValue();
        copyValue.setTo(rawValue);
        if(copyValue.getFloat()!=-1.5f||!"-1.5".equals(copyValue.coerceToString())) throw new IllegalStateException("typed float");
        ctx.getResources().getValue(android.R.dimen.app_icon_size,rawValue,true);
        if(rawValue.getDimension(ctx.getResources().getDisplayMetrics())!=48.0f||rawValue.getDimension(childMetrics)!=96.0f||
           android.util.TypedValue.complexToDimensionPixelSize(rawValue.data,childMetrics)!=96||!"48.0dip".equals(rawValue.coerceToString())) throw new IllegalStateException("typed dimen");
        Configuration screenConfig=new Configuration(ctx.getResources().getConfiguration());
        Configuration sameScreen=new Configuration(screenConfig);
        int screenHash=screenConfig.hashCode();
        check(sameScreen.equals(screenConfig) && sameScreen.hashCode()==screenHash,"畫面設定副本的雜湊");
        sameScreen.densityDpi++;
        check(!screenConfig.equals(sameScreen) && screenHash!=sameScreen.hashCode(),"畫面密度改變");
        sameScreen.setTo(screenConfig);
        sameScreen.setLocale(new java.util.Locale("eo","ZZ"));
        check(!screenConfig.equals(sameScreen) && screenHash!=sameScreen.hashCode(),"畫面語系改變");
        if(screenConfig.isScreenHdr()||screenConfig.isScreenWideColorGamut()||screenConfig.isScreenRound()) throw new IllegalStateException("desktop screen");
        screenConfig.colorMode=Configuration.COLOR_MODE_HDR_YES|Configuration.COLOR_MODE_WIDE_COLOR_GAMUT_YES;
        screenConfig.screenLayout=(screenConfig.screenLayout&~Configuration.SCREENLAYOUT_ROUND_MASK)|Configuration.SCREENLAYOUT_ROUND_YES;
        if(!screenConfig.isScreenHdr()||!screenConfig.isScreenWideColorGamut()||!screenConfig.isScreenRound()) throw new IllegalStateException("screen fields");
        final int[] zoomEvents={0,0,0};
        android.view.ScaleGestureDetector scaleDetector=new android.view.ScaleGestureDetector(ctx,new android.view.ScaleGestureDetector.SimpleOnScaleGestureListener(){
            @Override public boolean onScaleBegin(android.view.ScaleGestureDetector d){zoomEvents[0]++;return true;}
            @Override public boolean onScale(android.view.ScaleGestureDetector d){
                if(d.getScaleFactor()==1.5f&&d.getFocusY()==10f&&d.getCurrentSpan()==80f&&d.getTimeDelta()==60) zoomEvents[1]++;
                return true;
            }
            @Override public void onScaleEnd(android.view.ScaleGestureDetector d){zoomEvents[2]++;}
        });
        scaleDetector.setQuickScaleEnabled(true);
        scaleDetector.onTouchEvent(android.view.MotionEvent.obtain(1,1,0,1,10,0));
        scaleDetector.onTouchEvent(android.view.MotionEvent.obtain(1,50,1,1,10,0));
        scaleDetector.onTouchEvent(android.view.MotionEvent.obtain(150,150,0,1,10,0));
        scaleDetector.onTouchEvent(android.view.MotionEvent.obtain(150,200,2,1,30,0));
        scaleDetector.onTouchEvent(android.view.MotionEvent.obtain(150,260,2,1,50,0));
        if(!scaleDetector.isInProgress()) throw new IllegalStateException("scale progress");
        scaleDetector.onTouchEvent(android.view.MotionEvent.obtain(150,270,1,1,50,0));
        if(scaleDetector.isInProgress()||zoomEvents[0]!=1||zoomEvents[1]!=1||zoomEvents[2]!=1) throw new IllegalStateException("scale events");
        android.os.Vibrator motor=ctx.getSystemService(android.os.Vibrator.class);
        if(motor.hasVibrator()||motor.hasAmplitudeControl()||motor!=ctx.getSystemService(Context.VIBRATOR_SERVICE)) throw new IllegalStateException("motor");
        motor.vibrate(android.os.VibrationEffect.createOneShot(10,-1));
        motor.vibrate(android.os.VibrationEffect.createWaveform(new long[]{1,2},new int[]{0,120},-1));
        motor.cancel();
        try{android.os.VibrationEffect.createOneShot(0,10);throw new IllegalStateException("bad one shot");}
        catch(IllegalArgumentException expected){}
        motor.vibrate(android.os.VibrationEffect.createPredefined(android.os.VibrationEffect.EFFECT_TICK));
        try{android.os.VibrationEffect.createPredefined(-1);throw new IllegalStateException("bad preset");}
        catch(IllegalArgumentException expected){}
        android.view.OrientationEventListener rotationWatch = new android.view.OrientationEventListener(
            ctx,android.hardware.SensorManager.SENSOR_DELAY_UI) {
            public void onOrientationChanged(int degrees) { throw new AssertionError("無方向感應器時不應回呼"); }
        };
        check(!rotationWatch.canDetectOrientation(),"桌面沒有實體方向感應器");
        rotationWatch.enable();
        rotationWatch.disable();
        check(ctx.getRequestedOrientation()==android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE,"Manifest 方向");
        ctx.setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR);
        check(ctx.getRequestedOrientation()==android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR,"更新 Activity 方向要求");
        ctx.setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        android.view.accessibility.CaptioningManager subtitles =
            (android.view.accessibility.CaptioningManager)ctx.getSystemService(Context.CAPTIONING_SERVICE);
        android.view.accessibility.CaptioningManager.CaptioningChangeListener subtitleWatch =
            new android.view.accessibility.CaptioningManager.CaptioningChangeListener(){};
        subtitles.addCaptioningChangeListener(subtitleWatch);
        android.view.accessibility.CaptioningManager.CaptionStyle preset=subtitles.getUserStyle();
        check(!subtitles.isEnabled() && subtitles.getFontScale()==1f && subtitles.getLocale()==null &&
            preset.hasBackgroundColor() && preset.backgroundColor==0xff000000 && preset.foregroundColor==0xffffffff &&
            preset.hasEdgeType() && preset.edgeType==0 && preset.getTypeface()==null,"系統字幕預設樣式");
        subtitles.removeCaptioningChangeListener(subtitleWatch);
        final File filterDir = ctx.getDir("filter_checks", 0);
        File png = new File(filterDir, "a.png");
        File txt = new File(filterDir, "a.txt");
        check(png.createNewFile() && txt.createNewFile(), "建立篩選測試檔案");
        java.io.FileFilter images = new java.io.FileFilter() {
            public boolean accept(File file) { return file.getName().endsWith(".png"); }
        };
        java.io.FilenameFilter texts = new java.io.FilenameFilter() {
            public boolean accept(File dir, String name) { return dir == filterDir && name.endsWith(".txt"); }
        };
        File[] picked = filterDir.listFiles(images);
        check(picked.length == 1 && picked[0].getPath().equals(png.getPath())
                && filterDir.listFiles((java.io.FileFilter)null).length == 2
                && png.listFiles(images) == null && new File(filterDir, "missing").list(texts) == null,
                "檔案過濾與不存在的目錄");
        File[] selected = filterDir.listFiles(texts);
        String[] names = filterDir.list(texts);
        check(selected.length == 1 && selected[0].getPath().equals(txt.getPath())
                && names.length == 1 && "a.txt".equals(names[0]), "檔名與來源目錄篩選");
        android.app.UiModeManager uiService = ctx.getSystemService(android.app.UiModeManager.class);
        check(uiService==ctx.getSystemService(Context.UI_MODE_SERVICE)
                && uiService.getCurrentModeType()==(ctx.getResources().getConfiguration().uiMode & Configuration.UI_MODE_TYPE_MASK)
                && uiService.getNightMode()==android.app.UiModeManager.MODE_NIGHT_NO, "顯示模式服務與組態一致");
        android.media.MediaRouter routes=ctx.getSystemService(android.media.MediaRouter.class);
        android.media.MediaRouter.RouteInfo deviceRoute=routes.getRouteAt(0);
        check(routes.getRouteCount()==1 && deviceRoute==routes.getDefaultRoute()
                && routes.getSelectedRoute(android.media.MediaRouter.ROUTE_TYPE_LIVE_AUDIO)==deviceRoute
                && routes.getSelectedRoute(android.media.MediaRouter.ROUTE_TYPE_USER)==null
                && deviceRoute.getPlaybackStream()==android.media.AudioManager.STREAM_MUSIC
                && deviceRoute.isEnabled() && !deviceRoute.isConnecting(), "本機媒體路由");
        final int[] routeChanges = new int[1];
        android.media.MediaRouter.Callback volumeWatch = new android.media.MediaRouter.SimpleCallback(){
            public void onRouteVolumeChanged(android.media.MediaRouter sender, android.media.MediaRouter.RouteInfo r){
                if(sender==routes && r==deviceRoute) routeChanges[0]++;
            }
        };
        int savedVolume=deviceRoute.getVolume();
        routes.addCallback(android.media.MediaRouter.ROUTE_TYPE_LIVE_AUDIO,volumeWatch);
        deviceRoute.requestSetVolume(2);
        routes.removeCallback(volumeWatch);
        deviceRoute.requestUpdateVolume(1);
        check(routeChanges[0]==1 && deviceRoute.getVolume()==3 &&
                ctx.getSystemService(android.media.AudioManager.class).getStreamVolume(android.media.AudioManager.STREAM_MUSIC)==3,
                "媒體路由與音量通知");
        deviceRoute.requestSetVolume(savedVolume);
        android.media.MediaRouter.RouteCategory castGroup=routes.createRouteCategory("預覽",false);
        android.media.MediaRouter.UserRouteInfo preview=routes.createUserRoute(castGroup);
        preview.setName("測試裝置");
        preview.setVolumeHandling(android.media.MediaRouter.RouteInfo.PLAYBACK_VOLUME_VARIABLE);
        preview.setVolumeMax(10);
        preview.setVolumeCallback(new android.media.MediaRouter.VolumeCallback() {
            public void onVolumeSetRequest(android.media.MediaRouter.RouteInfo info,int v){preview.setVolume(v);}
            public void onVolumeUpdateRequest(android.media.MediaRouter.RouteInfo info,int v){preview.setVolume(preview.getVolume()+v);}
        });
        routes.addUserRoute(preview);
        routes.selectRoute(android.media.MediaRouter.ROUTE_TYPE_USER,preview);
        preview.requestSetVolume(7);
        preview.requestUpdateVolume(2);
        check(routes.getRouteCount()==2 && routes.getRouteAt(1)==preview && preview.getVolume()==9
                && routes.getSelectedRoute(android.media.MediaRouter.ROUTE_TYPE_USER)==preview
                && preview.getCategory()==castGroup && "測試裝置".equals(preview.getName()),
                "自訂媒體路由及音量回呼");
        routes.removeUserRoute(preview);
        check(routes.getRouteCount()==1 && routes.getSelectedRoute(android.media.MediaRouter.ROUTE_TYPE_USER)==null,
                "移除自訂媒體路由");
        android.view.View customState = new android.view.View(ctx) {
            protected int[] onCreateDrawableState(int extra){
                return mergeDrawableStates(super.onCreateDrawableState(extra+1), new int[]{android.R.attr.state_checked});
            }
        };
        customState.setSelected(true);
        customState.setPressed(true);
        customState.refreshDrawableState();
        int matchedStates=0;
        for(int stateKey : customState.getDrawableState()){
            if(stateKey==android.R.attr.state_enabled) matchedStates|=1;
            if(stateKey==android.R.attr.state_pressed) matchedStates|=2;
            if(stateKey==android.R.attr.state_selected) matchedStates|=4;
            if(stateKey==android.R.attr.state_checked) matchedStates|=8;
        }
        check(matchedStates==15,"自訂及框架可繪狀態合併");
        android.app.NotificationManager notices=ctx.getSystemService(android.app.NotificationManager.class);
        notices.setNotificationDelegate("org.example.missing");
        check(notices.getNotificationDelegate()==null,"忽略未匯入的通知代理");
        notices.setNotificationDelegate(ctx.getPackageName());
        check(ctx.getPackageName().equals(notices.getNotificationDelegate()),"通知代理讀回");
        notices.setNotificationDelegate(null);
        check(notices.getNotificationDelegate()==null,"取消通知代理");
        android.app.NotificationChannel news=new android.app.NotificationChannel("news","新聞",3);
        news.setShowBadge(false);
        notices.createNotificationChannel(news);
        news.setName("另一份");
        android.app.NotificationChannel snapshot=notices.getNotificationChannel("news");
        check(!notices.areNotificationsEnabled() && !snapshot.canShowBadge() && "新聞".equals(snapshot.getName())
                && snapshot.getImportance()==3 && notices.getNotificationChannels().size()==1
                && notices.getActiveNotifications().length==0,"通知頻道快照與停用狀態");
        notices.deleteNotificationChannel("news");
        check(notices.getNotificationChannel("news")==null && notices.getNotificationChannels().isEmpty(),"移除通知頻道");
        android.app.NotificationChannelGroup group=new android.app.NotificationChannelGroup("articles","文章");
        group.setDescription("新增文章");
        notices.createNotificationChannelGroup(group);
        group.setDescription("改過");
        news.setGroup("articles");
        notices.createNotificationChannel(news);
        android.app.NotificationChannelGroup groupSnapshot=notices.getNotificationChannelGroup("articles");
        check(notices.getNotificationChannelGroups().size()==1 && "新增文章".equals(groupSnapshot.getDescription())
                && "文章".equals(groupSnapshot.getName()) && groupSnapshot.getChannels().size()==1
                && "news".equals(groupSnapshot.getChannels().get(0).getId()),"通知群組與頻道快照");
        notices.deleteNotificationChannelGroup("articles");
        check(notices.getNotificationChannelGroups().isEmpty() && notices.getNotificationChannel("news")==null
                && groupSnapshot.getChannels().size()==1,"群組連同頻道刪除且保留既有快照");
        final android.animation.LayoutTransition layoutTransitions = new android.animation.LayoutTransition();
        layoutTransitions.setDuration(80L);
        layoutTransitions.setStartDelay(2,10000000000L);
        android.animation.Animator appearTemplate=layoutTransitions.getAnimator(2);
        layoutTransitions.setAnimator(3,appearTemplate);
        check(layoutTransitions.getDuration(1)==80L && layoutTransitions.getStartDelay(2)==10000000000L
                && layoutTransitions.getStartDelay(1)==300L && layoutTransitions.getAnimator(3)==appearTemplate
                && appearTemplate!=null,"版面轉場時序及動畫範本");
        final StringBuilder changedTypes=new StringBuilder();
        layoutTransitions.addTransitionListener(new android.animation.LayoutTransition.TransitionListener(){
            public void startTransition(android.animation.LayoutTransition tr,android.view.ViewGroup parent,android.view.View child,int type){
                changedTypes.append("s").append(type);
            }
            public void endTransition(android.animation.LayoutTransition tr,android.view.ViewGroup parent,android.view.View child,int type){
                changedTypes.append("e").append(type);
            }
        });
        android.widget.FrameLayout changeParent=new android.widget.FrameLayout(ctx);
        changeParent.setLayoutTransition(layoutTransitions);
        changeParent.addView(new android.view.View(ctx));
        changeParent.removeAllViews();
        check("s2e2s3e3".equals(changedTypes.toString()),"加入與移除子檢視轉場回呼");
        android.widget.LinearLayout reorder=new android.widget.LinearLayout(ctx);
        android.view.View firstChild=new android.view.View(ctx);
        android.view.View lastChild=new android.view.View(ctx);
        reorder.addView(firstChild);reorder.addView(lastChild);
        reorder.bringChildToFront(firstChild);
        check(reorder.indexOfChild(firstChild)==1 && reorder.indexOfChild(lastChild)==0, "子檢視前後順序");
        reorder.removeViewAt(1);
        check(reorder.indexOfChild(firstChild)==-1 && firstChild.getParent()==null, "移除指定位置");
        reorder.addView(firstChild,0);
        reorder.removeViews(0,2);
        check(reorder.getChildCount()==0 && lastChild.getParent()==null, "移除一段子檢視");
        android.widget.TextView iconLabel=new android.widget.TextView(ctx);
        android.graphics.drawable.ColorDrawable badgeIcon=new android.graphics.drawable.ColorDrawable(0xff994422);
        badgeIcon.setBounds(1,2,12,14);
        iconLabel.setPadding(2,3,4,5);
        iconLabel.setCompoundDrawablePadding(6);
        iconLabel.setCompoundDrawablesRelative(badgeIcon,null,null,null);
        check(iconLabel.getCompoundDrawables()[0]==badgeIcon && iconLabel.getCompoundPaddingLeft()==19
                && iconLabel.getCompoundPaddingRight()==4 && badgeIcon.getCallback()==iconLabel,
                "文字圖示尺寸和間距");
        iconLabel.setLayoutDirection(android.view.View.LAYOUT_DIRECTION_RTL);
        check(iconLabel.getCompoundDrawablesRelative()[0]==badgeIcon && iconLabel.getCompoundDrawables()[2]==badgeIcon
                && iconLabel.getCompoundPaddingRight()==21 && iconLabel.getCompoundPaddingStart()==21,
                "文字圖示相對方向");
        iconLabel.setCompoundDrawables(null,null,null,null);
        check(iconLabel.getCompoundPaddingRight()==4 && badgeIcon.getCallback()==null,"清除文字圖示");
        {
            java.io.File writeDoc=new java.io.File(ctx.getFilesDir(),"characters.txt");
            java.io.FileWriter outDoc=new java.io.FileWriter(writeDoc);
            outDoc.write("舊"); outDoc.close();
            outDoc=new java.io.FileWriter(writeDoc);
            outDoc.write("ab繁",1,2); outDoc.write(0xd83d); outDoc.flush(); outDoc.write(0xde00);
            outDoc.close(); outDoc.close();
            try { outDoc.write("!"); throw new AssertionError("closed"); } catch(java.io.IOException expected) {}
            java.io.BufferedWriter moreDoc=new java.io.BufferedWriter(new java.io.FileWriter(writeDoc,true),2);
            moreDoc.write("下一"); moreDoc.newLine(); moreDoc.close();
            java.io.BufferedReader inDoc=new java.io.BufferedReader(new java.io.FileReader(writeDoc));
            check("b繁😀下一".equals(inDoc.readLine()) && inDoc.readLine()==null,"FileWriter");
            inDoc.close();
            check(writeDoc.delete(),"清除測試文字檔");
            java.io.ByteArrayOutputStream rawDoc=new java.io.ByteArrayOutputStream();
            java.io.OutputStreamWriter utfDoc=new java.io.OutputStreamWriter(rawDoc,"UTF-16");
            utfDoc.write(65); utfDoc.flush(); utfDoc.write(66); utfDoc.close();
            check(rawDoc.size()==6 && "AB".equals(new String(rawDoc.toByteArray(),"UTF-16")),"UTF-16");
        }
        {
            android.text.SpannableString sourceStyle = new android.text.SpannableString("A😀一二B");
            Object tagStyle = new Object();
            sourceStyle.setSpan(tagStyle,1,5,android.text.Spanned.SPAN_INCLUSIVE_EXCLUSIVE);
            android.text.SpannedString immutable = new android.text.SpannedString(sourceStyle);
            check(immutable.equals(sourceStyle)&&sourceStyle.equals(immutable)&&immutable.hashCode()==sourceStyle.hashCode()
                && !immutable.equals(sourceStyle.toString()),"樣式文字一致性");
            java.util.Map<CharSequence,Integer> byStyle=new java.util.HashMap<>();
            byStyle.put(immutable,5);
            check(byStyle.get(sourceStyle)==5,"樣式文字作為索引");
            sourceStyle.removeSpan(tagStyle);
            check(!immutable.equals(sourceStyle)&&!byStyle.containsKey(sourceStyle),"移除樣式後不相等");
            android.text.Spanned slice = (android.text.Spanned)immutable.subSequence(1,4);
            check(immutable.length()==6 && immutable.getSpanEnd(tagStyle)==5 &&
                android.text.SpannedString.valueOf(immutable)==immutable && slice.getSpanStart(tagStyle)==0
                && slice.getSpanEnd(tagStyle)==3 && "😀一".equals(slice.toString())
                && immutable.subSequence(1,2).charAt(0)==0xd83d,"唯讀樣式文字與代理碼元切片");
        }
        {
            android.view.View label=new android.widget.LinearLayout(ctx);
            check(label.getAccessibilityLiveRegion()==0 && label.getAccessibilityTraversalBefore()==-1,"預設閱讀順序");
            label.setAccessibilityPaneTitle("正文");
            label.setAccessibilityHeading(true);label.setScreenReaderFocusable(true);
            label.setAccessibilityLiveRegion(android.view.View.ACCESSIBILITY_LIVE_REGION_POLITE);
            label.setAccessibilityTraversalAfter(75);label.setLabelFor(91);
            check("正文".equals(label.getAccessibilityPaneTitle()) && label.isAccessibilityHeading()
                    && label.isScreenReaderFocusable() && label.getAccessibilityTraversalAfter()==75
                    && label.getLabelFor()==91 && label.getAccessibilityLiveRegion()==1,"無障礙閱讀屬性");
            label.announceForAccessibility("訊息");
        }
        {
            android.graphics.drawable.StateListDrawable icons=new android.graphics.drawable.StateListDrawable();
            android.graphics.drawable.ColorDrawable selectedIcon=new android.graphics.drawable.ColorDrawable(0xff003344);
            android.graphics.drawable.ColorDrawable baseIcon=new android.graphics.drawable.ColorDrawable(0xffeeeeee);
            icons.addState(new int[]{android.R.attr.state_selected,-android.R.attr.state_pressed},selectedIcon);
            icons.addState(android.util.StateSet.WILD_CARD,baseIcon);
            android.graphics.drawable.Drawable.ConstantState states=icons.getConstantState();
            android.graphics.drawable.StateListDrawable rebuilt=(android.graphics.drawable.StateListDrawable)states.newDrawable(ctx.getResources());
            check(rebuilt!=icons && rebuilt.getCurrent()!=baseIcon &&
                ((android.graphics.drawable.ColorDrawable)rebuilt.getCurrent()).getColor()==0xffeeeeee,
                "重建狀態圖示的預設子項");
            rebuilt.setState(new int[]{android.R.attr.state_selected});
            check(icons.getCurrent()==baseIcon && rebuilt.getCurrent()!=selectedIcon &&
                ((android.graphics.drawable.ColorDrawable)rebuilt.getCurrent()).getColor()==0xff003344,
                "重建圖示不共用狀態或子項");
            int[] stateKeys=new int[]{3,-4,0,8}, stateValues={3,0,4};
            check(android.util.StateSet.isWildCard(android.util.StateSet.NOTHING)
                && android.util.StateSet.trimStateSet(stateKeys,2).length==2
                && android.util.StateSet.stateSetMatches(stateKeys,stateValues)
                && !android.util.StateSet.stateSetMatches(stateKeys,new int[]{3,4}),"正負條件與零終止符");
            check(icons.getCurrent()==baseIcon&&icons.isStateful(),"預設圖示");
            android.widget.ImageView tabIcon=new android.widget.ImageView(ctx);
            tabIcon.setImageDrawable(icons);
            icons.setBounds(1,2,41,62);
            tabIcon.setSelected(true);
            check(icons.getCurrent()==selectedIcon&&selectedIcon.getBounds().height()==60,"選取圖示和邊界");
            tabIcon.setPressed(true);
            check(icons.getCurrent()==baseIcon,"排除按壓狀態");
            tabIcon.setPressed(false);
            check(icons.getCurrent()==selectedIcon,"放開後的圖示");
        }
        {
            android.widget.TextView styledLabel=new android.widget.TextView(ctx);
            styledLabel.setTypeface(android.graphics.Typeface.SERIF,android.graphics.Typeface.BOLD_ITALIC);
            android.text.TextPaint labelInk=styledLabel.getPaint();
            check(styledLabel.getTypeface()==labelInk.getTypeface() && styledLabel.getTypeface().isBold()
                && labelInk.getTypeface().isItalic(),"文字檢視與畫筆字體");
            checkTextSizing(ctx);
            styledLabel.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX,19f);
            styledLabel.setLetterSpacing(0.2f);
            check(labelInk.getTextSize()==19f && labelInk.getLetterSpacing()==0.2f,"字型尺寸與間隔");
            labelInk.setTypeface(android.graphics.Typeface.MONOSPACE);
            check(styledLabel.getTypeface()==android.graphics.Typeface.MONOSPACE,"共用文字畫筆");
        }
        {
            android.view.View scaled=new android.view.View(ctx);
            android.view.View.SCALE_X.set(scaled,2.0f);
            check(android.view.View.SCALE_X.get(scaled)==2f && "scaleX".equals(android.view.View.SCALE_X.getName()),"縮放屬性");
            android.animation.ObjectAnimator changeScale=android.animation.ObjectAnimator.ofFloat(scaled,android.view.View.SCALE_X,6f);
            changeScale.setInterpolator(null);changeScale.setCurrentFraction(0.25f);
            check(scaled.getScaleX()==3f && "scaleX".equals(changeScale.getPropertyName()),"單一終值取得屬性起點");
            scaled.setElevation(2f);android.view.View.Z.set(scaled,5f);
            check(scaled.getTranslationZ()==3f&&scaled.getZ()==5f,"垂直位置");
            android.util.Property<android.view.View,Float> customAlpha=new android.util.Property<android.view.View,Float>(Float.class,"halfAlpha"){
                public Float get(android.view.View v){return v.getAlpha()*2f;}
                public void set(android.view.View v,Float n){v.setAlpha(n/2f);}
            };
            android.animation.ObjectAnimator changeAlpha=android.animation.ObjectAnimator.ofFloat(scaled,customAlpha,0f,1f);
            changeAlpha.setInterpolator(null);changeAlpha.setCurrentFraction(0.5f);
            check(scaled.getAlpha()==0.25f,"自訂動畫屬性回呼");
        }
        {
            android.view.View hitArea=new android.view.View(ctx);
            hitArea.layout(4,8,24,48);
            hitArea.setTranslationX(5f);
            android.graphics.Rect boxHit=new android.graphics.Rect();
            hitArea.getHitRect(boxHit);
            check(boxHit.left==4 && boxHit.top==8 && boxHit.bottom==48,"未掛接檢視命中範圍");
            hitArea.getDrawingRect(boxHit);
            check(boxHit.left==0 && boxHit.top==0 && boxHit.width()==20 && boxHit.height()==40,"繪製區域本地座標");
        }
        {
            android.view.View holderHit=new android.view.View(ctx), childHit=new android.view.View(ctx);
            childHit.layout(10,10,30,50);
            final int[] eventCount={0};
            childHit.setOnTouchListener(new android.view.View.OnTouchListener(){
                public boolean onTouch(android.view.View v,android.view.MotionEvent e){
                    check(e.getX()==10f && e.getY()==20f && e.getRawX()==6f,"觸控委派座標");
                    eventCount[0]++;
                    return true;
                }
            });
            holderHit.setTouchDelegate(new android.view.TouchDelegate(new android.graphics.Rect(5,5,35,55),childHit));
            check(!holderHit.dispatchTouchEvent(android.view.MotionEvent.obtain(1,1,0,3,3,0)) &&
                holderHit.dispatchTouchEvent(android.view.MotionEvent.obtain(1,2,0,6,6,0)) &&
                holderHit.dispatchTouchEvent(android.view.MotionEvent.obtain(1,3,1,6,6,0)) &&
                !holderHit.dispatchTouchEvent(android.view.MotionEvent.obtain(1,4,1,6,6,0)) &&
                eventCount[0]==2,"放大按鈕觸控區域");
        }
        final int[] cancelledViews = {0};
        android.widget.FrameLayout cancelRoot = new android.widget.FrameLayout(ctx) {
            @Override public void onCancelPendingInputEvents() {
                cancelledViews[0] = cancelledViews[0] * 10 + 1;
                super.onCancelPendingInputEvents();
            }
        };
        cancelRoot.addView(new android.view.View(ctx) {
            @Override public void onCancelPendingInputEvents() {
                cancelledViews[0] = cancelledViews[0] * 10 + 2;
                super.onCancelPendingInputEvents();
            }
        });
        cancelRoot.cancelLongPress();
        cancelRoot.cancelPendingInputEvents();
        if (cancelledViews[0] != 12) throw new AssertionError("先取消父檢視再取消子檢視的待處理輸入");
        android.content.res.TypedArray selectors = ctx.obtainStyledAttributes(new int[] {
                android.R.attr.selectableItemBackground, android.R.attr.selectableItemBackgroundBorderless });
        android.graphics.drawable.Drawable pressedIcon = selectors.getDrawable(0);
        if (selectors.getResourceId(0, 0) == selectors.getResourceId(1, 0)
                || pressedIcon == null || !pressedIcon.isStateful()
                || !pressedIcon.setState(new int[]{android.R.attr.state_enabled, android.R.attr.state_pressed})
                || !pressedIcon.setState(new int[]{})) throw new AssertionError("系統選取背景與按下狀態");
        selectors.recycle();
        class States extends android.view.View {
            States(android.content.Context c) { super(c); }
            void verify() {
                if (EMPTY_STATE_SET.length != 0 || WINDOW_FOCUSED_STATE_SET.length != 1 ||
                        WINDOW_FOCUSED_STATE_SET[0] != android.R.attr.state_window_focused ||
                        PRESSED_ENABLED_FOCUSED_SELECTED_WINDOW_FOCUSED_STATE_SET.length != 5 ||
                        !android.util.StateSet.stateSetMatches(ENABLED_FOCUSED_STATE_SET,
                                PRESSED_ENABLED_FOCUSED_SELECTED_WINDOW_FOCUSED_STATE_SET))
                    throw new AssertionError("檢視的組合狀態陣列");
            }
        }
        new States(ctx).verify();
        android.view.animation.AlphaAnimation fade = new android.view.animation.AlphaAnimation(0.1f, 0.9f);
        android.view.animation.Transformation sample = new android.view.animation.Transformation();
        fade.setInterpolator(new android.view.animation.LinearInterpolator());
        fade.setDuration(100);
        fade.setStartOffset(25);
        fade.setFillAfter(true);
        fade.setRepeatMode(android.view.animation.Animation.REVERSE);
        fade.setRepeatCount(1);
        fade.setStartTime(10);
        fade.getTransformation(60, sample);
        check(fade.hasStarted() && !fade.hasEnded() && Math.abs(sample.getAlpha()-0.3f)<0.001f,
                "透明度動畫時間與位移");
        fade.getTransformation(135,sample);
        fade.getTransformation(140,sample);
        fade.getTransformation(190,sample);
        check(Math.abs(sample.getAlpha()-0.7f)<0.001f, "反向重複");
        fade.getTransformation(265,sample);
        check(fade.hasEnded() && !fade.getTransformation(270,sample), "終點後不再排程");
        sample.clear();
        check(sample.getAlpha()==1 && sample.getMatrix().isIdentity(), "清除變換");
        android.view.View animatedView = new android.view.View(ctx);
        animatedView.startAnimation(fade);
        if (animatedView.getAnimation() != fade || fade.hasEnded()) throw new AssertionError("重新啟動動畫");
        animatedView.clearAnimation();
        if (animatedView.getAnimation() != null) throw new AssertionError("清除檢視動畫");
        check(Integer.parseInt("Ff",16)==255 && Integer.valueOf("-80000000",16)==Integer.MIN_VALUE
                && Long.parseLong("-9223372036854775808")==Long.MIN_VALUE
                && Long.valueOf("7fffFFFFffffFFFF",16)==Long.MAX_VALUE
                && Short.parseShort("+１２")==12 && Byte.parseByte("-80",16)==-128, "多進位與整數上下限");
        for (String bad : new String[]{"", "-", "7.0", "2147483648", "-2147483649", "1 "}) {
            try { Integer.parseInt(bad); throw new AssertionError("應拒絕錯誤整數"); }
            catch (NumberFormatException expected) {}
        }
        check(Arrays.hashCode(new byte[]{-1, 2})==932 && Arrays.hashCode(new int[]{})==1
                && Arrays.hashCode((int[])null)==0 && Arrays.hashCode(new boolean[]{false})==1268
                && Arrays.hashCode(new long[]{0x100000002L})==34
                && Arrays.hashCode(new float[]{Float.NaN})==0x7fc0001f
                && Arrays.hashCode(new double[]{-0.0})==0x8000001f, "各型別陣列雜湊");
        class LookupKey {
            final int key;
            LookupKey(int key) { this.key=key; }
            public int hashCode(){return key&1;}
            public boolean equals(Object other){return other instanceof LookupKey&&key==((LookupKey)other).key;}
        }
        LookupKey aKey=new LookupKey(2), sameKey=new LookupKey(2), diffKey=new LookupKey(4);
        java.util.HashMap<LookupKey,LookupKey> keyed=new java.util.HashMap<>();
        keyed.put(aKey,diffKey);
        check(keyed.get(sameKey)==diffKey && !keyed.containsKey(diffKey)
                && keyed.put(sameKey,aKey)==diffKey && keyed.size()==1
                && keyed.remove(sameKey,sameKey), "映射使用自訂相等判斷");
        java.util.Set<LookupKey> keyedSet=new java.util.HashSet<>();
        check(keyedSet.add(aKey)&&!keyedSet.add(sameKey)&&keyedSet.remove(sameKey),"集合的自訂等值鍵");
        java.util.IdentityHashMap<LookupKey,LookupKey> uniqueKey=new java.util.IdentityHashMap<>();
        uniqueKey.put(aKey,aKey);
        check(!uniqueKey.containsKey(sameKey),"身分映射只比對物件身分");
        android.app.admin.DevicePolicyManager policy=ctx.getSystemService(android.app.admin.DevicePolicyManager.class);
        check(policy.getKeyguardDisabledFeatures(null)==android.app.admin.DevicePolicyManager.KEYGUARD_DISABLE_FEATURES_NONE
                && policy.getTrustAgentConfiguration(null,ctx.getComponentName())==null,"沒有鎖定畫面管理政策");
        check(policy==ctx.getSystemService("device_policy") && policy.getActiveAdmins()==null &&
                !policy.isAdminActive(ctx.getComponentName()) && !policy.isDeviceOwnerApp(ctx.getPackageName())
                && !policy.isProfileOwnerApp(ctx.getPackageName()),"未管理工作階段的管理員清單與擁有者");
        userRestrictions(ctx);
        android.app.backup.BackupManager manager=new android.app.backup.BackupManager(ctx);
        manager.dataChanged();
        android.app.backup.BackupManager.dataChanged(name);
        check(manager.requestRestore(null)==-1,"沒有備份來源");
        try {
            android.app.backup.BackupManager.dataChanged("not.installed");
            check(false,"不得修改其他套件的備份狀態");
        } catch(SecurityException expected) { }
        android.location.LocationManager locations=ctx.getSystemService(android.location.LocationManager.class);
        check(locations==ctx.getSystemService(Context.LOCATION_SERVICE) && !locations.isLocationEnabled() &&
              !locations.isProviderEnabled("gps") && locations.getAllProviders().isEmpty(),"無定位來源");
        try {
            locations.getLastKnownLocation("network");
            check(false,"不可未經授權取得位置");
        } catch(SecurityException expected) { }
        android.location.GnssMeasurementsEvent.Callback gpsListener=new android.location.GnssMeasurementsEvent.Callback(){};
        check(locations.getGnssYearOfHardware()==0 && locations.getGnssHardwareModelName()==null,
            "工作階段無定位硬體");
        try{
            locations.registerGnssMeasurementsCallback(gpsListener);
            throw new AssertionError("不得登記未授權的定位接聽器");
        }catch(SecurityException expected){}
        locations.unregisterGnssMeasurementsCallback(gpsListener);
        ctx.revokeUriPermission(android.net.Uri.parse("content://org.example.aux/data"),
            android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION);
        check(ctx.checkUriPermission(android.net.Uri.parse("content://org.example.aux/data"),
              Process.myPid(),Process.myUid(),android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION)
              == PackageManager.PERMISSION_DENIED,"未授予明確的 URI 存取權");
        android.content.RestrictionsManager restrictions=ctx.getSystemService(android.content.RestrictionsManager.class);
        check(restrictions==ctx.getSystemService(Context.RESTRICTIONS_SERVICE) && !restrictions.hasRestrictionsProvider()
                && restrictions.getApplicationRestrictions().isEmpty(),"沒有裝置管理員的應用程式限制");
        String own=name+".PRIVATE";
        check(ctx.checkSelfPermission(own)==PackageManager.PERMISSION_GRANTED
            && ctx.checkPermission(own,android.os.Process.myPid(),android.os.Process.myUid())==PackageManager.PERMISSION_GRANTED
            && packages.checkPermission(own,name)==PackageManager.PERMISSION_GRANTED
            && packages.checkPermission(own,"org.example.other")==PackageManager.PERMISSION_DENIED
            && ctx.checkSelfPermission(name+".UNUSED")==PackageManager.PERMISSION_DENIED
            && ctx.checkSelfPermission(name+".UNKNOWN")==PackageManager.PERMISSION_DENIED
            && ctx.checkSelfPermission(name+".DANGER")==PackageManager.PERMISSION_DENIED,"自訂簽章權限");
        String wakePermission="android.permission.WAKE_LOCK";
        check(ctx.checkSelfPermission(wakePermission)==PackageManager.PERMISSION_GRANTED &&
                packages.checkPermission(wakePermission,name)==PackageManager.PERMISSION_GRANTED &&
                ctx.checkPermission(wakePermission,0,1)==PackageManager.PERMISSION_DENIED,"工作階段權限");
        android.os.PowerManager power=(android.os.PowerManager)ctx.getSystemService(Context.POWER_SERVICE);
        int[] thermalCount={0,0,-1};
        android.os.PowerManager.OnThermalStatusChangedListener thermal=status->{thermalCount[1]++;thermalCount[2]=status;};
        java.util.concurrent.Executor thermalExec=task->{thermalCount[0]++;task.run();};
        power.addThermalStatusListener(thermalExec,thermal);
        check(thermalCount[0]==1 && thermalCount[1]==1 && thermalCount[2]==power.getCurrentThermalStatus(),"溫控回呼執行器與初始狀態");
        try{power.addThermalStatusListener(thermalExec,thermal);throw new AssertionError();}catch(IllegalArgumentException expected){}
        power.removeThermalStatusListener(thermal);
        try{power.removeThermalStatusListener(thermal);throw new AssertionError();}catch(IllegalArgumentException expected){}
        android.os.PowerManager.WakeLock wake=power.newWakeLock(android.os.PowerManager.PARTIAL_WAKE_LOCK,"sample");
        check(!wake.isHeld(),"喚醒鎖初始狀態");
        wake.acquire(); wake.acquire(); wake.release();
        check(wake.isHeld(),"喚醒鎖重入");
        wake.release();
        wake.acquire(1L);
        Thread.sleep(4L);
        check(!wake.isHeld(),"喚醒鎖逾時");
        wake.release();
        wake.setReferenceCounted(false);wake.acquire();wake.acquire();wake.release();
        check(!wake.isHeld(),"非計數喚醒鎖");
        android.net.wifi.WifiManager wifi=ctx.getSystemService(android.net.wifi.WifiManager.class);
        check(wifi==ctx.getSystemService(Context.WIFI_SERVICE) && !wifi.isWifiEnabled() && !wifi.isScanAlwaysAvailable() &&
                wifi.getConnectionInfo().getIpAddress()==0 && wifi.getConnectionInfo().getNetworkId()==-1 &&
                android.net.wifi.WifiManager.calculateSignalLevel(-55,5)==4,"無外部無線網路");
        android.net.wifi.WifiManager.WifiLock wl=wifi.createWifiLock(android.net.wifi.WifiManager.WIFI_MODE_FULL,"test");
        wl.acquire();
        check(wl.isHeld() && !wake.isHeld(),"無線與電源鎖各自計數");
        wl.release();
        android.content.Intent lookup = new android.content.Intent("example.WORK");
        check(packages.queryIntentServices(lookup, PackageManager.MATCH_DEFAULT_ONLY).size() == 1
                && packages.resolveService(lookup, 0).serviceInfo.name.equals(name + ".Helper"),
                "依篩選器查詢服務");
        lookup.setClassName(ctx, name + ".Helper");
        check(packages.queryIntentServices(lookup, 0).size() == 1, "明確指定服務");
        lookup.setClassName("org.other", name + ".Helper");
        check(packages.queryIntentServices(lookup, 0).isEmpty() && packages.resolveService(lookup, 0) == null,
                "其他套件沒有可見服務");
        try {
            packages.getServiceInfo(lookup.getComponent(), 0);
            throw new IllegalStateException("不應查到外部服務");
        } catch (PackageManager.NameNotFoundException expected) {}
        android.provider.SearchRecentSuggestions history =
            new android.provider.SearchRecentSuggestions(ctx,"org.example.aux",3);
        history.clearHistory();
        history.saveRecentQuery("",null);
        history.saveRecentQuery("橘子","水果");
        try {new android.provider.SearchRecentSuggestions(ctx,"org.example.notes",1).saveRecentQuery("甲","乙");
            throw new AssertionError("單行查詢不可指定第二行");}
        catch (IllegalArgumentException expected) {}
        android.content.pm.ProviderInfo prov = packages.resolveContentProvider("org.example.aux",0);
        check(prov!=null && prov.enabled && !prov.exported && name.equals(prov.applicationInfo.packageName)
                && "org.example.notes;org.example.aux".equals(prov.authority)
                && "org.example.READ".equals(prov.readPermission)
                && packages.resolveContentProvider("org.example.unknown",0)==null
                && packages.resolveContentProvider("org.example.disabled",0)==null
                && !packages.resolveContentProvider("org.example.disabled",PackageManager.MATCH_DISABLED_COMPONENTS).enabled,
                "內容提供者別名與停用狀態");
        PackageInfo info = packages.getPackageInfo(name, 0);
        android.os.Bundle metadata = packages.getApplicationInfo(name, PackageManager.GET_META_DATA).metaData;
        check(info.applicationInfo.metaData==null && metadata.getInt("example")==17 &&
              "sample".equals(metadata.getString("title")), "應用程式與元件中繼資料分開");
        metadata.putInt("example",123);
        check(packages.getPackageInfo(name,PackageManager.GET_META_DATA).applicationInfo.metaData.getInt("example")==17,
              "套件中繼資料快照");
        check("Navigation".equals(packages.getApplicationLabel(info.applicationInfo)) &&
                "Navigation".equals(info.applicationInfo.loadLabel(packages)) && "Updated".equals(ctx.getTitle()), "套件標籤與畫面標題");
        check(info.packageName.equals(name) && info.getLongVersionCode() == 1 &&
                info.applicationInfo.targetSdkVersion == 28 &&
                ctx.getApplicationInfo().uid == Process.myUid() &&
                info.applicationInfo.sourceDir.equals(ctx.getPackageCodePath()), "套件內容");
        try {
            packages.getPackageInfo("example.uninstalled", 0);
            throw new IllegalStateException("不應傳回別的套件");
        } catch (PackageManager.NameNotFoundException expected) {}
        try {
            ctx.openFileInput("absent");
            throw new AssertionError("不存在的私有檔案");
        } catch (java.io.FileNotFoundException expected) {}
        FileOutputStream part = ctx.openFileOutput("parts", Context.MODE_PRIVATE);
        part.write(12);
        part.close();
        part = ctx.openFileOutput("parts", Context.MODE_APPEND);
        part.write(21);
        part.close();
        java.io.FileInputStream stored = ctx.openFileInput("parts");
        check(stored.read() == 12 && stored.read() == 21 && stored.read() == -1, "私有檔案附加");
        stored.close();
        check(java.util.Arrays.asList(ctx.fileList()).contains("parts")
                && ctx.deleteFile("parts") && !ctx.deleteFile("parts"), "私有檔案清單和刪除");
        check(ctx.getDir("work", 0).isDirectory() &&
                "app_work".equals(ctx.getDir("work", 0).getName()), "私有目錄");
        check("bb.".contentEquals("aaaa.".replace("aa", "b")) &&
                "x1x2x".equals("12".replace("", "x")), "字串替換");
        android.content.ComponentName partName = new android.content.ComponentName("abc", "abc.Main");
        android.content.ComponentName decoded = android.content.ComponentName.unflattenFromString("abc/.Main");
        check(partName.equals(decoded) && decoded.hashCode() == "abc".hashCode() + "abc.Main".hashCode()
                && "abc/.Main".equals(partName.flattenToShortString())
                && "abc/abc.Main".equals(decoded.flattenToString()), "元件完整名稱與縮寫");
        android.widget.FrameLayout parentInsets = new android.widget.FrameLayout(ctx);
        View childInsets=new View(ctx);
        childInsets.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            public WindowInsets onApplyWindowInsets(View view, WindowInsets insets) {
                return insets.consumeSystemWindowInsets();
            }
        });
        parentInsets.addView(childInsets);
        WindowInsets edge=new WindowInsets.Builder().setSystemWindowInsets(Insets.of(1,2,3,4)).build();
        check(parentInsets.dispatchApplyWindowInsets(edge).isConsumed() && !edge.isConsumed(),"子檢視接收並消耗視窗邊距");
        android.accounts.Account local = new android.accounts.Account("example", "org.test");
        android.accounts.Account other = new android.accounts.Account(new String("example"), "org.test");
        check(local.equals(other) && local.hashCode() == other.hashCode()
                && local.name.equals("example") && local.type.equals("org.test"), "帳戶值");
        android.accounts.AccountManager accounts = android.accounts.AccountManager.get(ctx);
        android.accounts.OnAccountsUpdateListener listenerProbe = new android.accounts.OnAccountsUpdateListener(){
            public void onAccountsUpdated(android.accounts.Account[] entries) {
                if(entries.length!=0 || android.os.Looper.myLooper()!=android.os.Looper.getMainLooper())
                    throw new AssertionError("帳戶回呼清單或執行緒不符");
                accountEvents++;
            }
        };
        accounts.addOnAccountsUpdatedListener(listenerProbe,null,false);
        try {
            accounts.addOnAccountsUpdatedListener(listenerProbe,null,true);
            throw new AssertionError("重複登記帳戶監聽器");
        } catch(IllegalStateException expected) { }
        accounts.removeOnAccountsUpdatedListener(listenerProbe);
        accounts.addOnAccountsUpdatedListener(listenerProbe,new android.os.Handler(android.os.Looper.getMainLooper()),true,new String[]{"org.test"});
        android.accounts.AccountManagerFuture<android.accounts.Account[]> future =
                accounts.getAccountsByTypeAndFeatures("org.test",new String[]{"one"},
                new android.accounts.AccountManagerCallback<android.accounts.Account[]>() {
                    public void run(android.accounts.AccountManagerFuture<android.accounts.Account[]> result) {
                        try {
                            check(result.getResult().length==0 && Looper.myLooper()==Looper.getMainLooper(),"帳戶功能快照");
                            accountEvents++;
                        } catch (Exception e) {throw new AssertionError(e);}
                    }
                },null);
        try {
            check(future.isDone() && !future.cancel(true) && !future.isCancelled()
                && future.getResult(1,java.util.concurrent.TimeUnit.SECONDS).length==0,"帳戶功能查詢");
        } catch (Exception e) {throw new AssertionError(e);}
        check(accountEvents==0,"帳戶回呼應非同步派送");
        check(accounts == ctx.getSystemService(Context.ACCOUNT_SERVICE) &&
                accounts.getAccounts().length == 0 && accounts.getAccountsByType(local.type).length == 0,
                "建立帳戶值不等於登入");
        android.os.Bundle identities=new android.os.Bundle();
        identities.putParcelableArray("none",accounts.getAccountsByTypeForPackage(local.type,ctx.getPackageName()));
        identities.putParcelableArray("absent",null);
        identities.putParcelableArray("objects",new android.accounts.Account[]{local,null,other});
        identities.putParcelable("one",local);
        android.os.Parcel identityParcel=android.os.Parcel.obtain();
        identityParcel.writeBundle(identities);
        identityParcel.setDataPosition(0);
        android.os.Bundle roundTrip=identityParcel.readBundle();
        android.os.Parcelable[] objects=roundTrip.getParcelableArray("objects");
        check(roundTrip.getParcelableArray("none").length==0 && roundTrip.getParcelableArray("absent")==null
                && objects.length==3 && objects[0]!=local && objects[0].equals(local) && objects[1]==null
                && objects[2].equals(other) && local.equals(roundTrip.getParcelable("one"))
                && accounts.getAccounts().length==0 && identityParcel.dataAvail()==0,
                "帳戶值與 Parcelable 陣列的傳輸不建立登入身分");
        identityParcel.recycle();
        check(android.os.Environment.MEDIA_UNMOUNTED.equals(android.os.Environment.getExternalStorageState())
                && ctx.getExternalCacheDir()==null && ctx.getExternalFilesDir(null)==null
                && ctx.getExternalMediaDirs()[0]==null
                && !android.os.Environment.getExternalStoragePublicDirectory("Movies").exists(),
                "工作階段沒有掛載主機目錄");
        File target = ctx.getFileStreamPath("profile");
        check(target.createNewFile() && target.listFiles() == null, "檔案狀態");
        File dir = ctx.getFilesDir();
        check(dir.list().length == 1 && dir.listFiles()[0].getPath().equals(target.getPath())
                && target.delete(), "工作階段內檔案清單");
        File staged = new File(dir, "stage");
        FileOutputStream stagedOut = new FileOutputStream(staged);
        stagedOut.write(23);
        stagedOut.close();
        FileOutputStream previousOut = new FileOutputStream(target);
        previousOut.write(42);
        previousOut.close();
        java.io.FileInputStream previousIn = new java.io.FileInputStream(target);
        check(!staged.renameTo(new File(dir, "../escape")) && staged.exists() &&
                staged.renameTo(target) && !staged.exists() && previousIn.read()==42,"更名後保留舊開啟檔案");
        previousIn.close();
        java.io.FileInputStream currentIn = new java.io.FileInputStream(target);
        check(currentIn.read()==23 && target.delete(), "更名後的新檔內容");
        currentIn.close();
        File origDir = new File(dir,"base");
        File movedDir = new File(dir,"renamed");
        File movedFile = new File(movedDir,"child");
        check(origDir.mkdir() && new File(origDir,"child").createNewFile() &&
                !origDir.renameTo(new File(origDir,"invalid")) && origDir.renameTo(movedDir) &&
                movedFile.delete() && movedDir.delete(), "工作階段目錄更名");
        check(android.os.Build.VERSION.INCREMENTAL.equals(android.os.Build.ID) &&
                android.os.Build.VERSION.BASE_OS.isEmpty() && android.os.Build.VERSION.SECURITY_PATCH.isEmpty(),
                "執行環境版本");
        try {
            ctx.getFileStreamPath("../private");
            throw new IllegalStateException("不應接受子路徑");
        } catch (IllegalArgumentException expected) {}
        check(java.util.List.class.isInterface() && !String.class.isInterface() &&
                !Example.class.isInterface() && Example.class.getDeclaredMethods().length == 0 &&
                Example.class.getMethods().length > 0, "SDK 和 DEX 方法旗標");
        check("Hello".equalsIgnoreCase("hELLO") && !"x".equalsIgnoreCase(null)
                && "Σσ".equalsIgnoreCase("ςΣ") && !"ß".equalsIgnoreCase("ss") &&
                "a".compareToIgnoreCase("B") < 0 && "😀Å".regionMatches(true,2,"å",0,1)
                && !"a".regionMatches(0,"a",0,2), "忽略大小寫與 UTF-16 區間");
        check(Float.parseFloat("  -.5e+1f ")==-5f && Float.valueOf("3.125").floatValue()==3.125f &&
                Double.parseDouble("2.5D")==2.5 && Float.isInfinite(Float.parseFloat("-Infinity")), "浮點文字讀取");
        try {
            Float.parseFloat("inf");
            throw new IllegalStateException("無效格式被接受");
        } catch (NumberFormatException expected) {}
        byte[] values = new byte[]{0,127,-1,-128,3,4,5,6,7,8};
        byte[] copied = values.clone();
        android.util.Pair<String, String> tuple = android.util.Pair.create("k", null);
        check(tuple.first.equals("k") && tuple.second == null && tuple.hashCode() == "k".hashCode()
                && tuple.equals(new android.util.Pair<String, String>(new String("k"), null)), "配對值");
        Object[] mixed = {"one", null, new Object()};
        String[] narrow = {"old", "old", "old"};
        try {
            System.arraycopy(mixed, 0, narrow, 0, 3);
            throw new IllegalStateException("不可複製不相容的元素");
        } catch (ArrayStoreException expected) {
            check("one".equals(narrow[0]) && narrow[1] == null && "old".equals(narrow[2]),
                    "陣列部分複製結果");
        }
        try {
            Object[] any = narrow;
            any[0] = new Object();
            throw new IllegalStateException("不可寫入不相容的元素");
        } catch (ArrayStoreException expected) {}
        System.arraycopy(values,1,copied,0,4);
        System.arraycopy(copied,0,copied,1,3);
        check(copied[0]==127 && copied[1]==127 && copied[2]==-1 && copied[3]==-128 &&
                !Arrays.equals(copied,values), "重疊位元組複製及符號擴展");
        Arrays.sort(copied,0,4);
        check(copied[0]==-128 && Arrays.binarySearch(copied,0,4,(byte)-1)==1, "有號位元組排序");
        byte[] sub = Arrays.copyOfRange(copied,8,12);
        Arrays.fill(sub,2,4,(byte)-2);
        check(Arrays.equals(sub,new byte[]{7,8,-2,-2}), "位元組陣列填入");
        String value=new String(new byte[]{65,66,67});
        String literal="ABC";
        check(value!=literal && value.intern()==literal && value.toString()==value &&
                Integer.valueOf(123)==Integer.valueOf(123) && Byte.valueOf((byte)-7)==Byte.valueOf((byte)-7),
                "字串常值與數值裝箱身分");
        Pattern repeatedWord=Pattern.compile("[\\w-]{40}");
        String forty="一二三四五六七八九十"+"0123456789"+"一二三四五六七八九十"+"0123456789";
        check(repeatedWord.matcher(forty).matches() && !repeatedWord.matcher(forty+"x").matches(),
                "重複 Unicode 字元類的編譯預算");
        Pattern exact=Pattern.compile("a.b",Pattern.CASE_INSENSITIVE|Pattern.LITERAL);
        check(exact.flags()==18 && exact.pattern().equals("a.b") && exact.matcher("A.B").matches()
                && !exact.matcher("axb").matches() && "axb".matches("a.b"), "正規表示式旗標與快取隔離");
        Matcher found=Pattern.compile("^(é.+)$",Pattern.CASE_INSENSITIVE|Pattern.MULTILINE).matcher("別行\nÉ文\n尾");
        check(!found.lookingAt() && found.find() && found.start()==3 && found.group(1).equals("É文"),
                "正規表示式大小寫與位置");
        check(Pattern.compile("a|ab",Pattern.DOTALL).matcher("ab").matches(), "完整字串的替代分支");
        Object anonymous = new Object() {};
        check(anonymous.getClass().getEnclosingClass() == PlatformChecks.class &&
                "context".equals(anonymous.getClass().getEnclosingMethod().getName()) &&
                anonymous.getClass().getEnclosingConstructor() == null &&
                Example.class.getDeclaringClass() == PlatformChecks.class &&
                Example.class.newInstance().number == 17, "DEX 巢狀型別與建構子");
        try {
            Hidden.class.newInstance();
            throw new IllegalStateException("不應呼叫私有建構子");
        } catch (IllegalAccessException expected) {}
    }
    static void preferences(Activity ctx) throws Exception {
        LinkedHashSet<String> tags = new LinkedHashSet<>();
        check(tags.addAll(Arrays.asList("one", "two", "one")) && tags.size() == 2, "插入集合");
        SharedPreferences watched=ctx.getSharedPreferences("watch",0);
        int[] callbacks={0};
        SharedPreferences.OnSharedPreferenceChangeListener subscriber=(store,key)->{
            check(store==watched && "done".equals(store.getString("status","")) && store.getInt("seq",0)==9,
                "回呼須看得到整批異動");
            callbacks[0]++;
        };
        watched.registerOnSharedPreferenceChangeListener(subscriber);
        watched.registerOnSharedPreferenceChangeListener(subscriber);
        ctx.getSharedPreferences("watch",0).edit().putInt("seq",5).putString("status","done").putInt("seq",9).commit();
        watched.edit().putString("status",new String("done")).apply();
        watched.unregisterOnSharedPreferenceChangeListener(subscriber);
        watched.edit().remove("seq").apply();
        check(callbacks[0]==2,"變更監聽器去重與取消");
        SharedPreferences prefs = ctx.getSharedPreferences("session",0);
        SharedPreferences.Editor edit = prefs.edit().putStringSet("tags", tags).putLong("stamp", 0x1234567887654321L);
        tags.clear();
        LinkedList<String> list = new LinkedList<>();
        list.add("A");
        list.offer("B");
        list.addLast("C");
        ListIterator<String> cursor = list.listIterator(2);
        check(cursor.previous().equals("B") && cursor.nextIndex() == 1, "清單向後走訪");
        cursor.set("b");
        cursor.add("a");
        check(cursor.next().equals("b"), "插入清單游標");
        cursor.remove();
        Iterator<String> iterator = list.iterator();
        iterator.next();
        iterator.remove();
        check(list.getFirst().equals("a") && list.getLast().equals("C"), "清單移除");
        check(Float.floatToIntBits(Math.signum(-0f)) == Float.floatToIntBits(-0f) &&
                Math.signum(-5.0) == -1.0, "浮點數正負號");
        check(!prefs.contains("tags") && edit.commit() && prefs.getStringSet("tags", null).size() == 2 &&
                prefs.getLong("stamp", 0) == 0x1234567887654321L, "偏好設定快照");
        try {
            prefs.getInt("stamp", 0);
            throw new IllegalStateException("設定型別錯誤");
        } catch (ClassCastException expected) {}
        java.util.Map<String,?> snapshot = prefs.getAll();
        check(snapshot.size()==2 && snapshot.get("stamp").equals(0x1234567887654321L) &&
                ((java.util.Set<?>)snapshot.get("tags")).size()==2, "設定值型別");
        snapshot.clear();
        check(prefs.contains("tags"), "設定快照與儲存內容隔離");
        edit.putStringSet("tags", null).apply();
        check(!prefs.contains("tags"), "移除偏好設定");
        edit.putString("name", "abc").clear().apply();
        check(!prefs.contains("stamp") && prefs.getString("name","").contains("bc"), "重設偏好設定");
        JSONObject record = new JSONObject().put("n",42).put("v", JSONObject.NULL).put("ok",true);
        JSONObject copy = new JSONObject(record.toString());
        check(copy.has("v") && copy.isNull("v") && copy.getInt("n") == 42 && copy.getBoolean("ok") &&
                copy.optString("unknown", "fallback").equals("fallback"), "JSON 物件回讀");
        copy.put("v",(Object)null);
        check(!copy.has("v") && copy.length() == 2, "JSON 空值移除");
        long bigJson=0x100000000000001L;
        org.json.JSONArray nestedJson=new org.json.JSONArray().put(7).put(bigJson).put("3.25").put(copy).put(JSONObject.NULL);
        record.put("items",nestedJson).put("large",bigJson).put("rate",1.5);
        org.json.JSONArray restoredJson=record.getJSONArray("items");
        check(record.optLong("large")==bigJson && record.getLong("large")==bigJson &&
              record.optLong("absent",bigJson)==bigJson && record.getDouble("rate")==1.5 &&
              record.optDouble("absent",2.25)==2.25 && Double.isNaN(record.optDouble("ok")) &&
              restoredJson.optInt(0)==7 && restoredJson.getLong(1)==bigJson && restoredJson.optLong(-1,63)==63 &&
              restoredJson.getDouble(2)==3.25 && restoredJson.getJSONObject(3).getBoolean("ok") &&
              restoredJson.get(4)==JSONObject.NULL && record.optJSONObject("items")==null &&
              restoredJson.optInt(80,36)==36 && restoredJson.optString(10).equals(""),"巢狀 JSON 讀寫與預設值");
        try {record.getLong("ok");throw new AssertionError("布林值不可當成整數");}
        catch(org.json.JSONException expected){}
        try {record.put("rate",Double.NaN);throw new AssertionError("JSON 不可接受 NaN");}
        catch(org.json.JSONException expected){}
    }
    static void mapped(Activity ctx) throws Exception {
        File file = ctx.getFileStreamPath("mapped.bin");
        PrintStream prior = System.out;
        PrintStream output = new PrintStream(new FileOutputStream(file), true);
        System.setOut(output);
        System.out.println("abc");
        System.setOut(prior);
        output.close();
        check(file.length() == 4 && file.setLastModified(123456789L) && file.lastModified() == 123456789L,
                "私人串流與修改時間");
        check(file.setReadable(false) && !file.canRead() && file.setReadable(true), "工作階段讀取權限");
        java.io.InputStream input = new java.io.FileInputStream(file);
        check(!input.markSupported(), "檔案串流不支援標記");
        input.mark(1);
        try {
            input.reset();
            throw new IllegalStateException("未提供標記的串流不應復位");
        } catch (java.io.IOException expected) {}
        java.io.BufferedInputStream buffered = new java.io.BufferedInputStream(input);
        check(buffered.markSupported() && buffered.available() == 4, "緩衝串流可標記");
        buffered.mark(8);
        byte[] head = new byte[3];
        check(buffered.read(head) == 3 && head[2] == 'c', "記住已讀的前綴");
        buffered.reset();
        check(buffered.read() == 'a' && buffered.available() == 3, "重讀前綴");
        buffered.mark(8);
        check(buffered.read() == 'b', "重新標記保留既有前綴");
        buffered.reset();
        check(buffered.read() == 'b' && buffered.read() == 'c' && buffered.read() == 10 && buffered.read() == -1, "重讀後銜接來源");
        buffered.close();
        check(new String(new char[]{'x','字','元','y'}, 1, 2).equals("字元"), "UTF-16 陣列部分複製");
        RandomAccessFile stream = new RandomAccessFile(file, "rw");
        check("abc".equals(stream.readLine()) && stream.readLine()==null,"檔案逐行讀取");
        stream.writeInt(0x89abcdef);
        stream.writeLong(0x1122334455667788L);
        stream.seek(4);
        check(stream.readByte()==-119 && stream.skipBytes(3)==3 && stream.readLong()==0x1122334455667788L,
                "大端序基本型別及檔案位置");
        stream.seek(4);
        check(stream.readInt()==0x89abcdef,"大端序帶符號整數");
        stream.seek(14);
        byte[] partial=new byte[5];
        try {
            stream.readFully(partial,1,3);
            throw new IllegalStateException("缺少檔尾例外");
        } catch(java.io.EOFException expected) {
            check(partial[1]==0x77 && partial[2]==-120 && stream.getFilePointer()==16,"讀到檔尾時保留已讀部分");
        }
        stream.setLength(4);
        stream.seek(0);
        FileChannel channel = stream.getChannel();
        MappedByteBuffer rw = channel.map(FileChannel.MapMode.READ_WRITE, 0, 16);
        MappedByteBuffer ro = channel.map(FileChannel.MapMode.READ_ONLY, 0, 16);
        MappedByteBuffer copy = channel.map(FileChannel.MapMode.PRIVATE, 0, 16);
        java.nio.ByteBuffer partBuffer=ro.duplicate();
        partBuffer.limit(4);
        java.nio.charset.Charset utfDecoder=java.nio.charset.StandardCharsets.UTF_8;
        byte[] boundedText="_甲🌏乙_".getBytes(utfDecoder);
        java.nio.ByteBuffer textInput=java.nio.ByteBuffer.wrap(boundedText,1,boundedText.length-2).asReadOnlyBuffer();
        java.nio.CharBuffer letters=utfDecoder.decode(textInput);
        check(!textInput.hasRemaining() && textInput.position()==boundedText.length-1 &&
              letters.length()==4 && letters.remaining()==4 && letters.get()=='甲' && letters.charAt(2)=='乙'
              && letters.get(0)=='甲' && "🌏乙".equals(letters.toString()),"剩餘範圍與 UTF-16 位置");
        java.nio.ByteBuffer encoded=utfDecoder.encode(letters);
        check(!letters.hasRemaining() && encoded.remaining()==7 && "🌏乙".equals(utfDecoder.decode(encoded).toString()),
            "字元與位元組緩衝區往返");
        check("�".equals(utfDecoder.decode(java.nio.ByteBuffer.wrap(new byte[]{(byte)0xff})).toString())
            && !utfDecoder.decode(java.nio.ByteBuffer.allocate(0)).hasRemaining(),"無效與空的位元組");
        java.nio.ByteBuffer sameBuffer=java.nio.ByteBuffer.wrap(new byte[]{-1,97,98,99,10},1,4);
        check(rw.equals(ro) && partBuffer.equals(sameBuffer) && partBuffer.compareTo(sameBuffer)==0
                && sameBuffer.hashCode()==partBuffer.hashCode() && !partBuffer.equals(ro)
                && sameBuffer.position()==1 && partBuffer.position()==0 && !rw.equals(null),
                "剩餘緩衝區比較不移動位置");
        check(java.nio.ByteBuffer.wrap(new byte[]{-1}).compareTo(sameBuffer)<0,"有號位元組比較");
        check(rw.getInt() == 0x6162630a && rw.isDirect() && !rw.hasArray() && ro.isReadOnly(), "映射初值");
        rw.order(ByteOrder.LITTLE_ENDIAN).putLong(0x0102030405060708L);
        rw.force();
        stream.seek(4);
        check(stream.read() == 8 && ro.getInt(4) == 0x08070605 && copy.getLong(4) == 0,
                "映射位元組順序與共享內容");
        byte[] batch = new byte[6];
        ro.get(batch, 1, 4);
        check(batch[0] == 0 && batch[1] == 'a' && batch[4] == 10 && ro.position() == 4, "映射批次讀取");
        rw.put(batch, 1, 4);
        check(ro.getInt(12) == 0x6162630a, "映射批次寫入");
        java.nio.ByteBuffer buffer = java.nio.ByteBuffer.wrap(batch);
        buffer.position(2);
        buffer.put(batch, 1, 4);
        check(batch[2] == 'a' && batch[3] == 'b' && batch[5] == 10, "重疊緩衝區");
        try {
            buffer.get(batch);
            throw new IllegalStateException("剩餘空間不足仍可讀取");
        } catch (java.nio.BufferUnderflowException expected) {}
        check(buffer.position() == 6, "批次讀取失敗時保留位置");
        buffer.rewind();
        buffer.get(batch, 1, 5);
        check(batch[1] == 0 && batch[4] == 'b' && buffer.position() == 5, "重疊批次讀取");
        stream.close();
        try {
            ro.put((byte)0);
            throw new IllegalStateException("唯讀映射允許寫入");
        } catch (ReadOnlyBufferException expected) {}
        check(file.delete() && file.createNewFile(), "重新建立同名檔");
        rw.putInt(4, 33);
        check(ro.getInt(4) == 0x21000000 && file.length() == 0 && file.delete(), "舊映射接管新檔案");
    }
    static final class HoldingExecutor extends java.util.concurrent.AbstractExecutorService {
        Runnable queued;
        int wrapped;
        public void execute(Runnable command) { queued=command; }
        protected <T> java.util.concurrent.RunnableFuture<T> newTaskFor(java.util.concurrent.Callable<T> command) {
            wrapped++;
            return super.newTaskFor(command);
        }
        public boolean isShutdown(){return false;}
        public boolean isTerminated(){return false;}
        public void shutdown(){}
        public java.util.List<Runnable> shutdownNow(){return java.util.Collections.emptyList();}
        public boolean awaitTermination(long delay, TimeUnit unit){return false;}
    }
    static int asyncEvents;
    static final class AsyncProbe extends android.os.AsyncTask<String,Integer,String> {
        protected void onPreExecute() {
            check(Looper.myLooper()==Looper.getMainLooper(),"主執行緒準備工作");
            asyncEvents++;
        }
        protected String doInBackground(String... data) {
            check(Looper.myLooper()!=Looper.getMainLooper() && "input".equals(data[0]),"背景工作參數");
            publishProgress(3);
            try {Thread.sleep(1);} catch(InterruptedException e) {throw new IllegalStateException(e);}
            return "done";
        }
        protected void onProgressUpdate(Integer... values) {
            check(Looper.myLooper()==Looper.getMainLooper() && values[0]==3,"進度回呼");
            asyncEvents+=10;
        }
        protected void onPostExecute(String result) {
            check(Looper.myLooper()==Looper.getMainLooper() && "done".equals(result),"主執行緒取得背景結果");
            asyncEvents+=100;
        }
        protected void onCancelled(String result) {
            check(isCancelled() && Looper.myLooper()==Looper.getMainLooper(),"取消回呼");
            asyncEvents+=1000;
        }
    }
    static void conditions() throws Exception {
        final java.util.concurrent.locks.ReentrantLock lock=new java.util.concurrent.locks.ReentrantLock();
        final java.util.concurrent.locks.Condition ready=lock.newCondition(), other=lock.newCondition();
        final CountDownLatch entered=new CountDownLatch(1);
        final int[] signal={0};
        try{ready.signal();throw new AssertionError("無鎖發送");}catch(IllegalMonitorStateException ok){}
        Thread thread=new Thread(new Runnable(){public void run(){
            lock.lock();lock.lock();
            try{
                entered.countDown();
                long remaining=ready.awaitNanos(5000000000L);
                check(remaining>0L && remaining<5000000000L,"背景條件剩餘時間");
                check(lock.getHoldCount()==2 && signal[0]==1,"條件等待恢復重入次數");
                signal[0]++;
            }catch(InterruptedException e){throw new AssertionError(e);}
            finally{lock.unlock();lock.unlock();}
        }});
        thread.start();
        entered.await();
        lock.lock();other.signalAll();
        check(!other.await(1,TimeUnit.MILLISECONDS) && signal[0]==0,"相同鎖的不同條件");
        check(other.awaitNanos(1000000L)<=0 && lock.getHoldCount()==1,"主執行緒條件逾時");
        signal[0]=1;ready.signalAll();
        lock.unlock();thread.join();
        check(signal[0]==2 && !lock.isLocked(),"條件完成");
        lock.lock();
        final CountDownLatch trying=new CountDownLatch(1);
        Thread contender=new Thread(new Runnable(){public void run(){
            trying.countDown();
            try {check(lock.tryLock(1,TimeUnit.SECONDS),"等待已持有的鎖");}catch(InterruptedException e){throw new AssertionError(e);}
            signal[0]++;lock.unlock();
        }});
        contender.start();trying.await();
        check(signal[0]==2,"持有者尚未釋放");lock.unlock();contender.join();
        check(signal[0]==3,"取得鎖後恢復");
    }
    static void objectWaits() throws Exception {
        conditions();
        final Object gate = new Object();
        try {gate.wait(1);throw new AssertionError("未持有物件鎖");} catch(IllegalMonitorStateException ok){}
        final CountDownLatch entered=new CountDownLatch(3), first=new CountDownLatch(1);
        final int[] trace={0,0};
        Runnable sleeper=new Runnable(){public void run(){
            synchronized(gate){synchronized(gate){
                entered.countDown();
                try {
                    gate.wait();
                    check(Thread.holdsLock(gate),"喚醒後取得物件鎖");
                    trace[0]++;first.countDown();
                } catch(InterruptedException e) {
                    check(Thread.holdsLock(gate)&&!Thread.currentThread().isInterrupted(),"中斷後取得物件鎖");
                    trace[1]++;
                }
            }}
        }};
        Thread x=new Thread(sleeper), y=new Thread(sleeper), z=new Thread(sleeper);
        x.start();y.start();z.start();
        entered.await();
        z.interrupt();z.join();
        synchronized(gate) {gate.notify();}
        first.await();
        check(trace[0]==1 && trace[1]==1,"單次通知與中斷");
        synchronized(gate) {gate.notifyAll();}
        x.join(); y.join();
        check(trace[0]==2 && trace[1]==1,"通知剩下的工作");
        synchronized(gate){ synchronized(gate){
            new Thread(new Runnable(){public void run(){synchronized(gate){trace[0]++;gate.notify();}}}).start();
            gate.wait();
            check(Thread.holdsLock(gate)&&trace[0]==3,"主執行緒等待");
            gate.wait(0,200000);
            check(Thread.holdsLock(gate),"等待到期");
        }}
        final android.os.HandlerThread dispatcher=new android.os.HandlerThread("queue-wait");
        check(dispatcher.getId()>0 && dispatcher.getId()==((Thread)dispatcher).getId() &&
            dispatcher.getId()!=Thread.currentThread().getId(),"訊息執行緒沿用 Thread 識別碼");
        dispatcher.start();
        final android.os.Handler h=new android.os.Handler(dispatcher.getLooper());
        final CountDownLatch waiting=new CountDownLatch(1);
        h.post(new Runnable(){public void run(){
            synchronized(gate) {
                waiting.countDown();
                try {
                    gate.wait();
                    Thread.sleep(1);
                    check(Thread.holdsLock(gate) && ++trace[0]==4,"訊息內恢復物件鎖");
                } catch(InterruptedException e){throw new AssertionError(e);}
            }
        }});
        h.post(new Runnable(){public void run(){
            check(++trace[0]==5,"訊息內暫停不得重複派送");
            dispatcher.quitSafely();
        }});
        waiting.await();
        synchronized(gate) {gate.notify();}
        dispatcher.join(2000);
        check(trace[0]==5 && !dispatcher.isAlive(),"恢復訊息迴圈");
    }
    static void workers() throws Exception {
        objectWaits();
        AsyncProbe firstWork=new AsyncProbe();
        firstWork.executeOnExecutor(android.os.AsyncTask.SERIAL_EXECUTOR,"input");
        AsyncProbe secondWork=new AsyncProbe();
        secondWork.execute("cancel");
        check(secondWork.cancel(false) && !secondWork.cancel(false) && asyncEvents==2,"非同步工作啟動及取消");
        try {firstWork.execute("duplicate");throw new IllegalStateException("重複執行工作");}
        catch(IllegalStateException expected){check(!"重複執行工作".equals(expected.getMessage()),"拒絕重複工作");}
        HoldingExecutor holder=new HoldingExecutor();
        java.util.concurrent.Future<String> delayedValue=holder.submit(()->"ready");
        check(holder.wrapped==1 && !delayedValue.isDone(),"工作須交給覆寫的排程器");
        holder.queued.run();
        check("ready".equals(delayedValue.get()),"Callable 結果");
        java.util.concurrent.Future<Integer> delayedInt=holder.submit(()->{},42);
        holder.queued.run();
        check(delayedInt.get()==42,"Runnable 預設結果");
        java.io.ObjectStreamField primitive = new java.io.ObjectStreamField("value", int.class);
        java.io.ObjectStreamField array = new java.io.ObjectStreamField("items", String[].class, true);
        check(primitive.isPrimitive() && primitive.getTypeCode() == 'I' && primitive.getTypeString() == null &&
                primitive.compareTo(array) < 0 && array.isUnshared() && array.getType() == String[].class &&
                array.getName().equals("items") && array.getTypeString().equals("[Ljava/lang/String;"), "序列化欄位資訊");
        check(android.system.Os.sysconf(android.system.OsConstants._SC_CLK_TCK)>0 &&
                android.system.Os.sysconf(android.system.OsConstants._SC_PAGESIZE)>=4096 &&
                android.system.Os.sysconf(android.system.OsConstants._SC_NPROCESSORS_ONLN)==Runtime.getRuntime().availableProcessors(),
                "Android 系統組態");
        java.util.concurrent.atomic.LongAdder counter=new java.util.concurrent.atomic.LongAdder();
        counter.add(Long.MAX_VALUE);
        counter.increment();
        check(counter.sum()==Long.MIN_VALUE,"長整數累加溢位");
        counter.decrement();
        check(counter.sumThenReset()==Long.MAX_VALUE && counter.longValue()==0, "長整數讀後清零");
        java.util.concurrent.atomic.DoubleAdder doubles=new java.util.concurrent.atomic.DoubleAdder();
        doubles.add(3.5);
        doubles.add(-0.25);
        check(doubles.intValue()==3 && doubles.sumThenReset()==3.25 && doubles.sum()==0.0,"浮點累加");
        java.util.concurrent.atomic.AtomicLong wide = new java.util.concurrent.atomic.AtomicLong(0x100000001L);
        check(!wide.compareAndSet(1, 42) && wide.compareAndSet(0x100000001L, Long.MAX_VALUE) &&
                wide.incrementAndGet() == Long.MIN_VALUE && wide.getAndAdd(1) == Long.MIN_VALUE &&
                wide.longValue() == Long.MIN_VALUE+1, "原子長整數高位元與溢位");
        java.util.UUID u = java.util.UUID.fromString("8899aabb-ccdd-1eff-8555-66778899aabb");
        check(u.getMostSignificantBits()==0x8899aabbccdd1effL && u.getLeastSignificantBits()==0x855566778899aabbL
                && u.equals(new java.util.UUID(u.getMostSignificantBits(),u.getLeastSignificantBits()))
                && u.version()==1 && u.variant()==2 && u.timestamp()==0xeffccdd8899aabbL
                && u.node()==0x66778899aabbL && u.clockSequence()==0x555, "UUID 兩組長整數與時間欄位");
        java.lang.ref.ReferenceQueue<Object> refs = new java.lang.ref.ReferenceQueue<>();
        java.lang.ref.PhantomReference<Object> phantom = new java.lang.ref.PhantomReference<>(u,refs);
        check(phantom.get()==null && refs.poll()==null && phantom.enqueue() && !phantom.enqueue()
                && phantom.isEnqueued() && refs.poll()==phantom && !phantom.isEnqueued()
                && !phantom.enqueue() && refs.poll()==null, "虛參照與單次排入佇列");
        long start = SystemClock.elapsedRealtime();
        long millis = SystemClock.elapsedRealtimeNanos()/1000000L;
        check(start<=millis && millis<=SystemClock.elapsedRealtime() && SystemClock.currentThreadTimeMillis()>=0,
                "含休眠時間的毫秒及奈秒時鐘");
        check(!Process.isIsolated() && Process.myUid()==10000,"非隔離的套件程序");
        check(android.os.Build.HARDWARE.length()>0 && android.os.Build.SUPPORTED_ABIS.length>0
                && android.os.Build.SUPPORTED_ABIS[0].equals(android.os.Build.CPU_ABI),"同架構 ABI");
        check(Process.isApplicationUid(Process.myUid()) && Process.isApplicationUid(119999)
                && !Process.isApplicationUid(-1) && !Process.isApplicationUid(9999)
                && !Process.isApplicationUid(20000) && !Process.isApplicationUid(99000),"跨使用者應用程式身分");
        check(Process.is64Bit()==(android.os.Build.SUPPORTED_64_BIT_ABIS.length!=0),"程序架構");
        java.security.Provider p=new java.security.Provider("Example",1.5,"test") {};
        java.security.Provider q=new java.security.Provider("Second",2.0,"test") {};
        check(p.getName().equals("Example") && p.getInfo().equals("test") && p.getVersion()==1.5 &&
                p.getService("Example","Missing")==null && p.stringPropertyNames().contains("Provider.id version"),
                "服務提供者識別屬性");
        check(p.put("Test.Alpha","example.Alpha")==null && p.put("Alg.Alias.Test.A","Alpha")==null,
                "提供者服務與別名");
        java.security.Provider.Service entry=p.getService("Test","a");
        check(entry.getProvider()==p && entry.getAlgorithm().equals("Alpha") &&
                entry.getClassName().equals("example.Alpha"),"提供者服務描述");
        check(java.security.Security.insertProviderAt(p,1)==1 && java.security.Security.addProvider(p)==-1 &&
                java.security.Security.insertProviderAt(q,1)==1 && java.security.Security.getProvider("Example")==p,
                "服務提供者順序和重複登錄");
        java.security.Provider[] snapshot=java.security.Security.getProviders();
        java.security.Security.removeProvider("Second");
        java.security.Security.removeProvider("Example");
        check(snapshot[0]==q && snapshot[1]==p && java.security.Security.getProvider("Example")==null,"服務提供者快照");
        check(Process.getElapsedCpuTime()>=0,"程序 CPU 計時");
        javax.net.ssl.SSLContext tls=javax.net.ssl.SSLContext.getInstance("TLSv1.2");
        check(tls.getProvider()==java.security.Security.getProvider("AgenticOS") &&
                tls.getProtocol().equals("TLSv1.2"),"TLS 提供者與協定");
        try {
            tls.getSocketFactory();
            throw new IllegalStateException("未初始化的 TLS 提供了通訊端工廠");
        } catch(IllegalStateException expected) {
            check(expected.getMessage().contains("SSLContext"),"未初始化的 TLS 組態");
        }
        try {
            tls.init(null, new javax.net.ssl.TrustManager[0],null);
            throw new IllegalStateException("自訂信任管理員被忽略");
        } catch(java.security.KeyManagementException expected) {}
        try {
            javax.net.ssl.SSLContext.getInstance("missing");
            throw new IllegalStateException("接受未知協定");
        } catch(java.security.NoSuchAlgorithmException expected) {}
        tls.init(null,null,null);
        javax.net.ssl.SSLSocketFactory tlsFactory=tls.getSocketFactory();
        check(javax.net.ssl.SSLServerSocketFactory.getDefault() instanceof javax.net.ssl.SSLServerSocketFactory &&
              tls.getServerSocketFactory().getSupportedCipherSuites().length>0,"TLS 伺服器工廠");
        try {
            tls.getServerSocketFactory().createServerSocket(0);
            throw new IllegalStateException("不可監聽連接埠");
        } catch(java.net.SocketException expected) {}
        java.net.Socket unbound=tlsFactory.createSocket();
        check(!unbound.isBound() && !unbound.isConnected() && !unbound.isClosed(),"尚未連線的 TLS 通訊端");
        unbound.close();
        check(unbound.isClosed(),"關閉未連線的 TLS 通訊端");
        String[] suites=tlsFactory.getDefaultCipherSuites();
        check(suites.length>0 && suites[0].startsWith("TLS_ECDHE_"),"TLS 1.2 可用組合");
        javax.net.ssl.HttpsURLConnection.setDefaultSSLSocketFactory(tlsFactory);
        check(javax.net.ssl.HttpsURLConnection.getDefaultSSLSocketFactory()==tlsFactory &&
                javax.net.ssl.SSLContext.getDefault().getSocketFactory().getSupportedCipherSuites().length>suites.length,
                "HTTPS 工作階段預設值");
        StrictMode.ThreadPolicy oldPolicy=StrictMode.getThreadPolicy();
        final int[] violations={0,0};
        java.util.concurrent.Executor inlineExecutor=new java.util.concurrent.Executor(){
            public void execute(Runnable command){violations[0]++;command.run();}
        };
        StrictMode.OnThreadViolationListener reporter=new StrictMode.OnThreadViolationListener(){
            public void onThreadViolation(android.os.strictmode.Violation violation){
                check(violation instanceof android.os.strictmode.CustomViolation &&
                      "fixture".equals(violation.getMessage()) && StrictMode.getThreadPolicy()==StrictMode.ThreadPolicy.LAX,
                      "自訂診斷回呼內容與政策");
                violations[1]++;
                StrictMode.noteSlowCall("recursive");
            }
        };
        StrictMode.ThreadPolicy reporting=new StrictMode.ThreadPolicy.Builder().detectCustomSlowCalls()
                .penaltyListener(inlineExecutor,reporter).build();
        StrictMode.setThreadPolicy(reporting);
        StrictMode.noteSlowCall("fixture");
        check(violations[0]==1 && violations[1]==1 && StrictMode.getThreadPolicy()==reporting,"恢復診斷政策");
        StrictMode.setThreadPolicy(new StrictMode.ThreadPolicy.Builder(reporting).permitCustomSlowCalls().build());
        StrictMode.noteSlowCall("permitted");
        check(violations[1]==1,"允許慢速操作時不觸發診斷");
        StrictMode.setThreadPolicy(oldPolicy);
        StrictMode.ThreadPolicy guarded=new StrictMode.ThreadPolicy.Builder().detectAll().penaltyLog().build();
        StrictMode.setThreadPolicy(guarded);
        check(StrictMode.allowThreadDiskWrites()==guarded && StrictMode.getThreadPolicy()!=guarded,
                "暫時允許讀寫後可還原政策");
        StrictMode.setThreadPolicy(guarded);
        final int[] visits={0};
        final Runnable job=new Runnable() {
            public void run() {
                check(StrictMode.getThreadPolicy()==StrictMode.ThreadPolicy.LAX,"工作執行緒有獨立的診斷政策");
                visits[0]++;
            }
        };
        java.util.concurrent.FutureTask<String> asyncJob=new java.util.concurrent.FutureTask<>(Executors.callable(job,"ok"));
        try {
            asyncJob.get(0,TimeUnit.SECONDS);
            throw new IllegalStateException("未完成的工作已有結果");
        } catch(java.util.concurrent.TimeoutException expected) {}
        new Thread(asyncJob).start();
        check(!asyncJob.isDone() && "ok".equals(asyncJob.get(2,TimeUnit.SECONDS)) && asyncJob.isDone()
                && !asyncJob.cancel(false) && StrictMode.getThreadPolicy()==guarded,"工作排程及等待");
        StrictMode.setThreadPolicy(oldPolicy);
        asyncJob.run();
        java.util.concurrent.FutureTask<String> cancelledJob=new java.util.concurrent.FutureTask<>(job,"cancel");
        check(cancelledJob.cancel(false) && cancelledJob.isCancelled() && !cancelledJob.cancel(true),"取消一次");
        cancelledJob.run();
        check(visits[0]==1,"工作重複執行");
        try {
            cancelledJob.get();
            throw new IllegalStateException("取消未生效");
        } catch(java.util.concurrent.CancellationException expected) {}
        java.util.concurrent.FutureTask<String> failed=new java.util.concurrent.FutureTask<>(new Runnable(){
            public void run(){throw new IllegalArgumentException("test");}
        },"");
        failed.run();
        try {
            failed.get();
            throw new IllegalStateException("未傳遞工作錯誤");
        } catch(java.util.concurrent.ExecutionException expected) {
            check(expected.getCause() instanceof IllegalArgumentException,"工作例外原因");
        }
        check(new java.math.BigInteger(67,new java.util.Random(113)).toString(16).equals("32b45b9d53e809f12") &&
                new java.math.BigInteger(13,new java.util.Random(113)).intValue()==0xb2b &&
                new java.math.BigInteger(0,new java.util.Random(113)).signum()==0,"亂數位元數與大端序");
        try {
            new java.math.BigInteger(-1,new java.util.Random(113));
            check(false,"不可使用負位元數");
        } catch(IllegalArgumentException expected) { }
        java.math.BigInteger huge=new java.math.BigInteger("10000000000000001",16);
        check(huge.bitLength()==65 && huge.longValue()==1L &&
                new java.math.BigInteger(huge.toByteArray()).equals(huge) &&
                java.math.BigInteger.valueOf(-128).bitLength()==7 &&
                java.math.BigInteger.valueOf(-129).longValue()==-129L,"大整數的符號與截斷");
        check(String.format(java.util.Locale.US,"%020X %06x %o %d", huge,
            java.math.BigInteger.valueOf(-10), java.math.BigInteger.valueOf(8), huge)
            .equals("00010000000000000001 -0000a 10 18446744073709551617"),"大整數格式與符號補零");
        java.math.BigInteger[] qr=huge.negate().divideAndRemainder(java.math.BigInteger.TEN);
        check(qr[0].multiply(java.math.BigInteger.TEN).add(qr[1]).equals(huge.negate()) &&
                qr[1].intValue()==-7 && huge.toString().equals("18446744073709551617"),"大整數帶符號商和餘數");
        try {
            huge.divide(java.math.BigInteger.ZERO);
            throw new IllegalStateException("未拒絕零除數");
        } catch(ArithmeticException expected) {}
        final java.util.logging.LogRecord[] published={null};
        check(java.util.Locale.TAIWAN==java.util.Locale.TRADITIONAL_CHINESE &&
                java.util.Locale.CHINA==java.util.Locale.PRC &&
                "KR".equals(java.util.Locale.KOREA.getCountry()) &&
                "fr".equals(java.util.Locale.CANADA_FRENCH.getLanguage()),"語言與地區常數");
        java.util.concurrent.atomic.AtomicMarkableReference<Object> markable=
            new java.util.concurrent.atomic.AtomicMarkableReference<>(new Object(),false);
        boolean[] marked=new boolean[1];
        Object firstValue=markable.get(marked);
        check(!marked[0] && !markable.compareAndSet(firstValue,null,true,false)
                && markable.attemptMark(firstValue,true) && markable.get(marked)==firstValue
                && marked[0] && markable.compareAndSet(firstValue,null,true,false)
                && markable.getReference()==null && !markable.isMarked(),"原子標記更新");
        java.util.concurrent.atomic.AtomicStampedReference<Object> stamped=
            new java.util.concurrent.atomic.AtomicStampedReference<>(firstValue,-5);
        int[] stamp=new int[1];
        check(!stamped.compareAndSet(firstValue,null,-4,0) && stamped.get(stamp)==firstValue
                && stamp[0]==-5 && stamped.attemptStamp(firstValue,17) && stamped.getStamp()==17
                && stamped.weakCompareAndSet(firstValue,null,17,18) && stamped.getReference()==null,
                "原子版本更新");
        try { markable.get(new boolean[0]); throw new AssertionError("缺少標記陣列"); }
        catch(ArrayIndexOutOfBoundsException expected) {}
        java.util.Map<String,String> mapSource=new java.util.HashMap<>();
        mapSource.put("key","value");
        java.util.Map.Entry<String,String> live=mapSource.entrySet().iterator().next();
        java.util.Map.Entry<String,String> saved=new java.util.AbstractMap.SimpleImmutableEntry<>(live);
        check(live.equals(saved) && saved.equals(live) && saved.hashCode()==("key".hashCode()^"value".hashCode())
                && "key=value".equals(saved.toString()),"對照表項目相等與雜湊");
        mapSource.put("key",null);
        check(!live.equals(saved) && live.hashCode()=="key".hashCode() &&
                "key=null".equals(live.toString()),"即時對照表項目變更及空值");
        check(android.hardware.SensorManager.getAltitude(1000f,1000f)==0f
                && android.hardware.SensorManager.getAltitude(1013.25f,900f)>980f
                && android.hardware.SensorManager.getAltitude(1013.25f,900f)<1000f
                && android.hardware.SensorManager.getAltitude(1000f,1050f)<0f,
                "依傳入氣壓計算海拔");
        check(java.util.regex.Pattern.matches("[\\<\\>\\!\\-]+","<>!-") &&
                java.util.regex.Pattern.matches("\\<([a-z]+)\\>","<ok>") &&
                java.util.regex.Pattern.matches("\\\\p\\{InGreek\\}","\\p{InGreek}") &&
                java.util.regex.Pattern.compile("\\#\\ ",java.util.regex.Pattern.COMMENTS).matcher("# ").matches() &&
                java.util.regex.Pattern.matches("\\p{InGreek}+","β"),"正規表示式跳脫標點與區塊");
        check(android.system.Os.gettid()==android.os.Process.myTid(),"執行緒識別碼一致");
        Object[] nestedA={new int[]{1,2},new Object[]{"a",null}};
        Object[] nestedB={new int[]{1,2},new Object[]{"a",null}};
        check(java.util.Arrays.deepHashCode(nestedA)==31*(31+994)+(31*(31+97))
                && java.util.Arrays.deepEquals(nestedA,nestedB)
                && java.util.Objects.deepEquals(nestedA,nestedB)
                && !java.util.Arrays.deepEquals(nestedA,new Object[]{new short[]{1,2},nestedB[1]})
                && java.util.Arrays.deepHashCode(null)==0,"多維陣列比較與雜湊");
        checkGlMatrix();
        checkNumericProperties();
        android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction click=
                android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_CLICK;
        android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction namedClick=
                new android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction(16,"選擇");
        check(click.getId()==16 && click.equals(namedClick) && namedClick.hashCode()==16 &&
                "選擇".contentEquals(namedClick.getLabel()) &&
                android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_TO_POSITION.getId()
                ==android.R.id.accessibilityActionScrollToPosition,"無障礙操作編號與自訂標籤");
        java.util.logging.Level custom=new java.util.logging.Level("TEST",900){};
        check(custom.equals(java.util.logging.Level.WARNING) && java.util.logging.Level.WARNING.equals(custom)
                && custom.intValue()==900 && custom.getName().equals("TEST"),"自訂日誌層級");
        java.util.logging.Logger parent=java.util.logging.Logger.getLogger("example");
        java.util.logging.Logger child=java.util.logging.Logger.getLogger("example.test");
        java.util.logging.Handler handler=new java.util.logging.Handler(){
            public void publish(java.util.logging.LogRecord record) { if(isLoggable(record)) published[0]=record; }
            public void flush(){}
            public void close(){}
        };
        parent.setLevel(java.util.logging.Level.WARNING);
        parent.addHandler(handler);
        check(handler.equals(handler) && handler.hashCode()==System.identityHashCode(handler),"日誌處理器識別");
        child.info("skip");
        check(published[0]==null && !child.isLoggable(java.util.logging.Level.INFO),"記錄器繼承層級");
        Throwable problem=new IllegalStateException("log");
        child.logp(java.util.logging.Level.WARNING,"Source","method","notice",problem);
        check(published[0].getThrown()==problem && published[0].getLevel()==java.util.logging.Level.WARNING
                && published[0].getLoggerName().equals("example.test") && published[0].getMessage().equals("notice")
                && published[0].getSourceMethodName().equals("method"),"日誌處理器派送");
        parent.removeHandler(handler);
        child.severe("after");
        check(published[0].getMessage().equals("notice"),"移除日誌處理器");
        String empty=new String();
        String original="複製";
        String copy=new String(original);
        check(empty.length()==0 && empty!="" && copy!=original && copy.equals(original)
                && new String(new byte[]{0,1,2},1,1,1).charAt(0)==257,"字串建構與識別");
        check(android.util.Log.isLoggable("app",android.util.Log.INFO) &&
                !android.util.Log.isLoggable(null,android.util.Log.DEBUG),"Android 日誌門檻");
        final Object monitor=new Object();
        final java.util.concurrent.locks.ReentrantLock gate=new java.util.concurrent.locks.ReentrantLock();
        final CountDownLatch notified=new CountDownLatch(1);
        final int[] ownership={0};
        synchronized(monitor) {
            gate.lock();
            gate.lock();
            new Thread(new Runnable(){
                public void run(){
                    if (!Thread.holdsLock(monitor) && !gate.isHeldByCurrentThread() &&
                            gate.getHoldCount()==0 && gate.isLocked() && !gate.tryLock()) ownership[0]++;
                    try {monitor.notifyAll();} catch(IllegalMonitorStateException expected) {ownership[0]++;}
                    try {gate.unlock();} catch(IllegalMonitorStateException expected) {ownership[0]++;}
                    notified.countDown();
                }
            }).start();
            notified.await();
            check(ownership[0]==3 && Thread.holdsLock(monitor) && gate.getHoldCount()==2,
                    "等待期間物件鎖和可重入鎖仍歸主執行緒");
            gate.unlock();
            gate.unlock();
        }
        check(!Thread.holdsLock(monitor) && !gate.isLocked(),"已釋放物件鎖與可重入鎖");
        final java.lang.ref.ReferenceQueue<Object> blockingRefs=new java.lang.ref.ReferenceQueue<>();
        final java.lang.ref.WeakReference<Object> token=new java.lang.ref.WeakReference<>(u,blockingRefs);
        final CountDownLatch taken=new CountDownLatch(1);
        Thread consumer=new Thread(new Runnable(){
            public void run(){
                try {
                    check(blockingRefs.remove()==token,"參照喚醒值");
                    taken.countDown();
                } catch(InterruptedException e) {throw new IllegalStateException(e);}
            }
        }) {public void run(){super.run();}};
        consumer.start();
        new Thread(new Runnable(){public void run(){token.enqueue();}}).start();
        check(taken.await(2,TimeUnit.SECONDS) && blockingRefs.remove(1)==null &&
                !token.isEnqueued(),"參照等待、逾時及經由 Thread.run 恢復");
        char[] chars="a𠀀b".toCharArray();
        check(chars.length==4 && chars[1]==0xd840 && chars[2]==0xdc00,"非基本平面字元");
        "a𠀀b".getChars(2,3,chars,1);
        check(chars[1]==0xdc00 && chars[3]=='b',"複製單一代理碼元");
        try {
            "abcd".getChars(1,4,chars,2);
            throw new IllegalStateException("字元複製未拒絕越界");
        } catch(IndexOutOfBoundsException expected) {check(chars[2]==0xdc00,"越界前不得部分寫入");}
        check(String.copyValueOf(new char[]{'a','b'}).equals("ab"),"複製字元陣列");
        android.net.Uri address=android.net.Uri.parse("HTTPS://user%40domain@[::1]:8443/a%2Fb/?v=a+b&off=false#%E5%AD%97");
        check(address.getHost().equals("[::1]") && address.getUserInfo().equals("user@domain") &&
                address.getPort()==8443 && address.getLastPathSegment().equals("a/b") &&
                address.getEncodedPath().equals("/a%2Fb/") && address.getQueryParameter("v").equals("a b") &&
                !address.getBooleanQueryParameter("off",true) && address.getFragment().equals("字") &&
                address.normalizeScheme().getScheme().equals("https"),"URI 編碼與 IPv6");
        android.net.Uri multiple = android.net.Uri.parse("demo://host//a%2Fb/c/?x=a+b&x=2&flag");
        check(multiple.getPathSegments().size()==2 && "a/b".equals(multiple.getPathSegments().get(0))
                && multiple.getQueryParameterNames().size()==2 && multiple.getQueryParameterNames().contains("flag")
                && "a+b".equals(multiple.getQueryParameters("x").get(0))
                && "2".equals(multiple.getQueryParameters("x").get(1)), "路徑片段與多值查詢");
        try {
            multiple.getPathSegments().clear();
            throw new IllegalStateException("可改動路徑片段");
        } catch (UnsupportedOperationException expected) {}
        android.net.Uri opaque=android.net.Uri.parse("mailto:name@example.org");
        check(opaque.isOpaque() && opaque.getHost()==null && opaque.getPath()==null &&
                android.net.Uri.parse("local").getHost()==null &&
                android.net.Uri.decode(android.net.Uri.encode("測試+/")).equals("測試+/"),"沒有主機的 URI");
        Ownership ownershipState=new Ownership();
        check(ownershipState.owner()==null,"初始沒有獨佔持有者");
        ownershipState.update(Thread.currentThread());
        check(ownershipState.owner()==Thread.currentThread(),"獨佔持有者");
        ownershipState.update(null);
        check(ownershipState.owner()==null,"解除持有者");
        final Object sharedMonitor=new Object();
        final CountDownLatch completed=new CountDownLatch(2);
        final int[] sequence={0};
        final Thread locker=new Thread(new Runnable(){
            public void run(){
                synchronized(sharedMonitor) {
                    synchronized(sharedMonitor) {
                        sequence[0]=1;
                        java.util.concurrent.locks.LockSupport.park();
                        check(Thread.holdsLock(sharedMonitor) && sequence[0]==2,"喚醒後保持物件鎖");
                        sequence[0]=3;
                    }
                    check(Thread.holdsLock(sharedMonitor),"重入次數保留");
                }
                completed.countDown();
            }
        });
        locker.start();
        new Thread(new Runnable(){
            public void run(){
                check(sequence[0]==1 && !Thread.holdsLock(sharedMonitor),"工作無法取得別人的鎖");
                sequence[0]=2;
                java.util.concurrent.locks.LockSupport.unpark(locker);
                synchronized(sharedMonitor) {
                    check(sequence[0]==3 && Thread.holdsLock(sharedMonitor),"前一工作解鎖後取得鎖");
                    sequence[0]=4;
                }
                completed.countDown();
            }
        }).start();
        check(completed.await(2,TimeUnit.SECONDS) && sequence[0]==4,"物件鎖等待恢復");
        android.net.Uri.Builder urlBuilder=new android.net.Uri.Builder().scheme("https").authority("example.org")
                .appendPath("one/two").appendEncodedPath("x%2Fy").appendQueryParameter("v","a+b c").fragment("a#b");
        android.net.Uri savedUri=urlBuilder.build();
        check(android.net.Uri.withAppendedPath(savedUri,"k%2Fl").toString()
                .equals("https://example.org/one%2Ftwo/x%2Fy/k%2Fl?v=a%2Bb%20c#a%23b"),"在查詢與片段前附加已編碼路徑");
        check(savedUri.toString().equals("https://example.org/one%2Ftwo/x%2Fy?v=a%2Bb%20c#a%23b") &&
                savedUri.buildUpon().clearQuery().build().getQuery()==null &&
                savedUri.getQueryParameter("v").equals("a+b c"),"URI 組合及保留原值");
        final CountDownLatch loopDone = new CountDownLatch(1);
        final int[] dispatchCode = {0};
        Thread looperWorker = new Thread(new Runnable() {
            public void run() {
                check(Looper.myLooper() == null, "背景執行緒預設沒有 Looper");
                Looper.prepare();
                final Looper workerLoop = Looper.myLooper();
                check(workerLoop.getThread() == Thread.currentThread()
                        && workerLoop != Looper.getMainLooper() && workerLoop.isCurrentThread()
                        && workerLoop.getQueue() == Looper.myQueue(), "背景訊息佇列");
                Handler workerHandler = new Handler(workerLoop, new Handler.Callback() {
                    public boolean handleMessage(Message message) {
                        check(Looper.myLooper() == workerLoop, "背景訊息派送");
                        check(message.arg1 == 11 && message.arg2 == -9 && "object".equals(message.obj)
                                && "payload".equals(message.getData().getString("item")), "訊息內容保留");
                        dispatchCode[0] = message.what;
                        workerLoop.quitSafely();
                        return true;
                    }
                });
                Runnable unexpected = new Runnable() {
                    public void run() { throw new AssertionError("執行已取消的訊息"); }
                };
                workerHandler.post(unexpected);
                workerHandler.removeCallbacks(unexpected);
                Message prepared = workerHandler.obtainMessage(23, 11, -9, "object");
                prepared.getData().putString("item", "payload");
                check(prepared.getTarget() == workerHandler && workerHandler.sendMessageDelayed(prepared, 1),
                        "延遲訊息目標");
                try {
                    prepared.sendToTarget();
                    throw new IllegalStateException("重複送出相同訊息");
                } catch (IllegalStateException expected) {
                    check(expected.getMessage().contains("Message"), "重複訊息拒絕");
                }
                check(workerHandler.hasMessages(23), "查詢延遲訊息");
                Looper.loop();
                check(!workerHandler.post(unexpected) && dispatchCode[0] == 23, "結束訊息迴圈");
                loopDone.countDown();
            }
        });
        looperWorker.start();
        check(loopDone.await(2, TimeUnit.SECONDS) && Looper.myLooper() == Looper.getMainLooper(),
                "背景訊息完成後回到主執行緒");
        check(Thread.class.asSubclass(Runnable.class) == Thread.class, "子類別驗證");
        try {
            Object.class.asSubclass(Thread.class);
            throw new AssertionError("錯誤的子類別");
        } catch (ClassCastException expected) {}
        try {
            Thread.class.cast("other");
            throw new AssertionError("錯誤的轉型");
        } catch (ClassCastException expected) {}
        check("java.lang.NoSuchMethodException: example".equals(
                new NoSuchMethodException("example").toString()), "例外字串");
        final int[] handlerState = {0};
        final android.os.HandlerThread queueThread = new android.os.HandlerThread("queue", 7) {
            protected void onLooperPrepared() {
                super.onLooperPrepared();
                check(getLooper() == Looper.myLooper() && getThreadId() == Process.myTid()
                        && Process.getThreadPriority(getThreadId()) == 7, "專屬佇列執行緒");
                handlerState[0] = 1;
            }
        };
        check(queueThread.getLooper() == null && !queueThread.quit(), "未啟動專屬佇列");
        queueThread.start();
        final Handler mailbox = new Handler(queueThread.getLooper());
        check(mailbox.post(new Runnable() {
            public void run() {
                check(Thread.currentThread() == queueThread && handlerState[0] == 1, "佇列啟動順序");
                handlerState[0]++;
                check(queueThread.quitSafely(), "停止專屬佇列");
            }
        }), "專屬佇列訊息");
        queueThread.join(2000);
        check(!queueThread.isAlive() && queueThread.getLooper() == null && handlerState[0] == 2,
                "等候專屬佇列結束");
        final java.util.concurrent.Semaphore permits = new java.util.concurrent.Semaphore(-1, true);
        final int[] order = {0};
        Thread first = new Thread(new Runnable() {
            public void run() {
                try {
                    permits.acquire(2);
                    check(order[0]++ == 0, "先取得兩個許可");
                    permits.release();
                } catch (InterruptedException e) { throw new IllegalStateException(e); }
            }
        });
        Thread second = new Thread(new Runnable() {
            public void run() {
                try {
                    permits.acquire();
                    check(order[0]++ == 1, "公平許可順序");
                } catch (InterruptedException e) { throw new IllegalStateException(e); }
            }
        });
        first.start();
        second.start();
        new Thread(new Runnable() {
            public void run() { check(permits.getQueueLength() == 2, "許可等待數"); permits.release(3); }
        }).start();
        second.join(2000);
        check(order[0] == 2 && !permits.tryAcquire() && !permits.tryAcquire(1, TimeUnit.MILLISECONDS), "許可逾時");
        permits.release(4);
        check(permits.tryAcquire(1) && permits.drainPermits() == 3 && permits.availablePermits() == 0, "取走許可");
        String[] seedList={"start",null};
        java.util.concurrent.CopyOnWriteArrayList<String> fromArray=new java.util.concurrent.CopyOnWriteArrayList<>(seedList);
        seedList[0]="changed";
        check(fromArray.size()==2 && "start".equals(fromArray.get(0)) && fromArray.get(1)==null,"清單不共用輸入陣列");
        java.util.concurrent.CopyOnWriteArrayList<String> unique = new java.util.concurrent.CopyOnWriteArrayList<>();
        check(unique.addIfAbsent("entry") && !unique.addIfAbsent(new String("entry")), "重複元素");
        java.util.Iterator<String> listSnapshot = unique.iterator();
        check(unique.addIfAbsent(null) && !unique.addIfAbsent(null) && unique.size() == 2
                && "entry".equals(listSnapshot.next()) && !listSnapshot.hasNext(), "清單快照");
        Runtime runtime = Runtime.getRuntime();
        long free = runtime.freeMemory();
        check(runtime.totalMemory() == runtime.maxMemory() && free > 0 && free < runtime.totalMemory(),
                "工作階段記憶體配額");
        final int[] evictions = {0};
        android.util.LruCache<String,String> recent = new android.util.LruCache<String,String>(4) {
            protected int sizeOf(String key, String value) { return value.length(); }
            protected String create(String key) { return key.equals("c") ? "cc" : null; }
            protected void entryRemoved(boolean evicted, String key, String old, String replacement) {
                if (evicted) evictions[0]++;
            }
        };
        recent.put("a", "aa");
        recent.put("b", "bb");
        check(recent.get("a").equals("aa") && recent.get("c").equals("cc") &&
                recent.get("b") == null && recent.size() == 4 && recent.evictionCount() == 1,
                "快取依最近讀取順序淘汰");
        java.util.Map<String,String> prevCache = recent.snapshot();
        recent.resize(2);
        check(evictions[0] == 2 && recent.size() == 2 && prevCache.size() == 2 &&
                recent.remove("c").equals("cc") && recent.size() == 0, "快取調整與快照");
        byte[] raw64 = {0, (byte)0xfb, (byte)0xff};
        check("-_8".equals(android.util.Base64.encodeToString(raw64, 1, 2, 11))
                && "APv/\r\n".equals(android.util.Base64.encodeToString(raw64, 4))
                && java.util.Arrays.equals(raw64, android.util.Base64.decode("APv/\n", 0))
                && android.util.Base64.encode(new byte[58], 0).length == 82, "Base64 旗標及換行");
        try {
            android.util.Base64.decode("AQ=", 0);
            throw new IllegalStateException("錯誤的 Base64 填補");
        } catch (IllegalArgumentException expected) {}
        java.util.AbstractList<String> derivedList = new java.util.AbstractList<String>() {
            public int size() {return 2;}
            public String get(int i) {return i == 0 ? "left" : "right";}
        };
        try {derivedList.add("不可寫入");throw new AssertionError("缺少插入實作");}
        catch(UnsupportedOperationException expected){}
        check("[left, right]".equals(derivedList.toString()),"自訂清單字串使用迭代器");
        String[] listBuffer = {"", "", "previous"};
        check(derivedList.toArray(listBuffer) == listBuffer && listBuffer[2] == null
                && "right".equals(derivedList.toArray()[1]), "自訂清單轉換陣列");
        java.io.CharArrayWriter charsOut = new java.io.CharArrayWriter();
        charsOut.write(0xd83d);
        charsOut.write(0xde00);
        charsOut.write("012".toCharArray(), 1, 1);
        char[] storedChars = charsOut.toCharArray();
        check("😀1".equals(charsOut.toString()) && charsOut.size()==3, "逐字寫入代理碼元");
        charsOut.reset();
        check(charsOut.size()==0 && "😀1".equals(new String(storedChars)), "字元快照重設");
        check(System.getSecurityManager()==null, "Android 沒有 Java 安全管理員");
        int[] seedInts = {1, 3};
        java.util.concurrent.atomic.AtomicIntegerArray ints = new java.util.concurrent.atomic.AtomicIntegerArray(seedInts);
        seedInts[0] = 9;
        check(ints.getAndAdd(0,3)==1 && ints.get(0)==4 && ints.length()==2, "原子整數陣列快照");
        java.util.concurrent.atomic.AtomicLongArray longs = new java.util.concurrent.atomic.AtomicLongArray(2);
        longs.lazySet(1,0x100000005L);
        check(!longs.compareAndSet(1, 5L, 8L) && longs.compareAndSet(1,0x100000005L,0x200000000L)
                && longs.decrementAndGet(1)==0x1ffffffffL && longs.get(0)==0, "原子長整數陣列");
        check("中".equals(Character.toString('中')) &&
            Character.toString((char)0xd800).charAt(0)==0xd800,"單一 UTF-16 碼元");
        char[] surrogateChars = Character.toChars(0x1f600);
        check(Character.toCodePoint(surrogateChars[0],surrogateChars[1]) == 0x1f600 &&
              Character.isSurrogatePair(surrogateChars[0],surrogateChars[1]) &&
              Character.getType(surrogateChars[1]) == Character.SURROGATE &&
              Character.forDigit(15,16)=='f' && Character.forDigit(15,10)==0 &&
              Character.digit('３',10)==3 && Character.isLetter('字') &&
              Character.toUpperCase('z')=='Z' && Character.toLowerCase('Ω')=='ω',"字元與代理碼元");
        check(java.math.RoundingMode.values()[6]==java.math.RoundingMode.HALF_EVEN &&
                java.math.RoundingMode.valueOf(0)==java.math.RoundingMode.UP &&
                TimeUnit.values()[3]==TimeUnit.SECONDS && TimeUnit.NANOSECONDS.ordinal()==0 &&
                TimeUnit.MILLISECONDS.convert(1,TimeUnit.DAYS)==86400000L &&
                TimeUnit.MINUTES.toSeconds(-3)==-180L,"列舉序號和時間單位");
        java.io.ByteArrayOutputStream bytesOut = new java.io.ByteArrayOutputStream(0);
        java.io.FilterOutputStream inc = new java.io.FilterOutputStream(bytesOut) {
            @Override public void write(int value) throws java.io.IOException { out.write(value + 1); }
        };
        java.io.BufferedOutputStream small = new java.io.BufferedOutputStream(inc,3);
        small.write(64);
        small.write(new byte[]{1,65,66},1,2);
        check(bytesOut.size()==0,"緩衝區尚未送出");
        small.write(new byte[]{67,68,69});
        small.write(70);
        small.close();
        small.close();
        check("ABCDEFG".equals(bytesOut.toString("UTF-8")),"委派與關閉串流");
        java.io.FilterInputStream wrap = new java.io.FilterInputStream(new java.io.ByteArrayInputStream(bytesOut.toByteArray())) {};
        byte[] twoBytes = new byte[2];
        wrap.mark(7);
        check(wrap.read(twoBytes)==2 && twoBytes[1]=='B' && wrap.available()==5,"讀取包裝串流");
        wrap.reset();
        check(wrap.read()=='A',"復位包裝串流");
        wrap.close();
        java.io.InputStream singleByte = new java.io.InputStream() {
            int cursor;
            @Override public int read() {return cursor < 4100 ? cursor++ & 255 : -1;}
        };
        check(singleByte.skip(-7)==0 && singleByte.skip(4097)==4097 && singleByte.read(twoBytes)==2
            && twoBytes[0]==1 && twoBytes[1]==2 && singleByte.skip(Long.MAX_VALUE)==1
            && singleByte.read(twoBytes)==-1, "單位元組串流跨緩衝區略過與讀取尾端");
        singleByte.close();
        bytesOut.reset();
        check(bytesOut.size()==0,"清除串流");
        java.util.Random shuffleRandom=new java.util.Random(113);
        java.util.List<Integer> orderList=java.util.Arrays.asList(1,2,3,4,5,6);
        java.util.Collections.shuffle(orderList,shuffleRandom);
        check(orderList.get(1)==3 && orderList.get(3)==5 && orderList.get(5)==6 &&
              shuffleRandom.nextLong()==3892642710993326131L && shuffleRandom.nextInt(19)==9 &&
              shuffleRandom.nextDouble()==0.5846057541242177,"指定種子洗牌與亂數序列");
        java.util.Collections.rotate(orderList,-2);
        java.util.Collections.swap(orderList,1,2);
        check(orderList.get(0)==2 && orderList.get(1)==4 && orderList.get(2)==5 &&
              orderList.get(3)==6 && orderList.get(4)==1 && orderList.get(5)==3,"清單輪替與互換");
        final StringBuilder animatorEvents=new StringBuilder();
        android.animation.ValueAnimator fade = android.animation.ValueAnimator.ofFloat(0f,2f,8f);
        fade.setInterpolator(new android.view.animation.LinearInterpolator());
        fade.addListener(new android.animation.AnimatorListenerAdapter() {
            @Override public void onAnimationStart(android.animation.Animator a) { animatorEvents.append("S"); }
            @Override public void onAnimationCancel(android.animation.Animator a) { animatorEvents.append("C"); }
            @Override public void onAnimationEnd(android.animation.Animator a) { animatorEvents.append("E"); }
        });
        final float[] animated={-1};
        fade.addUpdateListener(a->animated[0]=(Float)a.getAnimatedValue());
        fade.setDuration(100);
        fade.setCurrentPlayTime(75);
        check(animated[0]==5f && fade.getAnimatedFraction()==0.75f && fade.getDuration()==100,"分段動畫數值");
        fade.start();
        check(fade.isRunning() && animated[0]==0f, "啟動動畫");
        fade.cancel();
        fade.start();
        fade.end();
        check("SCESE".equals(animatorEvents.toString()) && !fade.isStarted() &&
                animated[0]==8f, "取消、重啟與動畫終點");
        android.animation.ValueAnimator pingPong=android.animation.ValueAnimator.ofInt(10,30);
        pingPong.setRepeatMode(android.animation.ValueAnimator.REVERSE);
        pingPong.setRepeatCount(1);
        pingPong.setInterpolator(null);
        pingPong.setCurrentFraction(1.75f);
        check((Integer)pingPong.getAnimatedValue()==15 && pingPong.getTotalDuration()==600, "動畫反向定位");
        byte[] inputIp={127,0,0,1};
        java.net.InetAddress loop=java.net.InetAddress.getByAddress(inputIp);
        inputIp[3]=2;
        loop.getAddress()[0]=0;
        check(loop instanceof java.net.Inet4Address && loop.isLoopbackAddress() &&
                loop.getHostAddress().equals("127.0.0.1") &&
                loop.equals(java.net.InetAddress.getByName("127.0.0.1")),"位址值與陣列隔離");
        java.net.DatagramPacket packet = new java.net.DatagramPacket(inputIp,1,3,loop,9999);
        check(packet.getData()==inputIp && packet.getLength()==3 && packet.getOffset()==1 &&
                packet.getSocketAddress().equals(new java.net.InetSocketAddress(loop,9999)),"封包端點及資料範圍");
        try {
            packet.setLength(4);
            check(false,"超過資料區段");
        } catch(IllegalArgumentException expected) { }
        check(packet.getLength()==3 && packet.getPort()==9999,"長度錯誤不改動封包");
        java.net.InetAddress multicastIp=java.net.InetAddress.getByName("ff02::1");
        check(multicastIp instanceof java.net.Inet6Address && multicastIp.isMulticastAddress() &&
              multicastIp.getAddress().length==16, "IPv6 群播");
        java.net.InetSocketAddress unresolved=java.net.InetSocketAddress.createUnresolved("test.invalid",443);
        check(unresolved.isUnresolved() && unresolved.getAddress()==null &&
              unresolved.getHostString().equals("test.invalid") && unresolved.getPort()==443, "未解析端點");
        try {
            java.net.InetAddress.getByAddress(new byte[]{1,2,3});
            check(false, "無效位址長度");
        } catch(java.net.UnknownHostException expected) { }
        String phrase="a😀甲";
        String high=(String)phrase.subSequence(1,2);
        check(phrase.subSequence(1,4).equals("😀甲") && high.charAt(0)==0xd83d &&
            high.toCharArray()[0]==0xd83d && high.hashCode()==0xd83d &&
            !high.equals(phrase.substring(2,3)) && new StringBuilder(phrase).subSequence(3,4).equals("甲"),
            "依 UTF-16 碼元切割子字串");
        try {
            phrase.subSequence(2,1);
            check(false,"切片位置越界");
        } catch(StringIndexOutOfBoundsException expected) { }
        Matcher stepMatch=Pattern.compile("([0-9]+)").matcher("中🙂11b3尾");
        StringBuffer updated=new StringBuffer();
        check(stepMatch.find(3) && stepMatch.start()==3,"正規表示式的 UTF-16 搜尋起點");
        do {stepMatch.appendReplacement(updated,"[$1]");} while(stepMatch.find());
        check(stepMatch.appendTail(updated)==updated && updated.toString().equals("中🙂[11]b[3]尾"),
            "逐次附加匹配群組與結尾");
        check(stepMatch.reset().appendTail(new StringBuffer()).toString().equals("中🙂11b3尾"),
            "重設附加起點");
        Matcher editMatch=Pattern.compile("([0-9]+)").matcher("a11b3");
        check(editMatch.groupCount()==1 && "a<11>b3".equals(editMatch.replaceFirst("<$1>")) &&
            editMatch.find() && "3".equals(editMatch.group()) &&
            "a$2b$2".equals(editMatch.reset().replaceAll(Matcher.quoteReplacement("$2"))) &&
            "abc_3_0".equals("abc.3:0".replaceAll("[^A-Za-z0-9]","_")) &&
            "34a56".equals("a3456".replaceFirst("(a)([0-9]{2})","$2$1")) &&
            "-a-b-".equals("ab".replaceAll("","-")),"正規表示式替換及群組位置");
        try {
            "name".replaceFirst("n","$2");
            check(false,"無效群組未報錯");
        } catch(IndexOutOfBoundsException expected) { }
        byte[] material={2,6,7,8};
        javax.crypto.spec.SecretKeySpec spec=new javax.crypto.spec.SecretKeySpec(material,1,2,"TEST");
        javax.crypto.spec.IvParameterSpec vector=new javax.crypto.spec.IvParameterSpec(material,1,2);
        javax.crypto.spec.GCMParameterSpec gcm=new javax.crypto.spec.GCMParameterSpec(128,material,1,2);
        material[1]=4;
        spec.getEncoded()[0]=5;
        gcm.getIV()[0]=5;
        check("RAW".equals(spec.getFormat()) && "TEST".equals(spec.getAlgorithm())
            && spec.getEncoded()[0]==6 && spec.equals(new javax.crypto.spec.SecretKeySpec(new byte[]{6,7},"test"))
            && vector.getIV()[0]==6 && gcm.getIV()[0]==6 && gcm.getTLen()==128,"規格物件須獨立複製位元組");
        try{
            new javax.crypto.spec.SecretKeySpec(new byte[0],"TEST");
            check(false,"不能接受空白金鑰");
        }catch(IllegalArgumentException expected){ }
        // 由 OpenJDK 17 針對固定的測試輸入產生，僅供兩端互通檢查。
        byte[][] expectedCipher={
            {88,-98,-14,-18,111,-75,-119,-95,-83,40,-128,95,108,-72,95,37},
            {-97,-97,-25,25,3,-57,9,104,56,84,-101,-7,-100,-53,-24,107},
            {-7,-57,-72,-66,88,-19,50,-28,-111,-14,4,44,80,-100,-80,-49}
        };
        javax.crypto.Cipher cipher=javax.crypto.Cipher.getInstance("AES/CBC/PKCS5Padding");
        javax.crypto.spec.IvParameterSpec iv=new javax.crypto.spec.IvParameterSpec(new byte[16]);
        for(int i=0;i<expectedCipher.length;i++){
            javax.crypto.spec.SecretKeySpec testKey=new javax.crypto.spec.SecretKeySpec(new byte[16+8*i],"AES");
            cipher.init(javax.crypto.Cipher.ENCRYPT_MODE,testKey,iv);
            check(Arrays.equals(expectedCipher[i],cipher.doFinal(new byte[]{8,1,3,5,7,9},1,4)),"JDK 加密互通");
            cipher.init(javax.crypto.Cipher.DECRYPT_MODE,testKey,iv);
            check(Arrays.equals(new byte[]{1,3,5,7},cipher.doFinal(expectedCipher[i])),"JDK 解密互通");
        }
        try{
            cipher.init(javax.crypto.Cipher.ENCRYPT_MODE,spec,iv);
            check(false,"不適用的金鑰必須拒絕");
        }catch(java.security.InvalidKeyException expected){ }
        java.util.concurrent.LinkedBlockingQueue<String> workQueue=new java.util.concurrent.LinkedBlockingQueue<>(1);
        java.util.concurrent.ExecutorService workPool=java.util.concurrent.Executors.newSingleThreadExecutor();
        Thread waitingThread=Thread.currentThread();
        workPool.execute(()->{
            check(Thread.currentThread()!=waitingThread,"不可在送出者執行工作");
            workQueue.offer("one");
        });
        check("one".equals(workQueue.poll(80,TimeUnit.MILLISECONDS)),"主執行緒計時等待佇列");
        check(workQueue.poll(0,TimeUnit.NANOSECONDS)==null && workQueue.offer("two",0,TimeUnit.SECONDS)
            && !workQueue.offer("three",0,TimeUnit.NANOSECONDS),"立即逾時與容量");
        workPool.execute(()->{
            try { workQueue.put("three"); }catch(InterruptedException queueInterrupted){throw new AssertionError();}
        });
        check("two".equals(workQueue.take()) && "three".equals(workQueue.take()),"保持先入先出");
        workPool.shutdown();
        java.util.concurrent.ExecutorService batchPool=java.util.concurrent.Executors.newFixedThreadPool(2);
        java.util.List<java.util.concurrent.Callable<String>> calls=Arrays.asList(()->"alpha",()->"beta");
        java.util.List<java.util.concurrent.Future<String>> results=batchPool.invokeAll(calls,1,TimeUnit.SECONDS);
        check(results.size()==2 && "alpha".equals(results.get(0).get()) &&
            "beta".equals(results.get(1).get()),"批次工作保持輸入順序");
        java.util.List<java.util.concurrent.Future<String>> cancelledCalls=batchPool.invokeAll(calls,0,TimeUnit.MILLISECONDS);
        check(cancelledCalls.get(0).isCancelled() && cancelledCalls.get(1).isCancelled(),"批次零逾時取消");
        batchPool.shutdown();
        java.util.Vector<String> vectorList=new java.util.Vector<>();
        vectorList.add("A");vectorList.addElement("B");
        java.util.Enumeration<String> vectorEnum=vectorList.elements();
        check("A".equals(vectorEnum.nextElement()) && "B".equals(vectorList.elementAt(1)) &&
            "B".equals(vectorEnum.nextElement()) && !vectorEnum.hasMoreElements(),"向量列舉順序");
        java.util.Stack<String> lastIn=new java.util.Stack<>();
        lastIn.push("a");lastIn.push("b");
        check(lastIn.search("a")==2 && lastIn.peek().equals(lastIn.pop()) && "a".equals(lastIn.pop()),
            "堆疊後進先出");
        try{lastIn.pop();check(false,"空堆疊須拋出例外");}catch(java.util.EmptyStackException expected){ }
        java.io.ByteArrayOutputStream encodedStream=new java.io.ByteArrayOutputStream();
        java.io.DataOutputStream binaryOut=new java.io.DataOutputStream(encodedStream);
        binaryOut.writeLong(0x1234567887654321L);
        binaryOut.writeShort(-9);
        binaryOut.writeFloat(-1.5f);
        binaryOut.writeUTF("A"+(char)0+"😀");
        binaryOut.flush();
        byte[] wire=encodedStream.toByteArray();
        check(binaryOut.size()==25 && wire[0]==0x12 && wire[7]==0x21 &&
            wire[14]==0 && wire[15]==9 && wire[17]==-64 && wire[18]==-128,"大端與 Modified UTF-8 編碼");
        java.io.DataInputStream binaryIn=new java.io.DataInputStream(new java.io.ByteArrayInputStream(wire));
        check(binaryIn.readLong()==0x1234567887654321L && binaryIn.readShort()==-9 &&
            binaryIn.readFloat()==-1.5f && binaryIn.readUTF().equals("A"+(char)0+"😀"),"二進位讀回");
        try{binaryIn.readInt();check(false,"不完整的整數須報錯");}
        catch(java.io.EOFException expected){ }
        StringBuilder joinedValues=new StringBuilder();
        joinedValues.append(Long.MIN_VALUE).append(':').append(22.0).append(':').append(1.0e8f)
            .append(new char[]{'a','b','c'},1,1).append("XY",1,2).appendCodePoint(0x1f600);
        check("-9223372036854775808:22.0:1.0E8bY😀".equals(joinedValues.toString()),"附加長整數、浮點數和文字區段");
        javax.crypto.KeyGenerator keygen=javax.crypto.KeyGenerator.getInstance("AES");
        keygen.init(256,new java.security.SecureRandom());
        javax.crypto.SecretKey generated=keygen.generateKey();
        check(generated.getEncoded().length==32 && "AES".equals(generated.getAlgorithm()),"標準 AES 金鑰產生器");
        try{keygen.init(42);check(false,"拒絕不合法的金鑰長度");}
        catch(java.security.InvalidParameterException expected){ }
        javax.crypto.Cipher ctrCipher=javax.crypto.Cipher.getInstance("AES/CTR/NoPadding");
        javax.crypto.spec.SecretKeySpec zeroKey=new javax.crypto.spec.SecretKeySpec(new byte[16],"AES");
        ctrCipher.init(javax.crypto.Cipher.ENCRYPT_MODE,zeroKey,iv);
        byte[] ctrTest={102,-23,75,-44,-17,-118,44,59,-120,76,-6,89,-54,52,43,46,88,-30,-4,-50,-6};
        byte[] ctrBuffer=new byte[21];
        check(ctrCipher.update(ctrBuffer,0,5,ctrBuffer,0)==5 &&
            ctrCipher.update(ctrBuffer,5,16,ctrBuffer,5)==16 &&
            Arrays.equals(ctrBuffer,ctrTest),"CTR 分段與原地更新");
        ctrCipher.init(javax.crypto.Cipher.DECRYPT_MODE,zeroKey,iv);
        check(Arrays.equals(new byte[21],ctrCipher.doFinal(ctrTest)),"CTR 與 JDK 互通");
        java.util.TimeZone eastern = java.util.TimeZone.getTimeZone("America/New_York");
        java.util.TimeZone fixed = java.util.TimeZone.getTimeZone("GMT-330");
        check(eastern.getOffset(1704067200000L)==-18000000 && eastern.getOffset(1719792000000L)==-14400000 &&
            eastern.inDaylightTime(new java.util.Date(1719792000000L)) && !eastern.inDaylightTime(new java.util.Date(1704067200000L)) &&
            fixed.getID().equals("GMT-03:30") && fixed.getRawOffset()==-12600000 && !fixed.useDaylightTime() &&
            fixed.getDSTSavings()==0 && java.util.TimeZone.getTimeZone("Unknown/Zone").getID().equals("GMT") &&
            java.util.TimeZone.getDefault().getID().length()>0 && java.util.TimeZone.getAvailableIDs().length>200,"夏令時間、固定時差與裝置預設時區");
        java.util.ArrayList<String> allItems = new java.util.ArrayList<>();
        java.util.HashSet<String> uniqueItems = new java.util.HashSet<>();
        check(java.util.Collections.addAll(allItems,"a","a","b") && allItems.size()==3 &&
            java.util.Collections.addAll(uniqueItems,"a","a") && !java.util.Collections.addAll(uniqueItems,"a") &&
            !java.util.Collections.disjoint(uniqueItems,allItems),"批次加入元素與重複判定");
        java.util.Collections.fill(allItems,"b");
        check(java.util.Collections.disjoint(allItems,uniqueItems) && allItems.get(0).equals("b"),"批次填入與交集");
        java.io.StringWriter printable = new java.io.StringWriter();
        java.io.PrintWriter printer = new java.io.PrintWriter(printable,true);
        printer.print(9);
        printer.println(true);
        IllegalStateException combined = new IllegalStateException("outer",new RuntimeException("inner"));
        combined.addSuppressed(new IllegalArgumentException("extra"));
        combined.printStackTrace(printer);
        check(android.util.Log.getStackTraceString(null).isEmpty() &&
                android.util.Log.getStackTraceString(new RuntimeException(new java.net.UnknownHostException("offline"))).isEmpty() &&
                android.util.Log.getStackTraceString(combined).contains("Caused by: java.lang.RuntimeException: inner"),
                "日誌保留例外鏈與忽略無法解析的主機");
        printer.close();
        check(printable.toString().startsWith("9true\njava.lang.IllegalStateException: outer") &&
            printable.toString().contains("Suppressed: java.lang.IllegalArgumentException: extra") &&
            printable.toString().contains("Caused by: java.lang.RuntimeException: inner"),"文字輸出與例外鏈");
        android.util.Size imageSize = android.util.Size.parseSize("1920*1080");
        android.util.SizeF boundsF = android.util.SizeF.parseSizeF("3.5x-4.25");
        check(imageSize.equals(new android.util.Size(1920,1080)) && imageSize.getHeight()==1080 &&
            imageSize.getWidth()==1920 && imageSize.hashCode()==((1920<<16)^1080) && imageSize.toString().equals("1920x1080") &&
            boundsF.getWidth()==3.5f && boundsF.getHeight()==-4.25f && boundsF.equals(new android.util.SizeF(3.5f,-4.25f)) &&
            boundsF.toString().equals("3.5x-4.25"),"整數與浮點尺寸");
        try { new android.util.SizeF(1,Float.POSITIVE_INFINITY); throw new AssertionError(); }
        catch (IllegalArgumentException expected) { }
        android.widget.LinearLayout.LayoutParams weighted = new android.widget.LinearLayout.LayoutParams(301,42,2.5f);
        IllegalArgumentException assertionCause=new IllegalArgumentException("cause");
        AssertionError assertionExample=new AssertionError(assertionCause);
        check(assertionExample.getCause()==assertionCause && assertionExample.getMessage().contains("cause")
              && "null".equals(new AssertionError((Object)null).getMessage())
              && "9000000012".equals(new AssertionError(9000000012L).getMessage()),"斷言保留訊息與原始例外");
        float[] hsvValues={-1,-1,-1,47};
        android.graphics.Color.colorToHSV(0x7200ffff,hsvValues);
        check(hsvValues[0]==180 && hsvValues[1]==1 && hsvValues[2]==1 && hsvValues[3]==47 &&
              android.graphics.Color.HSVToColor(0x72,hsvValues)==0x7200ffff,"半透明色彩轉換");
        android.graphics.Color.RGBToHSV(0xc2,0x24,0x73,hsvValues);
        check(hsvValues[0]==330 && android.graphics.Color.HSVToColor(hsvValues)==0xffc22473,"色相環轉換");
        android.graphics.Color.colorToHSV(0xff000000,hsvValues);
        check(hsvValues[0]==0 && hsvValues[1]==0 && hsvValues[2]==0,"黑色的飽和度與明度");
        android.widget.RelativeLayout.LayoutParams relative=new android.widget.RelativeLayout.LayoutParams(74,28);
        int[] rules=relative.getRules();
        relative.addRule(android.widget.RelativeLayout.BELOW,43);
        relative.addRule(android.widget.RelativeLayout.ALIGN_PARENT_TOP);
        android.widget.RelativeLayout.LayoutParams relativeSnapshot=new android.widget.RelativeLayout.LayoutParams(relative);
        relative.removeRule(android.widget.RelativeLayout.BELOW);
        check(rules==relative.getRules() && rules.length==22 && rules[3]==0 && rules[10]==-1 &&
              relativeSnapshot.getRule(3)==43 && relativeSnapshot.getRules()!=rules,"相對版面規則與複製");
        try { relative.addRule(22); check(false,"超出版面規則索引"); }
        catch (ArrayIndexOutOfBoundsException expected) { }
        weighted.setMargins(1,2,3,4);
        weighted.gravity = android.view.Gravity.BOTTOM;
        android.widget.LinearLayout.LayoutParams copied = new android.widget.LinearLayout.LayoutParams(weighted);
        android.view.ViewGroup.LayoutParams simple = new android.view.ViewGroup.LayoutParams(weighted);
        weighted.setMargins(6,7,8,9);
        android.widget.FrameLayout.LayoutParams framed = new android.widget.FrameLayout.LayoutParams(-1,-2,android.view.Gravity.CENTER);
        check(simple.width==301 && simple.height==42 && copied.weight==2.5f && copied.gravity==android.view.Gravity.BOTTOM &&
            copied.leftMargin==1 && copied.topMargin==2 && copied.rightMargin==3 && copied.bottomMargin==4 &&
            new android.widget.FrameLayout.LayoutParams(framed).gravity==android.view.Gravity.CENTER,"複製版面尺寸、邊界與權重");
        java.util.Deque<String> concurrentDeque = new java.util.concurrent.ConcurrentLinkedDeque<String>();
        concurrentDeque.add("y");
        concurrentDeque.addFirst("x");
        concurrentDeque.addLast("z");
        check("z".equals(concurrentDeque.descendingIterator().next())
                && concurrentDeque.removeAll(java.util.Collections.singleton("y"))
                && "x".equals(concurrentDeque.peekFirst()) && "z".equals(concurrentDeque.pollLast())
                && "x".equals(concurrentDeque.removeFirst()) && concurrentDeque.isEmpty(), "雙端佇列");
        java.util.concurrent.LinkedBlockingDeque<String> boundedDeque = new java.util.concurrent.LinkedBlockingDeque<String>(2);
        boundedDeque.addLast("2");
        boundedDeque.push("1");
        check(!boundedDeque.offerFirst("0") && !boundedDeque.offer("3")
                && boundedDeque.remainingCapacity()==0 && "2".equals(boundedDeque.toArray(new String[0])[1])
                && "1".equals(boundedDeque.poll()) && boundedDeque.remainingCapacity()==1,
                "有界雙端佇列容量與順序");
        final java.util.concurrent.LinkedBlockingDeque<String> inbox =
            new java.util.concurrent.LinkedBlockingDeque<String>(2);
        final boolean[] queueResumed={false};
        Thread queueConsumer=new Thread(new Runnable(){
            public void run(){
                final Thread receiver=Thread.currentThread();
                String[] keys={"b","a"};
                Arrays.sort(keys,new java.util.Comparator<String>(){
                    public int compare(String left,String right){
                        if(!queueResumed[0]){
                            try{
                                queueResumed[0]="ready".equals(inbox.poll(80,TimeUnit.MILLISECONDS))
                                    && Thread.currentThread()==receiver;
                            }catch(InterruptedException e){throw new IllegalStateException(e);}
                        }
                        return left.compareTo(right);
                    }
                });
            }
        });
        queueConsumer.start();
        Thread queueProducer=new Thread(new Runnable(){public void run(){inbox.offer("ready");}});
        queueProducer.start();
        queueConsumer.join();
        queueProducer.join();
        check(queueResumed[0] && inbox.isEmpty(),"平台回呼中的佇列傳遞與執行緒還原");
        final ThreadGroup appGroup = Thread.currentThread().getThreadGroup();
        final ThreadGroup parentGroup = appGroup.getParent();
        final ThreadGroup subGroup = new ThreadGroup(appGroup, "sub");
        ThreadGroup[] groupList = new ThreadGroup[1];
        check(parentGroup!=null && parentGroup.getParent()==null && subGroup.getParent()==appGroup
                && parentGroup.enumerate(groupList, false)==1 && groupList[0]==appGroup
                && appGroup.activeGroupCount()>=1 && Thread.activeCount()>=1,
                "主執行緒群組與子群組");
        final boolean[] groupResult = new boolean[1];
        Thread groupedWorker = new Thread(subGroup, new Runnable(){
            public void run() {
                Thread[] entries = new Thread[2];
                groupResult[0]=Thread.currentThread().getThreadGroup()==subGroup
                        && new Thread().getThreadGroup()==subGroup && subGroup.activeCount()==1
                        && subGroup.enumerate(entries)==1 && entries[0]==Thread.currentThread();
            }
        }, "grouped", 0L);
        groupedWorker.start();
        groupedWorker.join(2000);
        check(groupResult[0] && groupedWorker.getThreadGroup()==null
                && subGroup.activeCount()==0, "群組繼承、列舉與執行緒結束");
        final java.util.ArrayList<String> backingList = new java.util.ArrayList<String>();
        backingList.add("a"); backingList.add(null); backingList.add("b"); backingList.add("b");
        java.util.AbstractList<String> mutableDerived = new java.util.AbstractList<String>() {
            public int size() {return backingList.size();}
            public String get(int index) {return backingList.get(index);}
            public String remove(int index) {return backingList.remove(index);}
            public void add(int index, String value) {backingList.add(index,value);}
        };
        check(mutableDerived.contains(null) && mutableDerived.remove(null) && mutableDerived.remove("b")
                && !mutableDerived.remove("x") && backingList.size()==2
                && "b".equals(backingList.get(1)), "自訂清單透過走訪器移除第一個相符元素");
        check(mutableDerived.add("尾端") && mutableDerived.size()==3 && "尾端".equals(backingList.get(2)),
            "抽象清單沿用子類別插入方法");
        android.animation.ValueAnimator firstAnim = android.animation.ValueAnimator.ofInt(0, 100);
        android.animation.ValueAnimator nextAnim = android.animation.ValueAnimator.ofInt(100, 300);
        firstAnim.setDuration(80); nextAnim.setDuration(120);
        android.animation.AnimatorSet animSequence = new android.animation.AnimatorSet();
        animSequence.playSequentially(firstAnim, nextAnim);
        animSequence.setStartDelay(5);
        check(animSequence.getChildAnimations().size()==2 && animSequence.getDuration()==-1L
                && animSequence.getTotalDuration()==205L, "依序播放動畫的延遲與總長");
        animSequence.setCurrentPlayTime(140);
        check(((Integer)firstAnim.getAnimatedValue())==100
                && Math.abs(((Integer)nextAnim.getAnimatedValue())-200)<=1,
                "動畫集合手動定位");
        animSequence.start();
        check(animSequence.isRunning() && firstAnim.isStarted() && !nextAnim.isStarted(), "先行動畫");
        animSequence.end();
        check(!animSequence.isRunning() && !firstAnim.isRunning() && !nextAnim.isRunning()
                && ((Integer)nextAnim.getAnimatedValue())==300, "動畫集合終點");
        android.animation.AnimatorSet concurrentAnims = new android.animation.AnimatorSet();
        concurrentAnims.play(firstAnim).with(nextAnim).after(7);
        concurrentAnims.setDuration(100);
        check(concurrentAnims.getTotalDuration()==107L, "同時播放的長度與起點");
        android.animation.AnimatorSet togetherAnims = new android.animation.AnimatorSet();
        togetherAnims.playTogether(java.util.Arrays.<android.animation.Animator>asList(firstAnim,nextAnim));
        togetherAnims.start();
        check(firstAnim.isStarted() && nextAnim.isStarted(), "同時開始子動畫");
        togetherAnims.cancel();
        check(!firstAnim.isStarted() && !nextAnim.isStarted(), "取消動畫集合");
        int channels=android.graphics.Color.argb(0.5f,1.0f,0.2f,0.4f);
        check(android.graphics.Color.alpha(channels)==128 && android.graphics.Color.red(channels)==255
                && android.graphics.Color.green(channels)==51 && android.graphics.Color.blue(channels)==102,
                "浮點色彩與整數分量");
        {
            final android.animation.TypeEvaluator<String> choose=new android.animation.TypeEvaluator<String>() {
                public String evaluate(float p,String left,String right){return p<0.5f?left:right;}
            };
            android.animation.ValueAnimator discrete=android.animation.ValueAnimator.ofObject(choose,"A","B","C");
            discrete.setInterpolator(null);discrete.setCurrentFraction(0.6f);
            check("B".equals(discrete.getAnimatedValue()),"物件動畫的區段起點");
            discrete.setCurrentFraction(0.8f);
            check("C".equals(discrete.getAnimatedValue()),"物件動畫的區段終點");
            discrete.setObjectValues("A","C");
            discrete.setCurrentFraction(0.4f);
            check("A".equals(discrete.getAnimatedValue()),"更新物件動畫端點");
            android.animation.ValueAnimator integers=android.animation.ValueAnimator.ofInt(0,30);
            integers.setEvaluator(new android.animation.IntEvaluator());
            integers.setInterpolator(null);integers.setCurrentFraction(0.5f);
            check(((Integer)integers.getAnimatedValue()).intValue()==15,"整數估值器");
        }
        {
            java.util.Enumeration<java.net.NetworkInterface> isolated=java.net.NetworkInterface.getNetworkInterfaces();
            java.net.NetworkInterface iface=isolated.nextElement();
            check(!isolated.hasMoreElements() && iface.isLoopback() && iface.isUp()
                && iface.getHardwareAddress()==null && java.net.NetworkInterface.getByName("lo").equals(iface)
                && java.net.NetworkInterface.getByName("wlan0")==null,"回送介面隔離");
            java.util.Enumeration<java.net.InetAddress> values=iface.getInetAddresses();
            int localCount=0;
            while(values.hasMoreElements()){
                java.net.InetAddress addr=values.nextElement();
                check(addr.isLoopbackAddress() && java.net.NetworkInterface.getByInetAddress(addr)==iface,"工作階段回送位址");
                localCount++;
            }
            check(localCount==2,"雙協定回送位址");
            try { values.nextElement();throw new AssertionError("列舉已結束"); } catch(java.util.NoSuchElementException expected){}
        }
        {
            java.util.Map<Integer,String> byValue=new java.util.LinkedHashMap<Integer,String>();
            java.util.Map<Integer,String> byRef=new java.util.IdentityHashMap<Integer,String>();
            String xval=new String("文字"),yval=new String("文字");
            byValue.put(1,xval);byRef.put(1,xval);byValue.put(2,null);
            check(byValue.containsValue(yval) && byValue.containsValue(null) &&
                java.util.Collections.unmodifiableMap(byValue).containsValue(yval)
                && byRef.containsValue(xval) && !byRef.containsValue(yval),"對照表值查詢");
        }
        final int[] resumedFuture = {0};
        java.util.concurrent.FutureTask<String> sleeper = new java.util.concurrent.FutureTask<String>(
                Executors.callable(new Runnable() { public void run() {
                    for (int i=0; i<2; i++) {
                        java.util.concurrent.locks.LockSupport.parkNanos(this,1000000);
                        resumedFuture[0]++;
                    }
                }}, "resumed")) {
            protected void done() { resumedFuture[0]+=10; }
        };
        new Thread(new Runnable() { public void run(){ sleeper.run(); resumedFuture[0]+=100; }}).start();
        check("resumed".equals(sleeper.get(2,TimeUnit.SECONDS)) && resumedFuture[0]==112,
                "多次喚醒後傳回工作結果與外層控制權");
        java.util.concurrent.FutureTask<String> rejectAfterWait=new java.util.concurrent.FutureTask<>(
                new java.util.concurrent.Callable<String>() { public String call() throws Exception {
                    Thread.sleep(1);
                    throw new IllegalArgumentException("resume");
                }});
        new Thread(rejectAfterWait).start();
        try {rejectAfterWait.get(2,TimeUnit.SECONDS); throw new AssertionError("等待後例外遺失");}
        catch(java.util.concurrent.ExecutionException expected) {
            check(expected.getCause() instanceof IllegalArgumentException,"喚醒後的例外");
        }
        Writable dest = new Writable();
        java.lang.reflect.Field wideField = Writable.class.getDeclaredField("wide");
        check(!wideField.isSynthetic() && !wideField.isEnumConstant() &&
              Ordering.class.getDeclaredField("FIRST").isEnumConstant(),"欄位合成旗標與列舉常數");
        try { wideField.set(dest, 9); throw new AssertionError(); } catch (IllegalAccessException expected) {}
        wideField.setAccessible(true);
        wideField.setInt(dest, -17);
        check(wideField.getLong(dest)==-17L && wideField.getDouble(dest)==-17.0, "整數欄位擴大讀寫");
        try {wideField.getInt(dest); throw new AssertionError();} catch(IllegalArgumentException expected){}
        java.lang.reflect.Field primitiveField=Writable.class.getField("signedField");
        primitiveField.setByte(null,(byte)-12);
        check(primitiveField.getInt(null)==-12 && primitiveField.getFloat(null)==-12f,"有號欄位轉換");
        primitiveField.setChar(null,(char)65535);
        check(primitiveField.getLong(null)==65535L,"無號碼元欄位轉換");
        java.lang.reflect.Field switchField=Writable.class.getField("switchField");
        switchField.setBoolean(null,true);
        check(switchField.getBoolean(null),"布林欄位讀寫");
        try {switchField.setInt(null,1); throw new AssertionError();} catch(IllegalArgumentException expected){}
        wideField.set(dest, -7);
        check(dest.wide == -7L && ((Long)wideField.get(dest)).longValue() == -7L,"反射擴大轉換");
        try { wideField.set(dest, 1.5); throw new AssertionError(); } catch (IllegalArgumentException expected) {}
        try { wideField.set(null, 2); throw new AssertionError(); } catch (NullPointerException expected) {}
        java.lang.reflect.Field labelField = Writable.class.getField("label");
        labelField.set(null,"label");
        check("label".equals(Writable.label),"反射靜態欄位");
        try { labelField.set(null, 2); throw new AssertionError(); } catch (IllegalArgumentException expected) {}
        java.lang.reflect.Field constantField = Writable.class.getField("constant");
        constantField.setAccessible(true);
        try { constantField.set(null, "bad"); throw new AssertionError(); } catch (IllegalAccessException expected) {}
        java.util.concurrent.BlockingQueue<Integer> ranked = new java.util.concurrent.PriorityBlockingQueue<>(1);
        ranked.put(8);
        ranked.offer(-3, 1, TimeUnit.MILLISECONDS);
        ranked.add(3);
        check(ranked.peek()==-3 && ranked.size()==3 && ranked.remainingCapacity()==Integer.MAX_VALUE
                && ranked.take()==-3 && ranked.poll()==3 && ranked.remove(Integer.valueOf(8))
                && ranked.poll(0, TimeUnit.MILLISECONDS)==null,"優先佇列依序取出與逾時");
        new Thread(() -> ranked.offer(7)).start();
        check(ranked.take()==7, "優先佇列等待背景工作");
        java.util.concurrent.PriorityBlockingQueue<Integer> descending =
                new java.util.concurrent.PriorityBlockingQueue<>(2, (x,y) -> Integer.compare(y,x));
        descending.addAll(java.util.Arrays.asList(3,7,5));
        check(descending.poll()==7 && descending.peek()==5 && descending.contains(3),"優先佇列比較器");
        descending.clear();
        check(descending.isEmpty(),"優先佇列清除");
        android.graphics.Bitmap.Config[] configs=android.graphics.Bitmap.Config.values();
        check(configs.length==6 && configs[1]==android.graphics.Bitmap.Config.RGB_565
            && configs[3]==android.graphics.Bitmap.Config.ARGB_8888 && configs[5].ordinal()==5,
            "點陣圖格式依宣告排序");
        check(android.graphics.ColorSpace.Named.values()[7]==android.graphics.ColorSpace.Named.DISPLAY_P3
            && android.graphics.ColorSpace.Named.CIE_LAB.ordinal()==15,"色彩空間宣告順序");
        CloneLeaf originalLeaf=new CloneLeaf();
        CloneLeaf copiedLeaf=(CloneLeaf)originalLeaf.copy();
        copiedLeaf.count++;
        copiedLeaf.data[0]=6;
        check(copiedLeaf!=originalLeaf && copiedLeaf.stamp==originalLeaf.stamp &&
                originalLeaf.count==3 && copiedLeaf.count==4 && originalLeaf.data[0]==6 && CloneLeaf.calls==1,
                "淺複製保留繼承欄位與參照");
        try { new CloneBase().copy();throw new AssertionError(); } catch (CloneNotSupportedException expected) {}
        class SampleCharset extends java.nio.charset.Charset {
            SampleCharset(String name){super(name,new String[]{"alias.1","alias.1","alias:2"});}
            public boolean contains(java.nio.charset.Charset c){return equals(c);}
            public java.nio.charset.CharsetDecoder newDecoder(){return java.nio.charset.StandardCharsets.UTF_8.newDecoder();}
            public java.nio.charset.CharsetEncoder newEncoder(){return java.nio.charset.StandardCharsets.UTF_8.newEncoder();}
        }
        SampleCharset sampleCs=new SampleCharset("UTF-8");
        check(sampleCs.name().equals("UTF-8") && sampleCs.equals(java.nio.charset.StandardCharsets.UTF_8) &&
                sampleCs.hashCode()=="UTF-8".hashCode() && sampleCs.aliases().size()==2 &&
                sampleCs.aliases().contains("alias:2") && "測".getBytes(sampleCs).length==3,"自訂字集名稱和別名");
        try {new SampleCharset("bad/name");throw new AssertionError("非法字集名稱");}
        catch(java.nio.charset.IllegalCharsetNameException expected){}
        android.os.Parcel stringsParcel=android.os.Parcel.obtain();
        stringsParcel.writeStringList(null);
        stringsParcel.writeStringList(java.util.Collections.<String>emptyList());
        java.util.List<String> stringsIn=java.util.Arrays.asList("a",null,"文本");
        stringsParcel.writeStringList(stringsIn);
        stringsParcel.writeStringList(stringsIn);
        stringsParcel.writeStringList(java.util.Collections.singletonList("last"));
        stringsParcel.setDataPosition(0);
        check(stringsParcel.createStringArrayList()==null && stringsParcel.createStringArrayList().isEmpty()
                && stringsIn.equals(stringsParcel.createStringArrayList()),"Parcel 空值與字串清單");
        java.util.ArrayList<String> stringsOut=new java.util.ArrayList<>();
        stringsParcel.readStringList(stringsOut);
        check(stringsIn.equals(stringsOut),"Parcel 填入字串清單");
        stringsParcel.readStringList(stringsOut);
        check(stringsOut.size()==1 && stringsOut.get(0).equals("last") && stringsParcel.dataAvail()==0,
                "Parcel 縮短字串清單");
        stringsParcel.recycle();
        android.os.Parcel flat=android.os.Parcel.obtain();
        android.os.Bundle payload=new android.os.Bundle();
        payload.putInt("x",0x12345678);
        payload.writeToParcel(flat,0);
        byte[] parcelWire=flat.marshall();
        check(java.util.Arrays.equals(parcelWire,new byte[]{20,0,0,0,66,78,68,76,1,0,0,0,1,0,0,0,120,0,0,0,
            1,0,0,0,120,86,52,18}) && flat.dataPosition()==28,"Android 9 Bundle 位元組格式");
        flat.setDataPosition(24);
        flat.writeInt(-12);
        flat.setDataPosition(0);
        android.os.Bundle copiedBundle=new android.os.Bundle();
        copiedBundle.readFromParcel(flat);
        check(copiedBundle.getInt("x")==-12 && flat.dataAvail()==0, "Parcel 定位與覆寫");
        int endPos=flat.dataPosition();
        check(flat.readInt()==0 && flat.readFloat()==0f && flat.readLong()==0L &&
                flat.dataPosition()==endPos,"Parcel 尾端讀取純量");
        flat.writeInt(937);
        flat.setDataPosition(endPos);
        check(flat.readDouble()==0d && flat.dataPosition()==endPos &&
                flat.readInt()==937,"Parcel 不足八個位元組保留原位置");
        payload.putString("caption","文字😀");
        payload.putByteArray("bytes",new byte[]{4,5,6});
        payload.putLongArray("long",new long[]{-1L,0x100000001L});
        payload.putBundle("nested",copiedBundle);
        flat.setDataSize(0);
        flat.writeBundle(payload);
        flat.writeLong(-7500000000L);
        flat.writeString(null);
        byte[] marshalled=flat.marshall();
        flat.recycle();
        android.os.Parcel restored=android.os.Parcel.obtain();
        restored.unmarshall(marshalled,0,marshalled.length);
        restored.setDataPosition(0);
        android.os.Bundle received=restored.readBundle();
        check(received.getBundle("nested").getInt("x")==-12 && received.getByteArray("bytes")[2]==6
            && "文字😀".equals(received.getString("caption")) && received.getLongArray("long")[1]==0x100000001L
            && restored.readLong()==-7500000000L && restored.readString()==null && restored.dataAvail()==0,
            "Parcel 巢狀 Bundle、字串與陣列往返");
        restored.recycle();
        java.util.concurrent.ExecutorService originalPool=java.util.concurrent.Executors.newFixedThreadPool(1);
        java.util.concurrent.ExecutorService readonlyPool=java.util.concurrent.Executors.unconfigurableExecutorService(originalPool);
        check(readonlyPool!=originalPool && !(readonlyPool instanceof ThreadPoolExecutor)
                && readonlyPool.submit(()->"work").get().equals("work"),"限制執行器可見介面");
        readonlyPool.shutdown();
        check(originalPool.isShutdown() && readonlyPool.isShutdown(),"執行服務沿用原有佇列");
        ScheduledExecutorService originalTimer=java.util.concurrent.Executors.newSingleThreadScheduledExecutor();
        ScheduledExecutorService wrappedTimer=java.util.concurrent.Executors.unconfigurableScheduledExecutorService(originalTimer);
        check(wrappedTimer.schedule(()->"timer",0,TimeUnit.MILLISECONDS).get().equals("timer"),"排程執行器代理");
        wrappedTimer.shutdown();
        LinkedBlockingQueue<Integer> deliveredWhat=new LinkedBlockingQueue<>();
        android.os.HandlerThread messengerWorker=new android.os.HandlerThread("messenger");
        messengerWorker.start();
        android.os.Handler messengerHandler=new android.os.Handler(messengerWorker.getLooper()){
            @Override public void handleMessage(android.os.Message message){
                check(message.sendingUid==android.os.Process.myUid(),"本機訊息發送者");
                deliveredWhat.add(message.what);
            }
        };
        android.os.Messenger sender=new android.os.Messenger(messengerHandler);
        android.os.Messenger secondSender=new android.os.Messenger(sender.getBinder());
        check(sender.equals(secondSender) && new android.os.Messenger(messengerHandler).getBinder()==sender.getBinder(),
            "本機 Messenger 共用 Handler 的 Binder");
        secondSender.send(android.os.Message.obtain(messengerHandler,27));
        check(deliveredWhat.take()==27,"本機 Messenger 依目標佇列派送");
        messengerWorker.quit();
        java.util.concurrent.ScheduledThreadPoolExecutor timedPool=new java.util.concurrent.ScheduledThreadPoolExecutor(1);
        timedPool.setKeepAliveTime(7,TimeUnit.SECONDS);
        timedPool.allowCoreThreadTimeOut(true);
        check(timedPool.getKeepAliveTime(TimeUnit.NANOSECONDS)==7000000000L && timedPool.allowsCoreThreadTimeOut(),
            "執行緒池閒置時間的 64 位元換算");
        try{timedPool.setKeepAliveTime(0,TimeUnit.SECONDS);throw new AssertionError();}catch(IllegalArgumentException expected){}
        timedPool.setCorePoolSize(2);
        check(timedPool.getCorePoolSize()==2,"調整工作池容量");
        timedPool.shutdown();
        java.util.Calendar calendar=java.util.Calendar.getInstance();
        calendar.setTimeZone(java.util.TimeZone.getTimeZone("GMT+08:00"));
        calendar.setTimeInMillis(-1L);
        check(calendar.get(java.util.Calendar.YEAR)==1970 && calendar.get(java.util.Calendar.DAY_OF_WEEK)==5
            && calendar.get(java.util.Calendar.HOUR_OF_DAY)==7 && calendar.get(java.util.Calendar.MILLISECOND)==999
            && calendar.getTime().getTime()==-1L,"日曆負時間戳跨日");
        calendar.clear();
        calendar.set(2024,1,29,10,15,22);
        java.util.Calendar movedDate=(java.util.Calendar)calendar.clone();
        movedDate.add(java.util.Calendar.YEAR,1);
        check(movedDate.get(java.util.Calendar.DAY_OF_MONTH)==28 && calendar.get(java.util.Calendar.DAY_OF_YEAR)==60
            && movedDate.getTime().after(calendar.getTime()),"複製日曆與跨閏年");
        java.util.Calendar springCalendar=new java.util.GregorianCalendar(java.util.TimeZone.getTimeZone("America/New_York"));
        springCalendar.clear();
        springCalendar.set(2024,2,9,12,0,0);
        long beforeTransition=springCalendar.getTimeInMillis();
        springCalendar.add(java.util.Calendar.DATE,1);
        check(springCalendar.getTimeInMillis()-beforeTransition==23*3600000L &&
            springCalendar.get(java.util.Calendar.HOUR_OF_DAY)==12,"跨日光節約依當地日曆相加");
        check("-1.88".equals(new java.math.BigDecimal("-3.75").divide(
                new java.math.BigDecimal("2.0"),java.math.RoundingMode.HALF_EVEN).toString()) &&
                "0.3".equals(java.math.BigDecimal.ONE.divide(java.math.BigDecimal.valueOf(3),1,
                java.math.RoundingMode.DOWN).toString()),"十進位除法與目標位數");
        java.math.BigDecimal decimalSec=java.math.BigDecimal.valueOf(-2L)
                .add(java.math.BigDecimal.valueOf(125000000,9));
        java.math.BigDecimal decimalProduct=decimalSec.multiply(java.math.BigDecimal.valueOf(4L));
        check(decimalProduct.toPlainString().equals("-7.500000000") &&
                decimalProduct.movePointRight(9).toBigIntegerExact().longValue()==-7500000000L &&
                decimalProduct.setScale(0,java.math.RoundingMode.HALF_EVEN).longValueExact()==-8L &&
                new java.math.BigDecimal("-6.5").setScale(0,java.math.RoundingMode.HALF_EVEN).intValue()==-6 &&
                new java.math.BigDecimal("1.00").compareTo(java.math.BigDecimal.ONE)==0 &&
                !new java.math.BigDecimal("1.0").equals(java.math.BigDecimal.ONE),"十進位換算與捨入");
        try {
            java.math.BigDecimal.valueOf(Long.MAX_VALUE).multiply(java.math.BigDecimal.TEN).longValueExact();
            check(false,"超過長整數範圍");
        } catch(ArithmeticException expected) {}
        try {
            decimalProduct.toBigIntegerExact();
            check(false,"精確換算拒絕非整數");
        } catch(ArithmeticException expected) {}
        StringBuilder mutableText=new StringBuilder("測\ud83d\ude00試");
        mutableText.setLength(2);
        check(mutableText.length()==2 && mutableText.charAt(1)=='\ud83d' && mutableText.toString().charAt(1)=='\ud83d',
                "保留高代理碼元");
        mutableText.append('\ude00').insert(1,33).deleteCharAt(1).delete(1,2);
        check(mutableText.toString().equals("測\ud83d\ude00"),"碼元插入及刪除");
        mutableText.replace(1,40,"試").setLength(4);
        check(mutableText.charAt(3)==0 && mutableText.length()==4,"補零");
        mutableText.setCharAt(2,'文');
        mutableText.setLength(3);
        check(mutableText.toString().equals("測試文"),"原位取代");
        try {
            mutableText.setLength(-1);
            check(false,"拒絕負長度");
        } catch (StringIndexOutOfBoundsException expected) {}
        java.util.concurrent.CopyOnWriteArraySet<String> copySet = new java.util.concurrent.CopyOnWriteArraySet<>();
        check(copySet.isEmpty() && copySet.add("A") && !copySet.add("A") && copySet.add("B"),"快照集合新增及空值");
        Iterator<String> stableSet=copySet.iterator();
        check(copySet.removeAll(Arrays.asList("A","B")) && copySet.isEmpty() &&
                stableSet.next().equals("A") && stableSet.next().equals("B") && !stableSet.hasNext(),"集合刪除保留既有迭代快照");
        check(TimeUnit.NANOSECONDS.toString().equals("NANOSECONDS") &&
                TimeUnit.valueOf(TimeUnit.HOURS.toString())==TimeUnit.HOURS &&
                java.math.RoundingMode.CEILING.toString().equals("CEILING"),"平台列舉預設名稱與文字轉換");
        String smileSeq="a\ud83d\ude00b";
        check(smileSeq.codePointAt(1)==0x1f600 && smileSeq.codePointBefore(3)==0x1f600 &&
                Character.codePointAt(smileSeq,2)==0xde00 && Character.codePointBefore(smileSeq,2)==0xd83d &&
                smileSeq.codePointCount(0,4)==3 && smileSeq.codePointCount(0,2)==2 &&
                smileSeq.offsetByCodePoints(3,-1)==1 && smileSeq.offsetByCodePoints(1,2)==4,"UTF-16 碼點與碼元邊界");
        try {smileSeq.codePointAt(4);throw new AssertionError();}catch(IndexOutOfBoundsException expected){}
        android.os.Bundle immutableExtras=android.os.Bundle.EMPTY;
        try { immutableExtras.putInt("x",1); throw new AssertionError("空 Bundle 可被寫入"); }
        catch(UnsupportedOperationException expected){}
        android.os.Bundle writableExtras=new android.os.Bundle(immutableExtras);
        writableExtras.putLong("x",3L);
        check(immutableExtras==android.os.Bundle.EMPTY && immutableExtras.isEmpty() &&
                writableExtras.getLong("x")==3L,"空 Bundle 共用且複製後可寫");
        check(Letter.INIT.getDeclaringClass()==Letter.class && Letter.CUSTOM.getClass()!=Letter.class &&
              Letter.CUSTOM.getDeclaringClass()==Letter.class && Letter.CUSTOM.compareTo(Letter.INIT)>0 &&
              TimeUnit.SECONDS.getDeclaringClass()==TimeUnit.class, "一般列舉與常數子類別的宣告型別");
        java.util.EnumMap<Ordering, String> ordered = new java.util.EnumMap<>(Ordering.class);
        ordered.put(Ordering.THIRD, "three");
        ordered.putAll(java.util.Collections.singletonMap(Ordering.FIRST, "one"));
        ordered.putAll(java.util.Collections.singletonMap(Ordering.THIRD, "3"));
        check("one".equals(ordered.get(Ordering.FIRST)) && ordered.size() == 2 &&
              "3".equals(ordered.get(Ordering.THIRD)), "列舉鍵對照表批次新增與覆寫");
        java.nio.file.FileSystem nioFS = java.nio.file.FileSystems.getDefault();
        java.nio.file.Path nioPath = nioFS.getPath("/data", "local//", "one");
        check(nioFS.provider().getFileSystem(java.net.URI.create("file:///")) == nioFS &&
                java.nio.file.Paths.get(java.net.URI.create("file:///data/a%20b")).toString().equals("/data/a b"),
                "檔案提供者與 URI");
        check(nioFS.isOpen() && !nioFS.isReadOnly() && nioFS.getSeparator().equals("/") &&
                nioPath.getFileSystem() == nioFS && nioPath.toString().equals("/data/local/one") &&
                nioFS.provider().getScheme().equals("file"), "私有檔案系統與預設路徑");
        try {
            nioFS.close();
            throw new AssertionError("預設檔案系統不能關閉");
        } catch (UnsupportedOperationException expected) {}
        java.net.URI privateRoot=java.net.URI.create("file:///");
        java.net.URI encodedURI=java.net.URI.create("https://example.org:443/a%2Fb?q=1%202#section");
        check(privateRoot.getPath().equals("/") && privateRoot.getAuthority()==null &&
              encodedURI.getRawPath().equals("/a%2Fb") && encodedURI.getPath().equals("/a/b") &&
              encodedURI.getQuery().equals("q=1 2") && encodedURI.toURL().getPort()==443 &&
              encodedURI.toURL().getFile().equals("/a%2Fb?q=1%202") &&
              encodedURI.resolve("next").getPath().equals("/next"), "URI 原文與路徑");
        try {
            java.net.URI.create("file:///%xx");
            throw new AssertionError("無效的百分比編碼");
        } catch (IllegalArgumentException expected) {}
        try {
            System.loadLibrary("absent_fixture");
            throw new AssertionError("不存在的原生庫載入成功");
        } catch (UnsatisfiedLinkError expected) {}
        java.util.TreeMap<String, String> headerNames = new java.util.TreeMap<>(String.CASE_INSENSITIVE_ORDER);
        java.util.Set<String> headerKeys=headerNames.keySet();
        headerNames.put("Content-Type","one");
        headerNames.put("content-TYPE","two");
        check(headerNames.size()==1 && "two".equals(headerNames.get("CONTENT-type")) &&
            String.CASE_INSENSITIVE_ORDER.reversed().compare("a","Z")>0, "不分大小寫比較器與反序");
        headerNames.put("Accept",null);
        java.util.Iterator<String> keyOrder=headerKeys.iterator();
        check(headerKeys.size()==2 && headerKeys.contains("ACCEPT") && "Accept".equals(keyOrder.next()),
                "有序對照表的鍵集合反映後續的插入與覆寫");
        keyOrder.remove();
        check(!headerNames.containsKey("accept") && headerKeys.remove("content-type") &&
                headerNames.isEmpty(),"透過鍵集合及走訪器移除鍵");
        headerNames.put("Length","42");
        headerNames.put("First","1");
        headerNames.put("Last","2");
        check(headerKeys.removeAll(java.util.Collections.singleton("Last")) && !headerNames.containsKey("last")
                && headerKeys.retainAll(java.util.Collections.singleton("Length")) && headerNames.size()==1
                && "42".equals(headerNames.get("Length")),"鍵集合批次移除及保留");
        headerNames.clear();
        check(headerKeys.isEmpty(),"清空有序對照表同步鍵集合");
        try { headerKeys.add("test"); throw new AssertionError("不可只插入鍵"); }
        catch (UnsupportedOperationException expected) {}
        int processUid=Process.myUid();
        android.net.TrafficStats.setThreadStatsTag(0x1234);
        android.net.TrafficStats.setThreadStatsUid(processUid+7);
        final int[] childTraffic={0};
        Thread trafficWorker=new Thread(new Runnable(){public void run(){
            childTraffic[0]=android.net.TrafficStats.getThreadStatsUid();
            android.net.TrafficStats.setThreadStatsUid(1234);
        }});
        trafficWorker.start();
        trafficWorker.join();
        check(childTraffic[0]==-1 && android.net.TrafficStats.getThreadStatsUid()==processUid+7 &&
              Process.myUid()==processUid && android.os.Binder.getCallingUid()==processUid,"流量歸屬與程序身分分離");
        android.net.TrafficStats.clearThreadStatsUid();
        check(android.net.TrafficStats.getThreadStatsUid()==-1,"清除流量歸屬");
        check(android.net.TrafficStats.getThreadStatsTag()==0x1234, "執行緒流量標籤");
        android.net.TrafficStats.clearThreadStatsTag();
        check(android.net.TrafficStats.getThreadStatsTag()==-1 && android.net.TrafficStats.getTotalTxBytes()==-1, "清除流量標籤");
        java.net.HttpURLConnection blocked = (java.net.HttpURLConnection) encodedURI.toURL().openConnection();
        check(blocked instanceof javax.net.ssl.HttpsURLConnection, "HTTPS 物件型別");
        blocked.setRequestProperty("Accept", "text/plain");
        blocked.setConnectTimeout(800);
        blocked.setDoOutput(true);
        blocked.getOutputStream().write(65);
        check("text/plain".equals(blocked.getRequestProperty("ACCEPT")) &&
              blocked.getConnectTimeout()==800 && blocked.getRequestMethod().equals("POST"), "離線請求組態");
        try {
            blocked.getResponseCode();
            throw new AssertionError("未授權網域發出了網路請求");
        } catch (java.net.UnknownHostException expected) {}
        blocked.disconnect();
        java.io.ByteArrayOutputStream streamSink=new java.io.ByteArrayOutputStream();
        java.nio.channels.WritableByteChannel outChannel=java.nio.channels.Channels.newChannel(streamSink);
        java.nio.ByteBuffer relay=java.nio.ByteBuffer.allocateDirect(6);
        java.nio.channels.ReadableByteChannel inChannel=java.nio.channels.Channels.newChannel(
                new java.io.ByteArrayInputStream(new byte[]{11,22,33}));
        relay.position(1);
        check(inChannel.read(relay)==3 && relay.position()==4 && inChannel.read(relay)==-1,"讀取串流通道");
        relay.flip();
        relay.position(2);
        check(outChannel.write(relay)==2 && relay.position()==4 && streamSink.toByteArray()[0]==22 &&
              streamSink.toByteArray()[1]==33,"輸出通道起點與長度");
        outChannel.close();
        check(!outChannel.isOpen(),"關閉輸出通道");
        try {
            outChannel.write(relay);
            throw new AssertionError("已關閉的通道不可寫入");
        } catch(java.nio.channels.ClosedChannelException expected) {}
        java.util.StringTokenizer splitWords = new java.util.StringTokenizer("😃甲😃😃乙","😃");
        check(splitWords.countTokens()==2 && splitWords.hasMoreTokens() && splitWords.nextToken().equals("甲")
              && splitWords.countTokens()==1 && splitWords.nextElement().equals("乙")
              && !splitWords.hasMoreTokens(), "分割文字與代理對");
        java.util.StringTokenizer withSep = new java.util.StringTokenizer("a,b/c",",",true);
        check(withSep.nextToken().equals("a") && withSep.nextToken().equals(",") &&
              withSep.nextToken("/").equals("b") && withSep.nextToken().equals("/"), "回傳分隔字元並更換分隔字元");
        android.os.Binder echo=new android.os.Binder() {
            @Override protected boolean onTransact(int code, android.os.Parcel data,
                    android.os.Parcel reply, int flags){
                data.enforceInterface("example.echo");
                reply.writeNoException();
                reply.writeStrongBinder(data.readStrongBinder());
                reply.writeInt(data.readInt()+1);
                return code==7;
            }
        };
        android.os.Parcel messageIn=android.os.Parcel.obtain(),messageOut=android.os.Parcel.obtain();
        messageIn.writeInterfaceToken("example.echo");
        messageIn.writeStrongBinder(echo);
        messageIn.writeInt(123);
        check(echo.transact(7,messageIn,messageOut,0),"本機 Binder 派送");
        messageOut.readException();
        check(messageOut.readStrongBinder()==echo && messageOut.readInt()==124,"本機 Binder 回覆");
        try{
            messageOut.marshall();
            throw new AssertionError("不能匯出 Binder 參照");
        }catch(RuntimeException expected){}
        messageIn.setDataPosition(0);
        try{
            messageIn.enforceInterface("example.invalid");
            throw new AssertionError("介面不符未被拒絕");
        }catch(SecurityException expected){}
        messageOut.setDataPosition(4);
        messageOut.writeInt(1);
        messageOut.setDataPosition(4);
        check(messageOut.readStrongBinder()==null,"覆寫參照即失效");
        messageIn.recycle();
        messageOut.recycle();
        String kmAlgorithm=javax.net.ssl.KeyManagerFactory.getDefaultAlgorithm();
        String tmAlgorithm=javax.net.ssl.TrustManagerFactory.getDefaultAlgorithm();
        check("PKIX".equals(kmAlgorithm) && "PKIX".equals(tmAlgorithm), "Android 預設管理員");
        javax.net.ssl.KeyManagerFactory kmFactory=javax.net.ssl.KeyManagerFactory.getInstance(kmAlgorithm);
        javax.net.ssl.TrustManagerFactory tmFactory=javax.net.ssl.TrustManagerFactory.getInstance(tmAlgorithm);
        try {
            tmFactory.getTrustManagers();
            throw new IllegalStateException("未初始化信任庫");
        } catch(IllegalStateException expected) {check(expected.getMessage().contains("初始化"), "初始化狀態");}
        kmFactory.init(null,null);
        tmFactory.init((java.security.KeyStore)null);
        javax.net.ssl.X509KeyManager km=(javax.net.ssl.X509KeyManager)kmFactory.getKeyManagers()[0];
        check(km.getPrivateKey("missing")==null && km.getClientAliases("RSA",null)==null,"無用戶端身分");
        javax.net.ssl.X509TrustManager tm=(javax.net.ssl.X509TrustManager)tmFactory.getTrustManagers()[0];
        try {
            tm.checkServerTrusted(new java.security.cert.X509Certificate[1],"RSA");
            throw new IllegalStateException("接受空白憑證");
        } catch(java.security.cert.CertificateException expected) {}
        java.net.URL built=new java.net.URL("HTTPS","example.invalid","/path?q=1#frag");
        check("https://example.invalid/path?q=1#frag".equals(built.toString())
            && built.getPort()==-1 && built.getDefaultPort()==443 && "/path?q=1".equals(built.getFile()),
            "由通訊協定與主機建立網址");
        check("https://[::1]:8443/".equals(new java.net.URL("https","::1",8443,"/").toString()),
            "IPv6 網址組合");
        javax.net.ssl.HttpsURLConnection probe=(javax.net.ssl.HttpsURLConnection)new java.net.URL("https://example.invalid/").openConnection();
        javax.net.ssl.SSLSocketFactory pinned=probe.getSSLSocketFactory();
        javax.net.ssl.SSLContext another=javax.net.ssl.SSLContext.getInstance("TLS");
        another.init(null,null,null);
        javax.net.ssl.SSLSocketFactory replacement=another.getSocketFactory();
        javax.net.ssl.HttpsURLConnection.setDefaultSSLSocketFactory(replacement);
        check(probe.getSSLSocketFactory()==pinned && pinned!=replacement && probe.getHostnameVerifier()==javax.net.ssl.HttpsURLConnection.getDefaultHostnameVerifier(),"HTTPS 連線預設值快照");
        javax.net.ssl.HttpsURLConnection.setDefaultSSLSocketFactory(pinned);
        probe.disconnect();
        android.util.ArrayMap<String,Integer> dense=new android.util.ArrayMap<>(2);
        dense.put("k",41);dense.put("key",42);
        int entryIndex=dense.indexOfKey(new String("key"));
        check(entryIndex>=0&&dense.keyAt(entryIndex).equals("key")&&dense.valueAt(entryIndex)==42&&
              dense.setValueAt(entryIndex,44)==42&&dense.get("key")==44&&dense.size()==2,"Android 索引對照表");
        android.util.ArrayMap<String,Integer> denseCopy=new android.util.ArrayMap<>(dense);
        check(dense.equals(denseCopy)&&denseCopy.removeAt(denseCopy.indexOfValue(44))==44&&dense.size()==2,"對照表副本");
        android.util.ArraySet<String> denseSet=new android.util.ArraySet<>();
        denseSet.add("k"); denseSet.add("k");
        check(denseSet.size()==1&&denseSet.removeAt(0).equals("k")&&denseSet.isEmpty(),"Android 索引集合");
        try {
            android.system.Os.prctl(android.system.OsConstants.PR_SET_DUMPABLE,1L,0L,0L,0L);
            throw new AssertionError("不能變更主機的記憶體傾印設定");
        } catch (android.system.ErrnoException denied) {
            check(denied.errno==android.system.OsConstants.EPERM,"程序屬性拒絕代碼");
        }
        java.util.ArrayList<String> capacityCheck=new java.util.ArrayList<>(1);
        capacityCheck.add("first");
        capacityCheck.ensureCapacity(128);
        capacityCheck.ensureCapacity(-1);
        capacityCheck.trimToSize();
        capacityCheck.add("second");
        check(capacityCheck.size()==2&&"first".equals(capacityCheck.get(0)),"動態清單調整容量保留資料");
        try {new java.util.ArrayList<String>(-1);throw new AssertionError("應拒絕負數容量");}
        catch(IllegalArgumentException expected){}
        Object sameItem=new Object();
        java.util.List<Object> copies=java.util.Collections.nCopies(3,sameItem);
        check(copies.size()==3&&copies.get(0)==sameItem&&copies.get(2)==sameItem&&java.util.Collections.nCopies(0,null).isEmpty(),"唯讀清單重複參照");
        try {copies.set(1,null);throw new AssertionError("重複清單不可更改");}
        catch(UnsupportedOperationException expected){}
        try {java.util.Collections.nCopies(-2,null);throw new AssertionError("負重複次數");}
        catch(IllegalArgumentException expected){}
        android.net.Uri directory=android.net.Uri.parse("content://example/table/?key=%2F#f");
        android.net.Uri itemUri=android.content.ContentUris.withAppendedId(directory,Long.MIN_VALUE);
        check(android.content.ContentUris.parseId(itemUri)==Long.MIN_VALUE &&
            "content://example/table/-9223372036854775808?key=%2F#f".equals(itemUri.toString())&&
            android.content.ContentUris.parseId(android.net.Uri.parse("content://example"))==-1,"資料列編號保留原始查詢與片段");
        try{ android.content.ContentUris.parseId(directory);throw new AssertionError("非數字資料列編號");}
        catch(NumberFormatException expected){}
        android.text.TextPaint painted=new android.text.TextPaint();
        android.text.style.ForegroundColorSpan spanInk=new android.text.style.ForegroundColorSpan(0xff4365ab);
        spanInk.updateDrawState(painted);
        new android.text.style.AbsoluteSizeSpan(18,false).updateMeasureState(painted);
        new android.text.style.RelativeSizeSpan(1.5f).updateDrawState(painted);
        new android.text.style.UnderlineSpan().updateDrawState(painted);
        new android.text.style.StrikethroughSpan().updateDrawState(painted);
        check(spanInk.getForegroundColor()==painted.getColor()&&painted.getTextSize()==27&&painted.isUnderlineText()&&painted.isStrikeThruText(),"文字樣式更新畫筆與字級");
        int tid = Process.myTid();
        Process.setThreadPriority(tid, 5);
        check(Process.getThreadPriority(tid) == 5 && Process.getStartUptimeMillis() <= SystemClock.uptimeMillis(),
                "工作階段執行緒優先權及開始時間");
        Process.setThreadPriority(0);
        final CountDownLatch alarm = new CountDownLatch(1);
        ScheduledExecutorService scheduler = Executors.newScheduledThreadPool(1);
        ScheduledFuture<?> cancelled = scheduler.schedule(new Runnable() {
            public void run() { throw new IllegalStateException("已取消的排程仍被執行"); }
        }, 12, TimeUnit.SECONDS);
        check(cancelled.cancel(false) && cancelled.isDone() && cancelled.isCancelled(), "取消排程");
        ScheduledFuture<?> future = scheduler.schedule(new Runnable() {
            public void run() { alarm.countDown(); }
        }, 2, TimeUnit.MILLISECONDS);
        check(alarm.await(2, TimeUnit.SECONDS) && future.isDone() && !future.isCancelled(), "排程未喚醒");
        CountDownLatch twice = new CountDownLatch(2);
        Runnable pulse = new Runnable() {
            public void run() { twice.countDown(); }
        };
        try {
            scheduler.scheduleAtFixedRate(pulse, 0, 0, TimeUnit.MILLISECONDS);
            throw new IllegalStateException("接受了無效週期");
        } catch (IllegalArgumentException expected) {}
        ScheduledFuture<?> repeat = scheduler.scheduleAtFixedRate(pulse, 0, 3, TimeUnit.MILLISECONDS);
        check(twice.await(2, TimeUnit.SECONDS) && !repeat.isDone() && repeat.cancel(false) &&
                !repeat.cancel(false) && repeat.isCancelled(), "固定頻率與取消");
        CountDownLatch delayed = new CountDownLatch(2);
        ScheduledFuture<?> after = scheduler.scheduleWithFixedDelay(new Runnable() {
            public void run() { delayed.countDown(); }
        }, 1, 3, TimeUnit.MILLISECONDS);
        check(delayed.await(2, TimeUnit.SECONDS) && !after.isDone(), "固定延遲重複執行");
        scheduler.shutdown();
        check(after.isCancelled() && scheduler.isTerminated(), "關閉時未取消重複工作");
        ScheduledExecutorService pending = Executors.newSingleThreadScheduledExecutor();
        ScheduledFuture<?> queued = pending.schedule(pulse, 1, TimeUnit.HOURS);
        check(queued.getDelay(TimeUnit.MINUTES)>=58 && queued.getDelay(TimeUnit.SECONDS)<=3600,
            "延遲排程工作與時間單位");
        java.util.List<Runnable> stopped = pending.shutdownNow();
        check(stopped.size() == 1 && stopped.get(0) == queued && pending.shutdownNow().isEmpty()
                && pending.isTerminated(), "立即關閉回傳未執行的工作");
        final CountDownLatch latch = new CountDownLatch(2);
        check(!latch.await(1, TimeUnit.MILLISECONDS), "倒數等待沒有逾時");
        final LinkedBlockingQueue<Runnable> queue = new LinkedBlockingQueue<>(1);
        final ThreadFactory factory = new ThreadFactory() {
            public Thread newThread(Runnable task) { return new Thread(task, "test"); }
        };
        java.util.concurrent.ScheduledThreadPoolExecutor direct =
                new java.util.concurrent.ScheduledThreadPoolExecutor(2, factory);
        check(direct.getThreadFactory() == factory && direct.getCorePoolSize() == 2, "排程池直接建構");
        ThreadPoolExecutor.DiscardPolicy discardScheduled=new ThreadPoolExecutor.DiscardPolicy();
        ThreadPoolExecutor customScheduled=new java.util.concurrent.ScheduledThreadPoolExecutor(1,factory,discardScheduled);
        check(customScheduled.getThreadFactory()==factory && customScheduled.getRejectedExecutionHandler()==discardScheduled,
              "排程池保留工廠及拒絕策略");
        customScheduled.shutdown();
        customScheduled=new java.util.concurrent.ScheduledThreadPoolExecutor(1,discardScheduled);
        check(customScheduled.getRejectedExecutionHandler()==discardScheduled,"排程池使用指定的拒絕策略");
        customScheduled.shutdown();
        check(!direct.getRemoveOnCancelPolicy(), "預設取消政策");
        direct.setRemoveOnCancelPolicy(true);
        ScheduledFuture<?> removed = direct.schedule(pulse, 1, TimeUnit.HOURS);
        check(direct.getRemoveOnCancelPolicy() && removed.cancel(false)
                && direct.shutdownNow().isEmpty(), "已取消的排程應立即移除");
        direct = new java.util.concurrent.ScheduledThreadPoolExecutor(1);
        removed = direct.schedule(pulse, 1, TimeUnit.HOURS);
        check(removed.cancel(false) && direct.shutdownNow().contains(removed), "預設延後移除取消的排程");
        java.util.concurrent.SynchronousQueue<Runnable> handoff = new java.util.concurrent.SynchronousQueue<>(true);
        check(!handoff.offer(pulse) && handoff.poll() == null && handoff.remainingCapacity() == 0, "直接交付佇列");
        ThreadPoolExecutor handoffPool = new ThreadPoolExecutor(0,2,1L,TimeUnit.SECONDS,handoff,factory);
        handoffPool.execute(pulse);
        handoffPool.execute(pulse);
        check(handoffPool.getActiveCount() == 2 && handoff.isEmpty() && handoffPool.shutdownNow().size()==2, "直接派送至兩名工作者");
        java.util.concurrent.ArrayBlockingQueue<Runnable> bounded = new java.util.concurrent.ArrayBlockingQueue<>(1);
        check(bounded.offer(pulse) && !bounded.offer(pulse) && bounded.poll()==pulse, "有界佇列");
        ThreadPoolExecutor pool = new ThreadPoolExecutor(1,1,1L,TimeUnit.SECONDS,queue,factory);
        pool.allowCoreThreadTimeOut(true);
        Runnable tick = new Runnable() {
            public void run() {
                check(Process.myTid() != tid, "執行緒池未派送");
                latch.countDown();
            }
        };
        pool.execute(tick);
        pool.execute(tick);
        check(pool.getThreadFactory() == factory && pool.getQueue() == queue &&
                queue.remainingCapacity() == 0 && !queue.offer(tick) && pool.allowsCoreThreadTimeOut(),
                "工作佇列容量");
        check(pool.getRejectedExecutionHandler() instanceof ThreadPoolExecutor.AbortPolicy,"預設拒絕策略");
        try {pool.execute(tick);throw new AssertionError("已滿佇列仍接受工作");}
        catch(java.util.concurrent.RejectedExecutionException expected) {}
        try {pool.setRejectedExecutionHandler(null);throw new AssertionError("不接受空處理器");}
        catch(NullPointerException expected) {}
        final int[] refused = new int[2];
        final Runnable rebound = new Runnable(){public void run(){refused[1]++;}};
        java.util.concurrent.RejectedExecutionHandler onRejected = new java.util.concurrent.RejectedExecutionHandler(){
            public void rejectedExecution(Runnable r, ThreadPoolExecutor p){
                if (r != rebound || p != pool || Process.myTid() != tid)
                    throw new AssertionError("拒絕處理器的呼叫端或參數錯誤");
                refused[0]++;
            }
        };
        pool.setRejectedExecutionHandler(onRejected);
        pool.execute(rebound);
        check(refused[0]==1 && pool.getRejectedExecutionHandler()==onRejected,"佇列飽和回呼");
        pool.setRejectedExecutionHandler(new ThreadPoolExecutor.CallerRunsPolicy());
        pool.execute(rebound);
        pool.shutdown();
        pool.execute(rebound);
        check(refused[1]==1,"關閉後不可執行被拒絕的工作");
        pool.setRejectedExecutionHandler(onRejected);
        pool.execute(rebound);
        check(refused[0]==2,"關閉後回呼");
        check(!pool.isTerminated() && latch.await(2,TimeUnit.SECONDS) && latch.getCount() == 0 &&
                pool.isTerminated() && queue.isEmpty(), "工作完成時序");
        ThreadPoolExecutor replacementPool=new ThreadPoolExecutor(1,1,1L,TimeUnit.SECONDS,queue,
                new ThreadPoolExecutor.DiscardOldestPolicy());
        replacementPool.execute(tick);
        replacementPool.execute(pulse);
        replacementPool.execute(rebound);
        check(queue.peek()==rebound, "捨棄最舊的排隊工作");
        replacementPool.setRejectedExecutionHandler(new ThreadPoolExecutor.DiscardPolicy());
        replacementPool.execute(tick);
        check(queue.peek()==rebound && refused[1]==1,"捨棄新工作");
        stopped = replacementPool.shutdownNow();
        check(stopped.size()==2 && stopped.get(0)==tick && stopped.get(1)==rebound &&
                replacementPool.isTerminated() && queue.isEmpty(),"回收尚未派送及替換後的工作");
        ThreadPoolExecutor stoppedPool = new ThreadPoolExecutor(1,1,1L,TimeUnit.SECONDS,queue,factory);
        stoppedPool.execute(tick);
        stoppedPool.execute(pulse);
        stopped = stoppedPool.shutdownNow();
        check(stopped.size() == 2 && stopped.get(0) == tick && stopped.get(1) == pulse &&
                stoppedPool.isTerminated() && queue.isEmpty(), "立即關閉待派送工作");
    }
    static void picturePlayback() {
        android.graphics.Picture picture=new android.graphics.Picture();
        check(picture.getWidth()==0 && !picture.requiresHardwareAcceleration(),"初始畫面記錄");
        android.graphics.Canvas record=picture.beginRecording(2,2);
        check(record.getWidth()==2 && record.getHeight()==2,"記錄畫布尺寸");
        record.drawColor(0xff123456);
        try { record.drawPicture(picture); throw new AssertionError("記錄不能重播自己"); }
        catch (RuntimeException expected) {}
        picture.endRecording();
        picture.endRecording();
        android.graphics.Picture original=new android.graphics.Picture(picture);
        picture.beginRecording(1,1).drawColor(0xffabcdef);
        Bitmap output=Bitmap.createBitmap(8,6,Bitmap.Config.ARGB_8888);
        android.graphics.Canvas dest=new android.graphics.Canvas(output);
        dest.translate(1f,1f);
        dest.save();
        dest.clipRect(0,0,3,5);
        dest.drawPicture(original,new android.graphics.RectF(0,0,4,4));
        dest.restore();
        picture.draw(dest);
        check(output.getPixel(0,0)==0 && output.getPixel(1,1)==0xffabcdef
            && output.getPixel(2,2)==0xff123456 && output.getPixel(3,4)==0xff123456
            && output.getPixel(4,3)==0 && original.getWidth()==2 && picture.getHeight()==1,
            "記錄副本、重錄、裁切、縮放及平移");
        output.recycle();
        Bitmap bitmap=Bitmap.createBitmap(8,4,Bitmap.Config.ARGB_8888);
        android.graphics.Canvas c=new android.graphics.Canvas(bitmap);
        android.graphics.Paint p=new android.graphics.Paint();
        p.setAlpha(128);
        int first=c.saveLayer(new android.graphics.RectF(1,0,6,4),p);
        p.setColor(0xffff0000);
        c.drawRect(0,0,4,4,p);
        c.save();
        p.setColor(0xff00ff00);
        c.drawRect(2,0,7,4,p);
        c.restoreToCount(first);
        check(bitmap.getPixel(0,1)==0 && bitmap.getPixel(6,1)==0 &&
            bitmap.getPixel(1,1)==0x80ff0000 && bitmap.getPixel(2,1)==0x8000ff00 &&
            bitmap.getPixel(4,1)==0x8000ff00,"剪裁與整層透明度只合成一次");
        c.save();
        c.scale(2,2,2,1);
        c.rotate(180,2,1);
        android.graphics.Matrix pivot=c.getMatrix();
        float[] fixed={2,1,3,2};
        pivot.mapPoints(fixed);
        check(Math.abs(fixed[0]-2)<0.001f && Math.abs(fixed[1]-1)<0.001f &&
            Math.abs(fixed[2])<0.001f && Math.abs(fixed[3]+1)<0.001f,"以固定中心縮放與旋轉");
        c.restore();
        bitmap.recycle();
    }
    static void graphics(Activity ctx) {
        picturePlayback();
        android.view.autofill.AutofillValue toggle=android.view.autofill.AutofillValue.forToggle(true);
        check(toggle.isToggle() && !toggle.isText() && toggle.getToggleValue() &&
            android.view.autofill.AutofillValue.forList(3).getListValue()==3 &&
            android.view.autofill.AutofillValue.forDate(1234567890123L).getDateValue()==1234567890123L &&
            "文字".contentEquals(android.view.autofill.AutofillValue.forText("文字").getTextValue()),
            "自動填寫資料的型別和內容");
        check("content://media/external/images/media".equals(
                android.provider.MediaStore.Images.Media.EXTERNAL_CONTENT_URI.toString()) &&
            android.provider.MediaStore.Video.Media.INTERNAL_CONTENT_URI.equals(
                android.provider.MediaStore.Video.Media.getContentUri("internal")),"媒體集合位址");
        android.widget.LinearLayout line=new android.widget.LinearLayout(ctx);
        check(line.getOrientation()==android.widget.LinearLayout.HORIZONTAL,"線性容器預設水平");
        line.setOrientation(android.widget.LinearLayout.VERTICAL);
        check(line.getOrientation()==android.widget.LinearLayout.VERTICAL,"線性容器垂直");
        android.graphics.Paint variable=new android.graphics.Paint();
        check(!variable.setFontVariationSettings("'ZZZZ' 123") &&
            variable.getFontVariationSettings()==null,"未支援的字型變化軸不生效");
        if (variable.setFontVariationSettings("'wght' 650"))
            check("'wght' 650".equals(variable.getFontVariationSettings()),"已套用字重設定");
        check(variable.setFontVariationSettings(null) && variable.getFontVariationSettings()==null,
            "清除字型變化軸");
        android.graphics.Paint.FontMetrics fontSize=new android.graphics.Paint.FontMetrics();
        check(new android.graphics.Paint().getFontMetrics(fontSize)>0 && fontSize.ascent<0 &&
            fontSize.descent>=0,"浮點字型度量");
        android.graphics.RectF combined=new android.graphics.RectF();
        combined.union(new android.graphics.RectF(1,2,3,4));
        combined.union(-1.5f,3f,2f,7.1f);
        combined.union(-8,0,-8,4);
        combined.union(5f,1f);
        android.graphics.Rect enclosing=new android.graphics.Rect();
        combined.roundOut(enclosing);
        check(enclosing.left==-2 && enclosing.right==5 && enclosing.top==1 && enclosing.bottom==8,
            "浮點矩形合併及向外取整");
        combined.round(enclosing);
        check(enclosing.left==-1 && enclosing.bottom==7 &&
            combined.setIntersect(combined,new android.graphics.RectF(3,2,6,4)) &&
            combined.left==3 && combined.right==5,"浮點矩形負值捨入與原地交集");
        android.graphics.Path curve=new android.graphics.Path();
        android.graphics.RectF box=new android.graphics.RectF(1,2,3,4);
        curve.moveTo(5,4);
        curve.computeBounds(box,false);
        check(box.left==0 && box.right==0 && box.top==0 && box.bottom==0,"單點路徑");
        curve.quadTo(-7,13,9,2);
        curve.computeBounds(box,true);
        check(box.left==-7 && box.right==9 && box.top==2 && box.bottom==13,"路徑控制點範圍");
        android.graphics.Outline outline=new android.graphics.Outline();
        outline.setPath(curve);
        curve.reset();
        check(!outline.isEmpty() && !outline.getRect(new android.graphics.Rect()) &&
              !outline.canClip() && outline.getRadius()==-1f,"路徑輪廓快照");
        outline.setPath(curve);
        check(outline.isEmpty(),"清空路徑輪廓");
        android.graphics.Path rect=new android.graphics.Path();
        rect.addRect(0,0,5,4,android.graphics.Path.Direction.CW);
        curve.addRect(2,2,8,8,android.graphics.Path.Direction.CCW);
        check(curve.op(rect,android.graphics.Path.Op.INTERSECT),"原地取交集");
        curve.computeBounds(box,false);
        check(box.left==2 && box.top==2 && box.right==5 && box.bottom==4,"交集外框");
        check(curve.op(rect,rect,android.graphics.Path.Op.DIFFERENCE) && curve.isEmpty(),"同一路徑相減");
        WindowInsets.Builder builder = new WindowInsets.Builder();
        WindowInsets original = builder.build();
        WindowInsets changed = builder.setSystemWindowInsets(Insets.of(2,3,4,5)).build();
        check(original.getInsets(WindowInsets.Type.systemBars()) == Insets.NONE &&
                changed.getInsets(WindowInsets.Type.statusBars()).top == 3 &&
                changed.getInsets(WindowInsets.Type.navigationBars()).bottom == 5, "四邊資料快照");
        Paint paint = new Paint();
        for (BlendMode mode : BlendMode.values()) {
            paint.setBlendMode(mode);
            check(paint.getBlendMode() == mode, "混色列舉往返");
        }
        check(BlendMode.values().length==29 && BlendMode.SRC_IN.ordinal()==5, "混色列舉順序");
        paint.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.MULTIPLY));
        check(paint.getBlendMode()==BlendMode.MODULATE, "舊的乘法混色");
        paint.setBlendMode(null);
        BlendModeColorFilter filter=new BlendModeColorFilter(0xff337799, BlendMode.SRC_IN);
        check(filter.getColor()==0xff337799 && filter.getMode()==BlendMode.SRC_IN, "混色濾鏡");
        paint.setColor(0xff112244);
        paint.setColorFilter(filter);
        Bitmap layer=Bitmap.createBitmap(2, 1, Bitmap.Config.ARGB_8888);
        Canvas canvas=new Canvas(layer);
        canvas.drawRect(0,0,2,1,paint);
        paint.setColorFilter(null);
        paint.setBlendMode(BlendMode.CLEAR);
        canvas.drawRect(0,0,1,1,paint);
        check(layer.getPixel(0,0)==0 && layer.getPixel(1,0)==0xff337799, "濾鏡及混色像素");
        Matrix m = new Matrix();
        View v = new View(ctx);
        v.transformMatrixToGlobal(m);
        v.transformMatrixToLocal(m);
        check(m.isIdentity(), "檢視座標系統");
        StrictMode.VmPolicy policy = StrictMode.getVmPolicy();
        StrictMode.VmPolicy.Builder vmBuilder = new StrictMode.VmPolicy.Builder()
            .detectLeakedClosableObjects().detectLeakedSqlLiteObjects().detectActivityLeaks()
            .detectLeakedRegistrationObjects().detectFileUriExposure()
            .detectUntaggedSockets().detectNonSdkApiUsage()
            .setClassInstanceLimit(Activity.class,3).penaltyLog();
        StrictMode.VmPolicy activePolicy=vmBuilder.build();
        StrictMode.setVmPolicy(activePolicy);
        check(StrictMode.getVmPolicy()==activePolicy &&
              new StrictMode.VmPolicy.Builder(activePolicy).build()!=activePolicy,"程序診斷政策快照");
        StrictMode.setVmPolicy(StrictMode.VmPolicy.LAX);
        StrictMode.setVmPolicy(policy);
        byte[] random = new byte[33];
        SecureRandom entropy = new SecureRandom();
        entropy.nextBytes(random);
        float sample = entropy.nextFloat();
        check(sample >= 0.0f && sample < 1.0f && SecureRandom.getSeed(8).length == 8,
                "系統亂數浮點範圍及指定長度");
        check(!Arrays.equals(random,new byte[33]), "亂數陣列");
    }
    static int delivered;
    static void messages() {
        Integer fallback = Integer.valueOf(993);
        check(Integer.getInteger("os.name") == null && Integer.getInteger("missing", -3) == -3 &&
                Integer.getInteger(null, fallback) == fallback &&
                Long.getLong("missing", 0x11223344556677L) == 0x11223344556677L, "系統屬性預設值");
        Handler handler = new Handler(Looper.getMainLooper(), new Handler.Callback() {
            public boolean handleMessage(Message msg) {
                if (msg.what != 3) return false;
                check(delivered == 0, "處理順序");
                delivered = 3;
                return true;
            }
        }) {
            public void handleMessage(Message msg) {
                check(msg.getTarget() == this && msg.what == 9 && delivered == 3, "訊息目的與順序");
                delivered = 9;
            }
        };
        Handler other = new Handler(Looper.getMainLooper());
        check(handler.sendEmptyMessage(3) && handler.sendEmptyMessageDelayed(7, 1000)
                && handler.sendEmptyMessage(9) && handler.hasMessages(7) && !other.hasMessages(9),
                "主佇列與延遲訊息");
        Object tagA = new String("tag"), tagB = new String("tag");
        Runnable removed = new Runnable() { public void run() { throw new AssertionError("已移除"); } };
        other.postAtTime(removed, tagA, android.os.SystemClock.uptimeMillis()+60000);
        other.postDelayed(removed, tagB, 60000);
        other.sendMessage(other.obtainMessage(11, tagA));
        other.sendMessageDelayed(other.obtainMessage(11, tagB), 60000);
        other.removeCallbacksAndMessages(tagA);
        check(other.hasCallbacks(removed) && !other.hasMessages(11, tagA) && other.hasMessages(11, tagB),
                "依識別物件移除立即與延遲工作");
        other.removeCallbacks(removed, tagB);
        check(!other.hasCallbacks(removed) && other.hasMessages(11), "移除指定回呼");
        other.removeMessages(11, tagB);
        other.post(removed);
        other.removeCallbacksAndMessages(null);
        check(!other.hasMessages(11) && !other.hasMessages(0) && handler.hasMessages(3), "只移除單一接收者的工作");
        handler.removeMessages(7);
        other.removeMessages(9);
        check(!handler.hasMessages(7) && handler.hasMessages(9) && delivered == 0, "跨接收者隔離");
    }
    static class Parent<T> {}
    static class Concrete extends Parent<java.util.List<String[]>> {}
    static class Wild extends Parent<java.util.Map<? super Integer,? extends CharSequence>> {}
    static void genericParent() {
        java.lang.reflect.ParameterizedType wild=(java.lang.reflect.ParameterizedType)Wild.class.getGenericSuperclass();
        java.lang.reflect.ParameterizedType map=(java.lang.reflect.ParameterizedType)wild.getActualTypeArguments()[0];
        java.lang.reflect.WildcardType key=(java.lang.reflect.WildcardType)map.getActualTypeArguments()[0];
        java.lang.reflect.WildcardType value=(java.lang.reflect.WildcardType)map.getActualTypeArguments()[1];
        check(key.getLowerBounds()[0]==Integer.class && key.getUpperBounds()[0]==Object.class &&
              value.getUpperBounds()[0]==CharSequence.class && value.getLowerBounds().length==0,"泛型萬用字元上下界");
        java.lang.reflect.ParameterizedType parent =
                (java.lang.reflect.ParameterizedType) Concrete.class.getGenericSuperclass();
        check(Concrete.class.getSuperclass()==Parent.class && parent.getRawType()==Parent.class &&
                parent.getOwnerType()==PlatformChecks.class && Object.class.getSuperclass()==null &&
                java.util.List.class.getGenericSuperclass()==null, "反射父類別與外層類別");
        Class<?>[] implemented = ParcelItem.class.getInterfaces();
        check(implemented.length==1 && implemented[0]==android.os.Parcelable.class
                && int.class.getInterfaces().length==0 && java.util.List.class.getInterfaces()[0]==java.util.Collection.class
                && Arrays.equals(byte[].class.getInterfaces(),new Class<?>[]{Cloneable.class,java.io.Serializable.class}),
                "直接實作介面、陣列與基本型別");
        check(Arrays.equals(java.util.ArrayList.class.getInterfaces(), new Class<?>[]{
                Cloneable.class, java.util.RandomAccess.class, java.io.Serializable.class}),
                "SDK 宣告的直接介面順序");
        implemented[0]=null;
        check(ParcelItem.class.getInterfaces()[0]==android.os.Parcelable.class, "反射介面清單獨立");
        java.lang.reflect.Type[] params = parent.getActualTypeArguments();
        java.lang.reflect.ParameterizedType list = (java.lang.reflect.ParameterizedType)params[0];
        params[0]=null;
        check(parent.getActualTypeArguments()[0]==list && list.getRawType()==java.util.List.class &&
                list.getActualTypeArguments()[0]==String[].class, "巢狀泛型與型別引數快照");
    }
    enum Ordering { FIRST, SECOND, THIRD }
    enum Letter {
        INIT, CUSTOM { public String toString(){return "Custom";} }
    }
    @SuppressWarnings({"rawtypes","unchecked"})
    static final class Ownership extends java.util.concurrent.locks.AbstractOwnableSynchronizer {
        Thread owner(){return getExclusiveOwnerThread();}
        void update(Thread thread){setExclusiveOwnerThread(thread);}
    }
    static final class Source extends java.util.Observable {
        void send(String value){ setChanged(); notifyObservers(value); }
    }
    static void collections() {
        Source changes=new Source();
        final int[] events={0};
        java.util.Observer first=new java.util.Observer(){
            public void update(java.util.Observable observed,Object arg){
                observed.deleteObservers();
                check(!observed.hasChanged() && arg.equals("data"),"派送前清除變更");
                events[0]++;
            }
        };
        changes.addObserver(first);changes.addObserver(first);
        changes.addObserver(new java.util.Observer(){
            public void update(java.util.Observable observed,Object arg){events[0]++;}
        });
        changes.notifyObservers();
        check(events[0]==0 && changes.countObservers()==2,"同一觀察者只登錄一次");
        changes.send("data");
        check(events[0]==2 && changes.countObservers()==0,"通知期間可移除觀察者");
        java.util.HashSet<String> all=new java.util.HashSet<>();
        all.add("a");
        all.add(null);
        check(all.containsAll(java.util.Arrays.asList(null,"a","a")) &&
                all.containsAll(java.util.Collections.emptyList()) &&
                !all.containsAll(java.util.Arrays.asList("a","b")),"集合包含空參照、重複及缺少項目");
        Comparable<Float> negZero=Float.valueOf(-0.0f);
        check(negZero.compareTo(0.0f)<0 && Float.valueOf(Float.NaN).compareTo(Float.POSITIVE_INFINITY)>0,
              "浮點物件比較負零與 NaN");
        check(android.text.TextUtils.equals(new StringBuilder("abc"),"abc") &&
              android.text.TextUtils.equals(null,null) && !android.text.TextUtils.equals("a",null),"字元序列內容比較");
        java.util.LinkedHashSet<String> left=new java.util.LinkedHashSet<>();
        java.util.HashSet<String> right=new java.util.HashSet<>();
        left.add("x"); left.add("y"); right.add("y"); right.add("x");
        check(left.equals(right) && right.equals(left) && !left.equals("xy"),"集合比較忽略順序");
        right.remove("x"); right.add("z");
        check(!left.equals(right),"相同大小但內容不同的集合");
        check(java.util.Arrays.hashCode(new Object[]{"A",null,"B"})==((31+65)*31)*31+66 &&
                java.util.Arrays.hashCode((Object[])null)==0,"物件陣列雜湊");
        final java.util.LinkedHashMap<String,Object> source=new java.util.LinkedHashMap<>();
        source.put("a","one"); source.put("b",null);
        java.util.LinkedHashMap<String,Object> target=new java.util.LinkedHashMap<>();
        target.putAll(new java.util.AbstractMap<String,Object>() {
            @Override public java.util.Set<java.util.Map.Entry<String,Object>> entrySet() {
                return source.entrySet();
            }
        });
        java.util.Map<String,String> single=java.util.Collections.singletonMap("item",null);
        check(single.size()==1 && single.containsKey("item") && single.get("item")==null,"唯讀單項對照表");
        try {single.clear(); throw new IllegalStateException("唯讀單項對照表被清空");}
        catch (UnsupportedOperationException expected) {}
        java.util.LinkedHashMap<String,Object> copy=new java.util.LinkedHashMap<>(target);
        check(java.util.Collections.unmodifiableMap(copy).equals(target) &&
              !java.util.Collections.unmodifiableMap(copy).equals(single),"唯讀對照表內容比較");
        target.put("self",target);
        check(copy.size()==2 && copy.get("a").equals("one"),"對照表複製建構子");
        check(target.toString().equals("{a=one, b=null, self=(this Map)}"),"自訂對照表、空值與循環參照");
        java.util.ArrayList<String> data=new java.util.ArrayList<>();
        data.add("a"); data.add("b"); data.add("c"); data.add("d");
        String[] fixedData={"a","b","c"};
        java.util.List<String> fixedPart=java.util.Arrays.asList(fixedData).subList(1,3).subList(0,1);
        check(fixedPart.size()==1 && fixedPart.set(0,"d").equals("b") && fixedData[1].equals("d") &&
                fixedPart.iterator().next().equals("d"),"固定長度子清單共用來源");
        try { fixedPart.clear(); throw new AssertionError("不得改變陣列長度"); }
        catch(UnsupportedOperationException expected) {}
        java.util.List<String> part=data.subList(1,3);
        part.set(0,"B"); data.set(2,"C");
        check(data.get(1).equals("B") && part.get(1).equals("C"), "子清單與來源共享更新");
        java.util.List<String> inner=part.subList(1,2);
        inner.add(0,"x");
        check(part.size()==3 && data.size()==5 && data.get(2).equals("x") &&
              inner.iterator().next().equals("x") && part.toArray()[2].equals("C"), "巢狀子清單");
        java.util.Collections.reverse(inner);
        check(data.get(2).equals("C") && data.get(3).equals("x"),"部分清單反轉");
        inner.clear();
        check(inner.isEmpty() && part.size()==1 && data.get(2).equals("d"), "更新上層清單長度");
        try {part.subList(0,2); throw new IllegalStateException("子清單超出範圍");}
        catch (IndexOutOfBoundsException expected) {}
        java.util.AbstractQueue<String> bounded=new java.util.AbstractQueue<String>() {
            final java.util.ArrayDeque<String> data=new java.util.ArrayDeque<>();
            public boolean offer(String s){return data.size()<2 && data.offer(s);}
            public String peek(){return data.peek();}
            public String poll(){return data.poll();}
            public int size(){return data.size();}
            public java.util.Iterator<String> iterator(){return data.iterator();}
        };
        check(bounded.add("a") && bounded.add("b") && bounded.element().equals("a"),"抽象佇列加入與查看");
        try {bounded.add("c");throw new AssertionError("已滿佇列");} catch (IllegalStateException expected){}
        check("a".equals(bounded.remove()),"抽象佇列取出");
        bounded.clear();
        try {bounded.element();throw new AssertionError("空佇列");}catch(java.util.NoSuchElementException expected){}
        java.util.EnumSet<Ordering> set=java.util.EnumSet.noneOf(Ordering.class);
        check(set.isEmpty() && set.add(Ordering.THIRD) && set.add(Ordering.FIRST) &&
              !set.add(Ordering.THIRD) && set.iterator().next()==Ordering.FIRST &&
              set.remove(Ordering.THIRD) && set.size()==1, "列舉集合順序與去重");
        java.util.EnumSet<Ordering> subset=java.util.EnumSet.of(Ordering.THIRD,Ordering.FIRST,Ordering.THIRD);
        java.util.EnumSet<Ordering> cloned=subset.clone();
        cloned.remove(Ordering.FIRST);
        check(subset.size()==2 && cloned.size()==1 &&
                java.util.EnumSet.complementOf(subset).contains(Ordering.SECOND) &&
                java.util.EnumSet.copyOf(java.util.Arrays.asList(Ordering.FIRST,Ordering.THIRD)).equals(subset) &&
                java.util.EnumSet.range(Ordering.SECOND,Ordering.THIRD).size()==2 &&
                java.util.EnumSet.allOf(Ordering.class).size()==3 &&
                Ordering.class.getEnumConstants()[2]==Ordering.THIRD,"列舉工廠與反射順序");
        check(set.toString().equals("[FIRST]") && part.toString().equals("[B]"), "列舉及清單文字");
        try {((java.util.Set)set).add("wrong"); throw new IllegalStateException("列舉型別");}
        catch (ClassCastException expected) {}
    }
    static int descend(int n) {
        return n==0 ? 0 : 1+descend(n-1);
    }
    static void exercise(Activity ctx) {
        try {
            context(ctx);
            preferences(ctx);
            workers();
            mapped(ctx);
            graphics(ctx);
            messages();
            android.view.View first=new android.view.View(ctx);
            android.view.View second=new android.view.View(ctx);
            long drawingId=first.getUniqueDrawingId();
            first.setId(431);
            second.setId(431);
            check(first.getUniqueDrawingId()==drawingId && second.getUniqueDrawingId()!=drawingId,"繪圖識別碼");
            check(!android.os.Trace.isEnabled(),"工作階段未啟用追蹤");
            android.os.Trace.beginAsyncSection("load",42);
            android.os.Trace.setCounter("items",1L<<34);
            android.os.Trace.endAsyncSection("load",42);
            check(new android.database.DefaultDatabaseErrorHandler() instanceof android.database.DatabaseErrorHandler, "資料庫錯誤處理器");
            long[] longs=java.util.Arrays.copyOf(new long[]{-1L,0x7f12abcdef987654L},3);
            double[] doubles=java.util.Arrays.copyOfRange(new double[]{1.0,-3.25},1,3);
            check(longs[1]==0x7f12abcdef987654L && longs[2]==0 && doubles[0]==-3.25 && doubles[1]==0,
                  "寬型別陣列回傳參照及補零");
            check(ctx.checkPermission("android.permission.ACCESS_NETWORK_STATE",Process.myPid(),Process.myUid())==
                  PackageManager.PERMISSION_DENIED,"工作階段不授予網路權限");
            android.net.ConnectivityManager net=ctx.getSystemService(android.net.ConnectivityManager.class);
            check(net==ctx.getSystemService(Context.CONNECTIVITY_SERVICE) && net.getActiveNetwork()==null &&
                  net.getActiveNetworkInfo()==null && net.getAllNetworks().length==0,"離線環境");
            android.net.ConnectivityManager.NetworkCallback cb=new android.net.ConnectivityManager.NetworkCallback();
            android.net.NetworkRequest.Builder criteria=new android.net.NetworkRequest.Builder()
                .addTransportType(android.net.NetworkCapabilities.TRANSPORT_WIFI)
                .addCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET);
            android.net.NetworkRequest wifiRequest=criteria.build();
            criteria.removeCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET);
            check(wifiRequest.hasTransport(android.net.NetworkCapabilities.TRANSPORT_WIFI)
                && wifiRequest.hasCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET)
                && !criteria.build().hasCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET),
                "網路條件快照");
            net.registerNetworkCallback(wifiRequest,cb);
            net.unregisterNetworkCallback(cb);
            net.registerDefaultNetworkCallback(cb);
            net.unregisterNetworkCallback(cb);
            try {net.unregisterNetworkCallback(cb); throw new IllegalStateException("重複取消網路回呼");}
            catch (IllegalArgumentException expected) {}
            android.telephony.TelephonyManager phone=ctx.getSystemService(android.telephony.TelephonyManager.class);
            check(phone==ctx.getSystemService(Context.TELEPHONY_SERVICE) &&
                  phone.getPhoneCount()==0 && !phone.isVoiceCapable() && !phone.hasIccCard() &&
                  phone.getNetworkOperator().isEmpty(),"無電信硬體環境");
            check(descend(300)==300, "深層方法返回");
            check(android.os.Build.VERSION.RELEASE.equals("9") && android.os.Build.VERSION.SDK_INT==28,"工作階段 Android 版本");
            check(android.os.Build.UNKNOWN.equals(android.os.Build.SERIAL), "不讀取主機序號");
            genericParent();
            collections();
            XmlChecks.exercise(ctx);
        } catch (Exception ex) {
            throw new IllegalStateException(ex);
        }
    }
}
