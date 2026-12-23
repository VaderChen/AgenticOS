package org.example.client;
import android.app.Activity;
import android.content.*;
import android.os.*;
import android.view.View;

public final class Main extends Activity implements ServiceConnection {
    private final String pkg="com.google.android.gms";
    private final String action="com.google.android.location.internal.GoogleLocationManagerService.START";
    private View view;
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        view=new View(this);
        view.setBackgroundColor(0xff662200);
        setContentView(view);
        Intent target=new Intent(action).setPackage(pkg);
        if(getPackageManager().resolveService(target,0)==null) throw new AssertionError("查無服務");
        if(!bindService(target,this,BIND_AUTO_CREATE)) throw new AssertionError("無法繫結");
    }
    public void onServiceDisconnected(ComponentName component) {throw new AssertionError("服務中斷");}
    public void onNullBinding(ComponentName component) {throw new AssertionError("服務沒有 Binder");}
    public void onServiceConnected(ComponentName component,IBinder binder){
        Parcel in=Parcel.obtain(), out=Parcel.obtain();
        try {
            if(!pkg.equals(component.getPackageName())) throw new AssertionError("服務套件錯誤");
            if(!binder.transact(IBinder.INTERFACE_TRANSACTION,in,out,0)) throw new AssertionError("不支援介面查詢");
            String descriptor=out.readString();
            if(descriptor==null || descriptor.length()==0 || !descriptor.equals(binder.getInterfaceDescriptor()) ||
                    binder.queryLocalInterface(descriptor)!=null) throw new AssertionError("遠端介面錯誤");
            android.widget.TextView status=new android.widget.TextView(this);
            status.setText(descriptor);
            setContentView(status);
        } catch(RemoteException e) {throw new IllegalStateException(e);}
        finally {in.recycle(); out.recycle();unbindService(this);}
    }
}
