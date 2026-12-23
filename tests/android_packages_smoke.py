#!/usr/bin/env python3
"""以暫存金鑰簽署兩個測試套件，驗證跨套件查詢、工作階段隔離和拒絕條件。"""
import argparse
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
from zipfile import ZipFile


def check(cli, sdk, root, online):
    tools = sorted((sdk / "build-tools").glob("*/apksigner"))[-1].parent
    platform = sdk / "platforms/android-36/android.jar"
    java = Path(os.environ["JAVA_HOME"]) / "bin" if "JAVA_HOME" in os.environ else Path(".")

    def run(*args):
        subprocess.run(args, check=True, cwd=root, timeout=45, capture_output=True)

    for alias in ("a", "b"):
        run(java / "keytool", "-genkeypair", "-alias", alias, "-keystore", alias+".p12", "-storetype",
            "PKCS12", "-storepass", "fixture-only", "-keyalg", "RSA", "-keysize", "2048",
            "-validity", "2", "-dname", "CN=Temporary "+alias)

    # 由 OpenJDK 用第二個暫存套件的金鑰簽署，APK 只取得資料、簽章和公開憑證。
    signer = root / "TestSigner.java"
    signer.write_text("""import java.security.*;
import java.nio.file.*;
class TestSigner {
    public static void main(String[] args) throws Exception {
        KeyStore store=KeyStore.getInstance("PKCS12");
        char[] pass="fixture-only".toCharArray();
        try(java.io.InputStream input=Files.newInputStream(Paths.get("b.p12"))){store.load(input,pass);}
        Signature signer=Signature.getInstance("SHA256withRSA");
        signer.initSign((PrivateKey)store.getKey("b",pass));
        signer.update(new byte[]{1,2,3,4});
        try(java.io.DataOutputStream out=new java.io.DataOutputStream(Files.newOutputStream(Paths.get("fixture.sig")))){
            out.write(signer.sign());
            for(int bits:new int[]{256,384}){
                KeyPairGenerator gen=KeyPairGenerator.getInstance("EC");
                gen.initialize(new java.security.spec.ECGenParameterSpec("secp"+bits+"r1"));
                KeyPair pair=gen.generateKeyPair();
                Signature ec=Signature.getInstance("SHA"+bits+"withECDSA");
                ec.initSign(pair.getPrivate());
                ec.update(new byte[]{1,2,3,4});
                for(byte[] part:new byte[][]{pair.getPublic().getEncoded(),ec.sign()}){
                    out.writeInt(part.length);
                    out.write(part);
                }
            }
        }
    }
}""")
    run(java / "java", signer)
    source = root / "Main.java"
    source.write_text("""package org.example.caller;
import android.app.Activity;
import android.content.pm.*;
import android.os.*;
import android.content.*;
import android.view.View;
public class Main extends Activity implements javax.net.ssl.HostnameVerifier {
    private static final String CHANNEL="org.example.ECHO";
    private static IBinder providerCallback;
    public static class ReplyService extends android.app.Service {
        int bound;
        public IBinder onBind(Intent intent) {
            if(System.getProperty(CHANNEL)!=null) throw new AssertionError("服務不可讀取呼叫端的系統屬性");
            System.setProperty(CHANNEL,"service");
            if(++bound!=1 || !CHANNEL.equals(intent.getAction()) || intent.getIntExtra("arg",0)!=51 ||
                     !"org.example.target".equals(getPackageName())) throw new AssertionError("跨套件服務啟動");
            return new Binder(){
                {attachInterface(null,CHANNEL);}
                protected boolean onTransact(int code, Parcel in, Parcel out, int flags) throws RemoteException {
                    if(code!=7) return super.onTransact(code,in,out,flags);
                    in.enforceInterface(CHANNEL);
                    int uid=Binder.getCallingUid();
                    if(uid==android.os.Process.myUid()) throw new AssertionError("Binder 呼叫者未隔離");
                    IBinder pass=in.readStrongBinder();
                    providerCallback=pass;
                    if(!"callback".equals(pass.getInterfaceDescriptor())) throw new AssertionError("回呼介面");
                    Parcel request=Parcel.obtain(), reply=Parcel.obtain();
                    try {
                        request.writeInterfaceToken("callback");
                        request.writeInt(android.os.Process.myUid());
                        request.writeStrongBinder(this);
                        if(!pass.transact(16,request,reply,0)) throw new AssertionError("回呼交易");
                        reply.readException();
                        if(reply.readInt()!=uid || reply.readStrongBinder()!=this ||
                           Binder.getCallingUid()!=uid || !"service".equals(System.getProperty(CHANNEL)))
                            throw new AssertionError("回呼後的交易身分");
                    } finally {request.recycle();reply.recycle();}
                    new Handler(Looper.getMainLooper()).post(new Runnable(){
                        public void run(){
                            Parcel data=Parcel.obtain();
                            try {
                                if(Binder.getCallingUid()!=android.os.Process.myUid())
                                    throw new AssertionError("背景工作繼承了 Binder 呼叫者");
                                data.writeInterfaceToken("later");
                                if(!pass.transact(17,data,null,IBinder.FLAG_ONEWAY))throw new AssertionError("背景回呼失敗");
                            }catch(RemoteException e){throw new IllegalStateException(e);}
                            finally{data.recycle();}
                        }
                    });
                    out.writeNoException();out.writeInt(uid);
                    out.writeInt(in.readInt()+1);out.writeStrongBinder(pass);out.writeStrongBinder(this);
                    android.app.PendingIntent deferred=android.app.PendingIntent.CREATOR.createFromParcel(in);
                    if(deferred.getCreatorUid()!=uid || !"org.example.caller".equals(deferred.getCreatorPackage()))
                        throw new AssertionError("待送意圖建立者被替換");
                    out.writeParcelable(deferred,0);
                    return true;
                }
            };
        }
        public boolean onUnbind(Intent it) {
            Parcel data=Parcel.obtain();
            try {
                data.writeInterfaceToken("disconnect");
                if(!providerCallback.transact(19,data,null,IBinder.FLAG_ONEWAY))
                    throw new AssertionError("解綁期間回呼失敗");
            }catch(RemoteException e){throw new IllegalStateException(e);}
            finally{data.recycle();}
            bound--;
            return false;
        }
        public void onDestroy(){if(bound!=0) throw new AssertionError("未解除繫結");}
    }
    public static class HiddenService extends ReplyService {}
    public static class LockedService extends ReplyService {}
    void serviceTest(boolean code,final View v) {
        final String pkg="org.example.target";
        Intent it=new Intent(CHANNEL).setPackage(pkg).putExtra("arg",51);
        ResolveInfo ri=getPackageManager().resolveService(it,0);
        if(ri==null || !ri.serviceInfo.exported || !pkg.equals(ri.serviceInfo.packageName))
            throw new AssertionError("找不到額外套件服務");
        ServiceConnection cb=new ServiceConnection() {
            public void onServiceDisconnected(ComponentName c) {throw new AssertionError("連線遺失");}
            public void onServiceConnected(ComponentName c,IBinder binder) {
                Parcel in=Parcel.obtain(),out=Parcel.obtain();
                try {
                    if(!pkg.equals(c.getPackageName()) || !CHANNEL.equals(binder.getInterfaceDescriptor())
                            || binder.queryLocalInterface(CHANNEL)!=null) throw new AssertionError("Binder 代理");
                    IBinder.DeathRecipient watcher=new IBinder.DeathRecipient(){
                        @Override public void binderDied(){throw new AssertionError("服務仍在運作");}
                    };
                    binder.linkToDeath(watcher,0);
                    if(!binder.isBinderAlive() || !binder.unlinkToDeath(watcher,0)) throw new AssertionError("Binder 狀態");
                    try { binder.unlinkToDeath(watcher,0); throw new AssertionError("重複取消回呼"); }
                    catch(java.util.NoSuchElementException expected) {}
                    final int[] received={0};
                    Binder token=new Binder(){
                        {attachInterface(null,"callback");}
                        protected boolean onTransact(int event,Parcel data,Parcel reply,int flags)throws RemoteException{
                            if(event==18){
                                data.enforceInterface("provider");
                                if(received[0]!=1 || Binder.getCallingUid()==android.os.Process.myUid() || reply!=null)
                                    throw new AssertionError("提供者回呼者身分");
                                received[0]++;
                                return true;
                            }
                            if(event==19){
                                data.enforceInterface("disconnect");
                                if(received[0]!=2 || reply!=null || Binder.getCallingUid()==android.os.Process.myUid())
                                    throw new AssertionError("解綁回呼身分錯誤");
                                received[0]++;
                                return true;
                            }
                            if(event==17){
                                data.enforceInterface("later");
                                if(received[0]!=3 || reply!=null || Binder.getCallingUid()==android.os.Process.myUid())
                                    throw new AssertionError("背景回呼的順序、身分或回覆錯誤");
                                received[0]++;
                                v.setBackgroundColor(0xff247742);
                                return true;
                            }
                            if(event!=16)return super.onTransact(event,data,reply,flags);
                            data.enforceInterface("callback");
                            if(data.readInt()!=Binder.getCallingUid() || Binder.getCallingUid()==android.os.Process.myUid()
                                    || !"caller".equals(System.getProperty(CHANNEL)) || data.readStrongBinder()!=binder)
                                throw new AssertionError("同步回呼的身分或參照錯誤");
                            received[0]++;
                            reply.writeNoException();reply.writeInt(android.os.Process.myUid());reply.writeStrongBinder(binder);
                            return true;
                        }
                    };
                    in.writeInterfaceToken(CHANNEL);in.writeStrongBinder(token);in.writeInt(40);
                    android.app.PendingIntent deferred=android.app.PendingIntent.getBroadcast(Main.this,19,
                        new Intent("org.example.test.TOKEN"),android.app.PendingIntent.FLAG_IMMUTABLE);
                    deferred.writeToParcel(in,0);
                    int pos=in.dataPosition();
                    if(!binder.transact(7,in,out,0) || pos!=in.dataPosition()) throw new AssertionError("交易游標");
                    out.readException();
                    if(received[0]!=1 || Binder.getCallingUid()!=android.os.Process.myUid() ||
                        out.readInt()!=android.os.Process.myUid() || out.readInt()!=41 ||
                        out.readStrongBinder()!=token || out.readStrongBinder()!=binder) throw new AssertionError("跨套件傳輸");
                    if(deferred!=out.readParcelable(null)) throw new AssertionError("待送意圖往返後失去身分");
                    deferred.cancel();
                    ContentProviderClient provider=getContentResolver().acquireContentProviderClient("org.example.echo");
                    try{
                        if(provider.call("returnViaBinder",null,null)==null || received[0]!=2 ||
                            Binder.getCallingUid()!=android.os.Process.myUid())
                            throw new AssertionError("提供者回傳時未還原身分");
                    }finally{provider.close();}
                    if(!"caller".equals(System.clearProperty(CHANNEL))) throw new AssertionError("呼叫端屬性已污染");
                    v.setBackgroundColor(0xff246842);
                }catch(RemoteException e){throw new IllegalStateException(e);}
                finally {in.recycle();out.recycle();unbindService(this);}
            }
        };
        System.setProperty(CHANNEL,"caller");
        if(bindService(it,cb,BIND_AUTO_CREATE)!=code) throw new AssertionError("套件執行權限");
        it.putExtra("arg",-5);
        if(!code) {unbindService(cb);return;}
        if(checkSelfPermission("org.example.caller.LOCKED")!=PackageManager.PERMISSION_GRANTED)
            throw new AssertionError("沒有取得本機簽章權限");
        for(String name:new String[]{"HiddenService","LockedService"}){
            try{bindService(new Intent().setClassName(pkg,"org.example.caller.Main$"+name),cb,BIND_AUTO_CREATE);
                throw new AssertionError("不應取得未授權的服務");}
            catch(SecurityException expected){}
        }
    }
    static class ChildLoader extends ClassLoader {
        int delegated;
        ChildLoader(ClassLoader parent){super(parent);}
        protected Class<?> loadClass(String name,boolean resolve) throws ClassNotFoundException {
            delegated++;
            return super.loadClass(name,resolve);
        }
    }
    private boolean rejectPeer;
    private int verifications;
    public boolean verify(String host, javax.net.ssl.SSLSession session) {
        try {
            java.security.cert.X509Certificate leaf=(java.security.cert.X509Certificate)session.getPeerCertificates()[0];
            if(!host.equals(session.getPeerHost()) || session.getPeerPort()!=443 || !session.getProtocol().startsWith("TLSv1.") ||
               !session.getCipherSuite().startsWith("TLS_") || leaf.getEncoded().length<100 || leaf.getSubjectAlternativeNames().isEmpty())
                throw new AssertionError("TLS 伺服器資料不完整");
        } catch(java.io.IOException | java.security.cert.CertificateException ex) {
            throw new IllegalStateException(ex);
        }
        verifications++;
        return !rejectPeer && javax.net.ssl.HttpsURLConnection.getDefaultHostnameVerifier().verify(host,session);
    }
    public static class Echo extends android.content.ContentProvider {
        int created, calls;
        public boolean onCreate() { created++;return getContext()!=null; }
        public Bundle call(String method, String arg, Bundle input){
            Bundle reply=new Bundle();
            if("returnViaBinder".equals(method)){
                Parcel data=Parcel.obtain();
                int original=Binder.getCallingUid();
                try{
                    data.writeInterfaceToken("provider");
                    if(!providerCallback.transact(18,data,null,IBinder.FLAG_ONEWAY) || Binder.getCallingUid()!=original)
                        throw new AssertionError("提供者未還原呼叫者身分");
                }catch(RemoteException e){throw new IllegalStateException(e);}
                finally{data.recycle();}
                return reply;
            }
            reply.putString("caller",getCallingPackage());
            reply.putString("owner",getContext().getPackageName());
            int local=android.os.Process.myUid(), caller=android.os.Binder.getCallingUid();
            long token=android.os.Binder.clearCallingIdentity();
            if(android.os.Binder.getCallingUid()!=local)throw new AssertionError("清除呼叫端身分");
            android.os.Binder.restoreCallingIdentity(token);
            if(local==caller || caller!=android.os.Binder.getCallingUid() ||
                local!=getContext().getApplicationInfo().uid ||
                !getContext().getPackageManager().getNameForUid(caller).equals(getCallingPackage()))
                throw new AssertionError("提供者 UID 欄位不正確");
            reply.putInt("uid",local);
            reply.putInt("origin",caller);
            reply.putInt("n", ++calls);
            reply.putInt("created",created);
            reply.putString("payload",method+arg+input.getString("test"));
            android.content.Intent intent=input.getParcelable("intent");
            if(intent==null || !"org.example.QUERY".equals(intent.getAction()) ||
                    intent.getLongExtra("number",0)!=0xf123456789abcdefL)throw new AssertionError("跨套件意圖輸入");
            intent.setClassName(getContext().getPackageName(),"org.example.target.Item");
            intent.addCategory("org.example.CATEGORY").setFlags(0x400);
            intent.setDataAndType(android.net.Uri.fromParts("demo","m/1",null),"text/plain");
            reply.putParcelable("result",intent);
            input.clear();
            return reply;
        }
        public android.database.Cursor query(android.net.Uri u,String[] p,String s,String[] a,String o){
            if ("cancel".equals(a[0])) {
                final Thread waiting=Thread.currentThread();
                final int caller=android.os.Binder.getCallingUid();
                final String from=getCallingPackage();
                final boolean[] completed=new boolean[1];
                new Thread(new Runnable() {
                    public void run(){
                        if(android.os.Binder.getCallingUid()!=android.os.Process.myUid() || getCallingPackage()!=null ||
                            java.util.concurrent.locks.LockSupport.getBlocker(waiting)!=Echo.this)
                            throw new AssertionError("提供者的背景工作沿用錯誤的身分或阻塞物件");
                        completed[0]=true;
                        java.util.concurrent.locks.LockSupport.unpark(waiting);
                    }
                }).start();
                java.util.concurrent.locks.LockSupport.parkNanos(this,500000000L);
                if(!completed[0] || caller!=android.os.Binder.getCallingUid() || !from.equals(getCallingPackage()))
                    throw new AssertionError("巢狀查詢喚醒與呼叫端復原");
            }
            android.database.MatrixCursor c=new android.database.MatrixCursor(new String[]{"key","value","blob"},1);
            try { c.addRow(new Object[]{"short"});throw new AssertionError("缺少欄位"); }
            catch(IllegalArgumentException expected){}
            c.addRow(new Object[]{a[0],0x123456789abcdefL,null});
            c.addRow(java.util.Arrays.asList("item",3.25,new byte[]{9,8}));
            return c;
        }
        public android.os.ParcelFileDescriptor openFile(android.net.Uri uri,String mode) throws java.io.FileNotFoundException {
            if(!"r".equals(mode) || !"/data".equals(uri.getPath()))throw new java.io.FileNotFoundException();
            try {
                java.io.File f=new java.io.File(getContext().getCacheDir(),"private.dat");
                java.io.FileOutputStream out=new java.io.FileOutputStream(f);
                out.write(new byte[]{8,9,10});out.close();
                java.io.FileInputStream source=new java.io.FileInputStream(f);
                android.os.ParcelFileDescriptor p=android.os.ParcelFileDescriptor.dup(source.getFD());
                if(source.read()!=8)throw new AssertionError("描述符來源");
                source.close();
                f.delete();
                android.os.ParcelFileDescriptor copy=p.dup();
                p.close();
                try {p.dup();throw new AssertionError("已關閉的提供者描述符仍可複製");}
                catch(java.io.IOException expected) {}
                return copy;
            }catch(java.io.IOException ex){ throw new java.io.FileNotFoundException(); }
        }
        public String getType(android.net.Uri u){return null;}
        public android.net.Uri insert(android.net.Uri u,android.content.ContentValues v){return null;}
        public int delete(android.net.Uri u,String s,String[] a){return 0;}
        public int update(android.net.Uri u,android.content.ContentValues v,String s,String[] a){return 0;}
    }
    public static final class Private extends Echo {}
    public static final class Restricted extends Echo {}
    void providers(boolean code){
        android.content.ContentResolver r=getContentResolver();
        android.content.ContentProviderClient first=r.acquireContentProviderClient("org.example.echo");
        if(!code){
            if(first!=null)throw new AssertionError("只允許讀取套件資訊");
            return;
        }
        try {
            android.content.ContentProviderClient other=r.acquireUnstableContentProviderClient(
                android.net.Uri.parse("content://org.example.alias/data"));
            Bundle input=new Bundle();input.putString("test","c");
            android.content.Intent original=new android.content.Intent("org.example.QUERY")
                    .putExtra("number",0xf123456789abcdefL);
            input.putParcelable("intent",original);
            Bundle result=first.call("a","b",input);
            android.content.Intent returned=result.getParcelable("result");
            if(returned==null || returned==original || original.getComponent()!=null ||
                    !"org.example.target.Item".equals(returned.getComponent().getClassName()) ||
                    !"org.example.target".equals(returned.getComponent().getPackageName()) ||
                    !returned.hasCategory("org.example.CATEGORY") || returned.getFlags()!=0x400 ||
                    !"m/1".equals(returned.getData().getSchemeSpecificPart()) ||
                    !"text/plain".equals(returned.getType()) ||
                    returned.getLongExtra("number",0)!=0xf123456789abcdefL)
                throw new AssertionError("跨套件意圖回傳和隔離");
            if(!getPackageName().equals(result.getString("caller")) || !"c".equals(input.getString("test")) ||
                result.getInt("origin")!=android.os.Process.myUid() ||
                !"org.example.target".equals(getPackageManager().getNameForUid(result.getInt("uid"))) ||
                !"org.example.target".equals(result.getString("owner")) ||
                !"abc".equals(result.getString("payload")) || result.getInt("created")!=1 ||
                result.getInt("n")!=1 || !first.release() || first.release() ||
                other.call("d","e",input).getInt("n")!=2)
                throw new AssertionError("提供者初始化、呼叫或釋放");
            android.database.Cursor resultRows=other.query(android.net.Uri.parse("content://org.example.alias/data"),
                    null,null,new String[]{"test"},null);
            if(resultRows.getCount()!=2 || !"value".equals(resultRows.getColumnNames()[1]) ||
               !resultRows.moveToFirst() || !"test".equals(resultRows.getString(0)) ||
               resultRows.getLong(1)!=0x123456789abcdefL || !resultRows.isNull(2) ||
               !resultRows.moveToNext() || resultRows.getDouble(1)!=3.25 || resultRows.getBlob(2)[1]!=8 ||
               resultRows.moveToNext())throw new AssertionError("跨套件資料列");
            resultRows.close();
            android.net.Uri uri=android.net.Uri.parse("content://org.example.alias/data");
            if(r.call(uri,"a","b",input).getInt("n")!=3 ||
                    r.call("org.example.echo","a","b",input).getInt("n")!=4 ||
                    !"c".equals(input.getString("test"))) throw new AssertionError("解析器呼叫及傳輸隔離");
            try {r.call(uri,null,null,null);throw new AssertionError("缺少方法仍可呼叫");}
            catch(NullPointerException expected){}
            for(String invalid:new String[]{"content://example.missing","https://org.example.echo"}) {
                try {r.call(android.net.Uri.parse(invalid),"method",null,null);throw new AssertionError("錯誤的提供者");}
                catch(IllegalArgumentException expected){}
            }
            android.os.CancellationSignal signal=new android.os.CancellationSignal();
            android.database.Cursor cancellable=other.query(uri,null,null,new String[]{"cancel"},null,signal);
            if(!cancellable.moveToFirst() || !"cancel".equals(cancellable.getString(0))) throw new AssertionError("可取消查詢");
            cancellable.close();
            signal.cancel();
            try {other.query(uri,null,null,null,null,signal);throw new AssertionError("已取消的查詢不應進入提供者");}
            catch(android.os.OperationCanceledException expected){}
            try {
                try {other.openFile(uri,"rw");throw new AssertionError("錯誤的描述符模式");}
                catch(SecurityException expected){}
                try {other.openFile(android.net.Uri.parse("content://outside/data"),"r");throw new AssertionError("錯誤提供者");}
                catch(SecurityException expected){}
                try {other.openFile(android.net.Uri.parse("content://org.example.alias/missing"),"r");throw new AssertionError("缺少檔案");}
                catch(java.io.FileNotFoundException expected){}
                try {r.openFileDescriptor(uri,"r",signal);throw new AssertionError("已取消的開檔");}
                catch(android.os.OperationCanceledException expected){}
                try {r.openFileDescriptor(uri,"rw");throw new AssertionError("不可寫入其他提供者");}
                catch(SecurityException expected){}
                try(android.os.ParcelFileDescriptor viaResolver=r.openFileDescriptor(uri,"r",null)){
                    if(viaResolver==null||viaResolver.getStatSize()!=3)throw new AssertionError("解析器唯讀描述符");
                }
                android.os.ParcelFileDescriptor read=other.openFile(uri,"r");
                java.io.FileDescriptor descriptor=read.getFileDescriptor();
                java.io.FileInputStream fromProvider=new java.io.FileInputStream(descriptor);
                if(!descriptor.valid() || read.getStatSize()!=3 || fromProvider.read()!=9 ||
                        fromProvider.getChannel().size()!=3 || fromProvider.read()!=10 || fromProvider.read()!=-1)
                    throw new AssertionError("唯讀描述符位置或內容不符");
                fromProvider.close();read.close();
                if(descriptor.valid())throw new AssertionError("描述符未關閉");
                try { android.os.ParcelFileDescriptor.dup(descriptor);throw new AssertionError("複製已關閉的描述符");}
                catch(java.io.IOException expected){}
            }catch(java.io.IOException ex){throw new AssertionError(ex);}
            other.close();
            for(String key:new String[]{"org.example.private","org.example.restricted"}){
                try {
                    r.acquireContentProviderClient(key);
                    throw new AssertionError("提供者權限未檢查");
                } catch (SecurityException expected){}
            }
        } catch(android.os.RemoteException e){throw new IllegalStateException(e);}
    }
    static int times;
    public static int increment(){return ++times;}
    boolean externalCode(String target) throws PackageManager.NameNotFoundException{
        android.content.Context remote;
        try {
            remote=createPackageContext(target,CONTEXT_INCLUDE_CODE|CONTEXT_IGNORE_SECURITY);
        } catch (PackageManager.NameNotFoundException unavailable){return false;}
        try {
            createPackageContext(target,CONTEXT_INCLUDE_CODE);
            throw new AssertionError("簽章不同不可直接包含程式碼");
        } catch (SecurityException expected){}
        try {
            ClassLoader loader=remote.getClassLoader();
            Thread current=Thread.currentThread();
            ClassLoader saved=current.getContextClassLoader();
            Class<?> copy;
            try {
                current.setContextClassLoader(loader);
                Thread child=new Thread();
                if(child.getContextClassLoader()!=loader)throw new AssertionError("子執行緒沒有繼承載入器");
                copy=current.getContextClassLoader().loadClass("org.example.caller.Main");
            } finally { current.setContextClassLoader(saved); }
            if(current.getContextClassLoader()!=saved)throw new AssertionError("未還原執行緒載入器");
            ChildLoader custom=new ChildLoader(loader);
            if(custom.getParent()!=loader || Class.forName(Main.class.getName(),false,custom)!=copy ||
                    custom.delegated==0 || new ChildLoader(getClassLoader()).loadClass(Main.class.getName())!=Main.class)
                throw new AssertionError("載入器委派與同名類別隔離");
            ChildLoader boot=new ChildLoader(null);
            if(boot.loadClass("java.lang.String")!=String.class)throw new AssertionError("平台類別查找");
            try { boot.loadClass(Main.class.getName());throw new AssertionError("平台載入器看見應用程式"); }
            catch(ClassNotFoundException expected){}
            if (android.system.Os.getuid()!=android.os.Process.myUid() ||
                remote.getApplicationInfo().uid==android.system.Os.getuid() ||
                !getPackageManager().getPackagesForUid(android.system.Os.getuid())[0].equals(getPackageName()) ||
                !getPackageManager().getNameForUid(remote.getApplicationInfo().uid).equals(target) ||
                !remote.getPackageName().equals(target) || loader==getClassLoader() ||
                !remote.getPackageCodePath().equals(remote.getApplicationInfo().sourceDir) ||
                !remote.getPackageResourcePath().equals(remote.getApplicationInfo().publicSourceDir) ||
                remote.getPackageCodePath().equals(getPackageCodePath()) ||
                copy==Main.class || copy.getClassLoader()!=loader ||
                !copy.getName().equals(Main.class.getName()) ||
                !copy.getPackage().getName().equals(Main.class.getPackage().getName()) ||
                copy.getPackage()==Main.class.getPackage() ||
                !copy.getCanonicalName().equals(Main.class.getCanonicalName()) ||
                increment()!=1 || ((Integer)copy.getMethod("increment").invoke(null))!=1 ||
                increment()!=2 || ((Integer)copy.getMethod("increment").invoke(null))!=2)
                throw new AssertionError("類別或靜態欄位沒有隔離");
        } catch (ReflectiveOperationException e){throw new IllegalStateException(e);}
        return true;
    }
    public static class BridgeProvider extends java.security.Provider {
        public BridgeProvider(){
            super("Fixture",1.0,"測試用金鑰與驗簽服務");
            put("KeyFactory.EC",BridgeFactory.class.getName());
            put("Signature.SHA256withECDSA",BridgeVerifier.class.getName());
        }
    }
    public static class BridgeFactory extends java.security.KeyFactorySpi {
        static int calls;
        protected java.security.PublicKey engineGeneratePublic(java.security.spec.KeySpec spec)
                throws java.security.spec.InvalidKeySpecException {
            calls++;
            try{return java.security.KeyFactory.getInstance("EC").generatePublic(spec);}
            catch(java.security.NoSuchAlgorithmException ex){throw new AssertionError(ex);}
        }
        protected java.security.PrivateKey engineGeneratePrivate(java.security.spec.KeySpec spec){throw new AssertionError();}
        protected <T extends java.security.spec.KeySpec> T engineGetKeySpec(java.security.Key key,Class<T> type){
            throw new AssertionError();
        }
        protected java.security.Key engineTranslateKey(java.security.Key key){throw new AssertionError();}
    }
    public static class BridgeVerifier extends java.security.SignatureSpi {
        static int calls;
        final java.security.Signature delegate;
        public BridgeVerifier() throws Exception {
            delegate=java.security.Signature.getInstance("SHA256withECDSA");
        }
        protected void engineInitVerify(java.security.PublicKey key) throws java.security.InvalidKeyException {
            delegate.initVerify(key);
        }
        protected void engineUpdate(byte b) throws java.security.SignatureException {delegate.update(b);}
        protected void engineUpdate(byte[] b,int off,int len) throws java.security.SignatureException {
            delegate.update(b,off,len);
        }
        protected boolean engineVerify(byte[] buf) throws java.security.SignatureException {
            calls++;
            return delegate.verify(buf);
        }
        protected void engineInitSign(java.security.PrivateKey key){throw new AssertionError();}
        protected byte[] engineSign(){throw new AssertionError();}
        protected void engineSetParameter(String n,Object v){throw new AssertionError();}
        protected Object engineGetParameter(String n){throw new AssertionError();}
    }
    private void checkCertificate(byte[] raw) {
        try {
            java.security.cert.CertificateFactory factory=java.security.cert.CertificateFactory.getInstance("X.509");
            java.io.ByteArrayInputStream stream=new java.io.ByteArrayInputStream(java.util.Arrays.copyOf(raw,raw.length+2));
            java.security.cert.X509Certificate cert=(java.security.cert.X509Certificate)factory.generateCertificate(stream);
            if(stream.available()!=2 || !java.util.Arrays.equals(raw,cert.getEncoded()))
                throw new AssertionError("單一憑證串流長度");
            byte[] key=cert.getPublicKey().getEncoded();
            java.security.spec.X509EncodedKeySpec spec=new java.security.spec.X509EncodedKeySpec(key);
            key[0]^=1;
            java.security.PublicKey restored=java.security.KeyFactory.getInstance("RSA").generatePublic(spec);
            if(!"X.509".equals(restored.getFormat()) || !"RSA".equals(restored.getAlgorithm()) ||
               !java.util.Arrays.equals(restored.getEncoded(),cert.getPublicKey().getEncoded()))
                throw new AssertionError("X.509 公開金鑰格式");
            byte[] signature=new byte[256];
            try(java.io.DataInputStream src=new java.io.DataInputStream(getAssets().open("fixture.sig"))){
                src.readFully(signature);
                for(int bits:new int[]{256,384}){
                    byte[] encoded=new byte[src.readInt()];
                    src.readFully(encoded);
                    byte[] sig=new byte[src.readInt()];
                    src.readFully(sig);
                    java.security.PublicKey ec=java.security.KeyFactory.getInstance("EC").generatePublic(
                        new java.security.spec.X509EncodedKeySpec(encoded));
                    java.security.Signature check=java.security.Signature.getInstance("SHA"+bits+"withECDSA");
                    check.initVerify(ec);
                    check.update(new byte[]{1,2,3,4});
                    if(!check.verify(sig))throw new AssertionError("OpenJDK EC 簽章");
                    check.update(new byte[]{1,2,3,5});
                    if(check.verify(sig))throw new AssertionError("接受變更內容的 EC 簽章");
                    if(bits==256){
                        BridgeProvider provider=new BridgeProvider();
                        try{java.security.Signature.getInstance("SHA384withECDSA",provider);
                            throw new AssertionError("不得替換指定的驗簽服務");}
                        catch(java.security.NoSuchAlgorithmException expected){}
                        try{java.security.KeyFactory.getInstance("EC","Missing");
                            throw new AssertionError("不得替換指定的金鑰服務");}
                        catch(java.security.NoSuchProviderException expected){}
                        java.security.KeyFactory via=java.security.KeyFactory.getInstance("EC",provider);
                        java.security.PublicKey other=via.generatePublic(new java.security.spec.X509EncodedKeySpec(encoded));
                        java.security.Signature verify=java.security.Signature.getInstance("SHA256withECDSA",provider);
                        verify.initVerify(other);
                        int count=BridgeVerifier.calls;
                        verify.update(new byte[]{1,2,3,4});
                        if(!verify.verify(sig))throw new AssertionError("提供者驗簽失敗");
                        verify.update(new byte[]{1,2,3,5});
                        if(verify.verify(sig)||BridgeVerifier.calls!=count+2||BridgeFactory.calls==0||
                            via.getProvider()!=provider||verify.getProvider()!=provider)
                            throw new AssertionError("驗簽提供者與呼叫次數");
                    }
                    sig[sig.length-1]^=1;
                    check.update(new byte[]{1,2,3,4});
                    if(check.verify(sig))throw new AssertionError("接受已變更的 EC 簽章");
                }
            }
            java.security.Signature verifier=java.security.Signature.getInstance("SHA256withRSA");
            try {verifier.verify(signature);throw new AssertionError("必須先提供公鑰");}
            catch(java.security.SignatureException expected){}
            verifier.initVerify(restored);
            java.nio.ByteBuffer chunk=java.nio.ByteBuffer.wrap(new byte[]{0,1,2,3,4,5},1,4);
            verifier.update(chunk);
            if(chunk.remaining()!=0 || !verifier.verify(signature))throw new AssertionError("OpenJDK 簽章");
            verifier.update(new byte[]{1,2,3,5});
            if(verifier.verify(signature))throw new AssertionError("接受變更內容");
            signature[0]^=1;
            verifier.update(new byte[]{1,2,3,4});
            if(verifier.verify(signature))throw new AssertionError("接受變更簽章");
            raw[0]^=1;
            try {factory.generateCertificate(new java.io.ByteArrayInputStream(raw));
                throw new AssertionError("不應接受錯誤的 DER 標頭");}
            catch(java.security.cert.CertificateException expected){}
        } catch (java.security.GeneralSecurityException | java.io.IOException e){throw new IllegalStateException(e);}
    }
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        View v=new View(this);
        PackageManager pm=getPackageManager();
        PackageInstaller installer=pm.getPackageInstaller();
        if(!installer.getAllSessions().isEmpty() || !installer.getMySessions().isEmpty() ||
                installer.getSessionInfo(1)!=null)throw new AssertionError("唯讀套件出現安裝工作");
        if(pm.getInstallerPackageName(getPackageName())!=null)throw new AssertionError("本機套件沒有安裝者");
        try{
            pm.getInstallerPackageName("org.example.unknown");
            throw new AssertionError("未知套件沒有拋出例外");
        }catch(IllegalArgumentException expected){}
        int flags=PackageManager.GET_SIGNATURES|PackageManager.GET_SIGNING_CERTIFICATES
                |PackageManager.MATCH_UNINSTALLED_PACKAGES;
        try {
            PackageInfo other=pm.getPackageInfo("org.example.target", flags);
            PackageInfo self=pm.getPackageInfo(getPackageName(), flags);
            if(pm.getInstallerPackageName(other.packageName)!=null)throw new AssertionError("額外匯入套件沒有安裝者");
            if(pm.checkSignatures(self.packageName,self.packageName)!=PackageManager.SIGNATURE_MATCH ||
                pm.checkSignatures(other.applicationInfo.uid,other.applicationInfo.uid)!=PackageManager.SIGNATURE_MATCH ||
                pm.checkSignatures(self.packageName,other.packageName)!=PackageManager.SIGNATURE_NO_MATCH ||
                pm.checkSignatures(other.applicationInfo.uid,self.applicationInfo.uid)!=PackageManager.SIGNATURE_NO_MATCH ||
                pm.checkSignatures(self.packageName,"org.example.unknown")!=PackageManager.SIGNATURE_UNKNOWN_PACKAGE ||
                pm.checkSignatures(-1,-1)!=PackageManager.SIGNATURE_UNKNOWN_PACKAGE)
                throw new AssertionError("依套件或 UID 核對簽章出錯");
            Signature s=other.signatures[0];
            checkCertificate(s.toByteArray());
            byte[] copy=s.toByteArray();
            copy[0]^=1;
            if (other.versionCode!=43 || !other.applicationInfo.enabled ||
                    other.getLongVersionCode()!=43 || other.applicationInfo.uid==self.applicationInfo.uid ||
                    !other.packageName.equals("org.example.target") || s.toByteArray()[0]==copy[0] ||
                    s.equals(self.signatures[0]) || other.signingInfo.hasMultipleSigners() ||
                    other.signingInfo.hasPastSigningCertificates() ||
                    !other.signingInfo.getApkContentsSigners()[0].equals(s) ||
                    !other.signingInfo.getSigningCertificateHistory()[0].equals(s) ||
                    !s.equals(new Signature(s.toByteArray())) ||
                    s.hashCode()!=new Signature(s.toByteArray()).hashCode() ||
                    pm.getPackageInfo(other.packageName,0).signatures!=null)
                throw new AssertionError("套件身分或憑證錯誤");
            android.content.res.Resources own=pm.getResourcesForApplication(getPackageName());
            android.content.res.Resources remote=pm.getResourcesForApplication(other.applicationInfo);
            int key=own.getIdentifier("origin","string",getPackageName());
            if(key==0 || key!=remote.getIdentifier("origin","string",other.packageName)
                    || !"caller".equals(own.getString(key)) || !"target".equals(remote.getString(key))
                    || !"target".equals(pm.getResourcesForApplication(other.packageName).getString(key))
                    || !"caller".equals(getString(key)))
                throw new AssertionError("同編號資源沒有隔離");
            boolean enabled=externalCode(other.packageName);
            providers(enabled);
            v.setBackgroundColor(0xff246842);
            serviceTest(enabled,v);
        } catch (PackageManager.NameNotFoundException missing) {
            v.setBackgroundColor(0xff113355);
        }
        if (checkSelfPermission("android.permission.INTERNET")==PackageManager.PERMISSION_GRANTED) {
            try {
                try {
                    new java.net.URL("https://127.0.0.1/").openStream();
                    throw new AssertionError("未授權網址不應通過");
                } catch(java.net.UnknownHostException expected) {}
                android.net.ConnectivityManager net=(android.net.ConnectivityManager)getSystemService("connectivity");
                android.net.Network current=net.getActiveNetwork();
                android.net.NetworkInfo ni=net.getActiveNetworkInfo();
                if(current==null || !ni.isConnected() || ni.getState()!=android.net.NetworkInfo.State.CONNECTED ||
                   !net.getNetworkCapabilities(current).hasCapability(12) ||
                   net.getNetworkCapabilities(current).hasCapability(16) || net.getAllNetworks().length!=1 ||
                   current.getNetworkHandle()==0 || current!=android.net.Network.fromNetworkHandle(current.getNetworkHandle()))
                    throw new AssertionError("授權網路狀態不符");
                java.net.HttpURLConnection connection = (java.net.HttpURLConnection)
                    current.openConnection(new java.net.URL("https://www.youtube.com/robots.txt"));
                ((javax.net.ssl.HttpsURLConnection)connection).setHostnameVerifier(this);
                connection.setRequestMethod("GET");
                connection.setInstanceFollowRedirects(false);
                if(connection.getResponseCode()!=200 || connection.getInputStream().read()==-1 ||
                   connection.getHeaderFields().isEmpty() || connection.getHeaderField("content-type")==null)
                    throw new AssertionError("公開 HTTPS 文件無效");
                connection.disconnect();
                rejectPeer=true;
                javax.net.ssl.HttpsURLConnection denied=(javax.net.ssl.HttpsURLConnection)
                    current.openConnection(new java.net.URL("https://www.youtube.com/robots.txt"));
                denied.setHostnameVerifier(this);
                try {
                    denied.connect();
                    throw new AssertionError("驗證器拒絕後仍然傳送了請求");
                } catch(javax.net.ssl.SSLPeerUnverifiedException expected) {}
                if(verifications!=2)throw new AssertionError("缺少主機名稱驗證");
                denied.disconnect();
            } catch(java.io.IOException e) {
                throw new IllegalStateException(e);
            }
        }
        setContentView(v);
    }
}""", encoding="utf-8")
    run(java / "javac", "--release", "8", "-encoding", "UTF-8", "-classpath", platform,
        "-d", root, source)
    run(tools / "d8", "--min-api", "28", "--lib", platform, "--output", root,
        *sorted((root / "org/example/caller").glob("Main*.class")))

    def make(name, alias, split=False, net=False):
        permission=('<uses-permission android:name="android.permission.INTERNET"/>'
                    '<uses-permission android:name="android.permission.ACCESS_NETWORK_STATE"/>') if net else ""
        if name == "caller":
            permission += ('<permission android:name="org.example.caller.LOCKED" android:protectionLevel="signature"/>'
                           '<uses-permission android:name="org.example.caller.LOCKED"/>')
        extra = ' split="config.en"' if split else ''
        component = ('<activity android:name=".Main"><intent-filter>'
                     '<action android:name="android.intent.action.MAIN"/>'
                     '<category android:name="android.intent.category.LAUNCHER"/>'
                     '</intent-filter></activity>') if name == "caller" else ''
        if name == "target" and not split:
            component += ('<service android:name="org.example.caller.Main$ReplyService" android:exported="true">'
                          '<intent-filter><action android:name="org.example.ECHO"/></intent-filter></service>'
                          '<service android:name="org.example.caller.Main$HiddenService" android:exported="false"/>'
                          '<service android:name="org.example.caller.Main$LockedService" android:exported="true" '
                          'android:permission="org.example.caller.LOCKED"/>')
            for kind, hosts, access in [
                ("Echo","org.example.echo;org.example.alias",'android:exported="true"'),
                ("Private","org.example.private",'android:exported="false"'),
                ("Restricted","org.example.restricted",'android:exported="true" android:permission="org.example.RESTRICTED"')]:
                component += (f'<provider android:name="org.example.caller.Main${kind}" '
                              f'android:authorities="{hosts}" {access}/>')
        xml = root / "AndroidManifest.xml"
        xml.write_text(f'<manifest xmlns:android="http://schemas.android.com/apk/res/android" '
                       f'package="org.example.{name}" android:versionCode="43"{extra}>'
                       f'<uses-sdk android:minSdkVersion="23" android:targetSdkVersion="28"/>'
                       f'{permission}<application>{component}</application></manifest>')
        path = root / (name+alias+str(split)+str(net)+".apk")
        resources=root/"res"
        (resources/"values").mkdir(parents=True,exist_ok=True)
        (resources/"values"/"strings.xml").write_text(
            f'<resources><string name="origin">{name}</string></resources>',encoding="utf-8")
        params=[] if split else ["-S",resources]
        run(tools / "aapt", "package", "-M", xml, "-I", platform, *params, "-F", path)
        if not split:
            with ZipFile(path, "a") as apk:
                apk.write(root / "classes.dex", "classes.dex")
                if name=="caller":
                    apk.write(root / "fixture.sig","assets/fixture.sig")
        if alias:
            run(tools / "apksigner", "sign", "--ks", alias+".p12", "--ks-pass", "pass:fixture-only", path)
        return path

    caller = make("caller", "a")
    target = make("target", "b")
    unsigned = make("target", "")

    def bundle(alias):
        path = root / (alias+".xapk")
        items = [{"file": "main.apk", "id": "base"}, {"file": "en.apk", "id": "config.en"}]
        with ZipFile(path, "w") as package:
            package.write(target, "main.apk")
            package.write(make("target", alias, True), "en.apk")
            package.writestr("manifest.json", json.dumps(dict(package_name="org.example.target",
                                                              version_code=43, split_apks=items)))
        return path

    def launch(*packages, error="", host="", app=caller, code=False):
        args = [cli, "--android", "--direct", app, "--verify-sdk", tools]
        for item in packages:
            args += ["--with-code-apk" if code else "--with-apk", item]
        if host:
            args += ["--https-host", host]
        if code:
            args += ["--next-frame", "--wait-ms", "20"]
        result = subprocess.run([*args, "--json"], capture_output=True, timeout=45)
        data = json.loads(result.stdout)
        if error:
            assert result.returncode and error in data.get("error", "") and not data.get("executed"), data
        else:
            assert result.returncode == 0, data.get("error")
            assert data["verified_packages"] == (["org.example.caller", "org.example.target"]
                                                  if packages else ["org.example.caller"])
            assert data["frames"][0]["center"] == ([36,104,66] if packages else [17,51,85])
            if code:
                assert data["frames"][1]["center"] == [36,119,66]
                assert data["waited_frames"] > 0 and data["frames"][-1]["center"] == [36,119,66]
            assert data["remote_binder"]==dict(bindings=int(code),sent=int(code),received=4*int(code))
            assert data["loaded_code_packages"]==(["org.example.target"] if code else [])

            report=data["https"]
            if host:
                assert report["enabled"] and report["attempted"] == 1 and report["rejected"]==1, report
                assert report["responses"]=={"200":1} and report["received_bytes"]>0, report
                assert len(report["exchanges"])==1 and report["exchanges"][0]["host"]==host
                assert report["exchanges"][0]["bytes"]==report["received_bytes"]
                assert "robots.txt" not in str(report)
                print("公開 HTTPS 文件讀取與未授權位址拒絕通過",report)
            else:
                assert not report["enabled"] and not report["attempted"], report

    net_app=make("caller","a",net=True)
    if online:
        launch(host="www.youtube.com",app=net_app)
        return
    # 沒有桌面入口的服務套件只建立 Application，不建立 Activity 或開放網路。
    def application_only(app, *args):
        result = subprocess.run([cli, "--android", "--direct", app, "--application-only",
                                 *args, "--json"], capture_output=True, timeout=45)
        payload = json.loads(result.stdout)
        assert bool(result.returncode) == bool(payload.get("error")), payload
        return payload

    verified = ["--verify-sdk", tools]
    probe = application_only(target, "--locale", "ja-JP", *verified, "--with-apk", caller)
    assert probe["executed"] and probe["application_only"] and probe["locale"] == "ja-JP"
    assert not probe["https"]["enabled"] and "frames" not in probe
    assert probe["verified_packages"] == ["org.example.caller", "org.example.target"]
    assert "驗簽" in application_only(target)["error"]
    assert "驗簽" in application_only(unsigned, *verified)["error"]
    assert "離線" in application_only(net_app, *verified, "--https-host", "example.org")["error"]
    launch(app=target, error="沒有可啟動")
    launch(host="example.org",error="未宣告 INTERNET")
    launch(host="127.0.0.1",app=net_app,error="完整的 HTTPS 網域")
    launch(app=net_app)
    launch(target)
    launch(target,code=True)

    # 桌面通道從啟動參數讀取額外套件，畫格必須與命令列的受信任程式碼模式一致。
    client, child = socket.socketpair()
    with client, child, subprocess.Popen(
        [cli, "--android-worker", caller, "--verify-sdk", tools, "--with-code-apk", target],
        stdin=child, env={**os.environ,"HOME":str(root)}
    ) as proc:
        child.close()
        client.settimeout(35)
        try:
            def receive(size):
                result = bytearray()
                while len(result) < size:
                    data = client.recv(size-len(result))
                    assert data, "工作階段提前關閉"
                    result.extend(data)
                return result
            assert struct.unpack("<5I",receive(20)) == (1,0,0,960,540)
            middle = (270*960+480)*4
            for green in (104,119):
                assert struct.unpack("<5I",receive(20)) == (2,0,0,960,540)
                pixels = receive(960*540*4)
                assert list(pixels[middle:middle+3]) == [66,green,36]
                assert struct.unpack("<5I",receive(20))[0] == 4
            client.close()
            assert proc.wait(timeout=5) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
    launch(bundle("b"))
    launch()
    launch(unsigned, error="驗簽失敗")
    launch(bundle("a"), error="簽署者不一致")
    launch(caller, error="名稱重複")
    print("通過跨套件服務與 Binder 交易、已驗簽套件、分割套件、憑證與版本查詢、工作階段隔離、拒絕未簽署、混用簽署者及重複套件")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--sdk", type=Path, default=os.getenv("ANDROID_HOME", str(Path.home() / "Library/Android/sdk")))
    parser.add_argument("--online",action="store_true",help="只執行公開 HTTPS 文件讀取測試")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        check(args.cli.resolve(), args.sdk.resolve(), Path(directory), args.online)
