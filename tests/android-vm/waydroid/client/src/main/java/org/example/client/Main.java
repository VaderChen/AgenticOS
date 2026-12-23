package org.example.client;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;
import android.widget.TextView;
import com.google.android.gms.common.ConnectionResult;
import com.google.android.gms.common.GoogleApiAvailability;
import com.google.android.gms.location.LocationRequest;
import com.google.android.gms.location.LocationServices;
import com.google.android.gms.location.LocationSettingsRequest;
import com.google.android.gms.location.LocationSettingsStates;
import com.google.android.gms.location.Priority;

/** 只讀取定位設定，不要求位置、相機權限或登入。 */
public final class Main extends Activity implements ServiceConnection {
    private static final String GMS = "com.google.android.gms";
    private static final String ACTION =
            "com.google.android.location.internal.GoogleLocationManagerService.START";
    private TextView status;
    private boolean bound;

    private void report(String result) {
        Log.i("GMSProbe", result);
        status.append(result + "\n");
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        status = new TextView(this);
        status.setPadding(24, 48, 24, 24);
        setContentView(status);
        int code = GoogleApiAvailability.getInstance().isGooglePlayServicesAvailable(this);
        report("availability=" + code);
        if (code != ConnectionResult.SUCCESS) return;
        bound = bindService(new Intent(ACTION).setPackage(GMS), this, BIND_AUTO_CREATE);
        if (!bound) report("bind_failed");
    }

    @Override public void onServiceConnected(ComponentName name, IBinder remote) {
        try {
            String descriptor = remote.getInterfaceDescriptor();
            if (!GMS.equals(name.getPackageName()) || remote.queryLocalInterface(descriptor) != null
                    || !"com.google.android.gms.common.internal.IGmsServiceBroker".equals(descriptor)) {
                report("wrong_broker");
                return;
            }
            report("broker=" + descriptor);
        } catch (RemoteException e) {
            report("broker_error=" + e);
            return;
        } finally {
            unbindService(this);
            bound = false;
        }

        LocationSettingsRequest request = new LocationSettingsRequest.Builder()
                .addLocationRequest(new LocationRequest.Builder(Priority.PRIORITY_PASSIVE, 60000)
                        .setMinUpdateIntervalMillis(30000).build()).build();
        LocationServices.getSettingsClient(this).checkLocationSettings(request)
                .addOnSuccessListener(this, response -> {
                    LocationSettingsStates settings = response.getLocationSettingsStates();
                    if (settings == null) {
                        report("no_settings");
                        return;
                    }
                    report("settings=ok gps=" + settings.isGpsUsable()
                            + " network=" + settings.isNetworkLocationUsable());
                })
                .addOnFailureListener(this, error -> report("settings_failed=" + error));
    }

    @Override public void onServiceDisconnected(ComponentName component) { report("disconnected"); }
    @Override public void onNullBinding(ComponentName component) { report("null_binding"); }
    @Override protected void onDestroy() {
        if (bound) unbindService(this);
        super.onDestroy();
    }
}
