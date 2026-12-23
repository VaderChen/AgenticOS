package os.agentic.accounts;

import android.accounts.*;
import android.app.Activity;
import android.app.PendingIntent;
import android.content.*;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Bundle;
import android.security.keystore.*;
import android.util.Base64;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.Arrays;
import java.util.Collections;
import com.google.android.gms.auth.api.identity.AuthorizationRequest;
import com.google.android.gms.auth.api.identity.AuthorizationResult;
import com.google.android.gms.auth.api.identity.Identity;
import com.google.android.gms.common.ConnectionResult;
import com.google.android.gms.common.GoogleApiAvailabilityLight;
import com.google.android.gms.common.api.ApiException;
import com.google.android.gms.common.api.CommonStatusCodes;
import com.google.android.gms.common.api.Scope;
import javax.crypto.*;
import javax.crypto.spec.GCMParameterSpec;

// 僅接受由 Android 帳號選擇器交回的 Google 帳號。此 APK 不持有網路權限。
public final class GoogleAccount extends Activity {
    private static final String TYPE="com.google", KEY="os.agentic.accounts.google.v1";
    // 既有的密文把 oauth2: 前綴也納入驗證資料，不可因改用新 API 而變更。
    private static final String SCOPE="oauth2:"+EmailGrant.EMAIL;
    private static final int PICK=41, CONSENT=42;
    private TextView status;
    private Button choose, authorize, forget;
    private Account selected;
    private Account authorizing;
    private boolean busy;

    public static final class Linked extends BroadcastReceiver {
        public void onReceive(Context context, Intent intent) {}
    }
    public static final class Authorized extends BroadcastReceiver {
        public void onReceive(Context context, Intent intent) {}
    }
    private void indicator(Class<?> type, boolean on) {
        getPackageManager().setComponentEnabledSetting(new ComponentName(this,type),
            on ? PackageManager.COMPONENT_ENABLED_STATE_ENABLED : PackageManager.COMPONENT_ENABLED_STATE_DISABLED,
            PackageManager.DONT_KILL_APP);
    }
    private void indicators(boolean linked,boolean token) {
        indicator(Authorized.class,linked && token);
        indicator(Linked.class,linked);
    }
    private SharedPreferences vault() { return getSharedPreferences("vault",MODE_PRIVATE); }
    private static KeyStore keyStore() throws Exception {
        KeyStore store=KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        return store;
    }
    private static SecretKey key(boolean create) throws Exception {
        KeyStore store=keyStore();
        if (store.containsAlias(KEY)) return (SecretKey)store.getKey(KEY,null);
        if (!create) throw new java.security.KeyStoreException();
        KeyGenerator generator=KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES,"AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(KEY,KeyProperties.PURPOSE_ENCRYPT|KeyProperties.PURPOSE_DECRYPT)
            .setKeySize(256).setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return generator.generateKey();
    }
    private static Cipher cipher(int mode,byte[] iv) throws Exception {
        Cipher c=Cipher.getInstance("AES/GCM/NoPadding");
        if (mode==Cipher.ENCRYPT_MODE) c.init(mode,key(true));
        else c.init(mode,key(false),new GCMParameterSpec(128,iv));
        c.updateAAD((KEY+"\n"+SCOPE).getBytes(StandardCharsets.UTF_8));
        return c;
    }
    // 以 Android Keystore 內不可匯出的金鑰加密。磁碟上只保存 IV 與含驗證標籤的密文。
    private static String seal(byte[] plain) throws Exception {
        Cipher c=cipher(Cipher.ENCRYPT_MODE,null);
        byte[] iv=c.getIV();
        if (iv.length!=12) throw new IOException();
        return Base64.encodeToString(iv,Base64.NO_WRAP)+"."+Base64.encodeToString(c.doFinal(plain),Base64.NO_WRAP);
    }
    private static byte[] unseal(String data) throws Exception {
        int split=data.indexOf('.');
        if (split!=16 || data.length()>30000) throw new IOException();
        return cipher(Cipher.DECRYPT_MODE,Base64.decode(data.substring(0,split),Base64.NO_WRAP))
            .doFinal(Base64.decode(data.substring(split+1),Base64.NO_WRAP));
    }
    private void save(Account account,String token) throws Exception {
        byte[] name=account.name.getBytes(StandardCharsets.UTF_8);
        byte[] value=token.getBytes(StandardCharsets.UTF_8);
        if (name.length==0 || name.length>512 || value.length>16384) throw new IOException();
        byte[] plain=new byte[2+name.length+value.length];
        byte[] check=null;
        try {
            java.nio.ByteBuffer.wrap(plain).putShort((short)name.length).put(name).put(value);
            String encrypted=seal(plain);
            check=unseal(encrypted);
            if (!java.security.MessageDigest.isEqual(plain,check) ||
                    !vault().edit().putString("google",encrypted).commit()) throw new IOException();
            selected=account;
            indicators(true,value.length>0);
        } finally {
            Arrays.fill(value,(byte)0);
            Arrays.fill(plain,(byte)0);
            if (check!=null) Arrays.fill(check,(byte)0);
        }
    }
    private void restore() throws Exception {
        String encrypted=vault().getString("google",null);
        if (encrypted==null) {indicators(false,false);return;}
        byte[] plain=unseal(encrypted);
        try {
            java.nio.ByteBuffer data=java.nio.ByteBuffer.wrap(plain);
            int n=data.getShort()&0xffff;
            if (n>512 || n==0 || n>data.remaining()) throw new IOException();
            String name=new String(plain,2,n,StandardCharsets.UTF_8);
            boolean token=plain.length>2+n;
            for (Account account:AccountManager.get(this).getAccountsByType(TYPE)) {
                if (!account.name.equals(name)) continue;
                selected=account;
                indicators(true,token);
                show(token ? "Android 金鑰已保護此帳號和授權權杖。權杖可能到期。" : "已記錄帳號，尚未取得授權權杖。");
                return;
            }
            indicators(false,false);
            show("請重新選取 Google 帳號以確認連結。");
        } finally { Arrays.fill(plain,(byte)0); }
    }
    private int dp(int n) {return Math.round(getResources().getDisplayMetrics().density*n);}
    private TextView text(LinearLayout layout,String label,int sp) {
        TextView view=new TextView(this);
        view.setText(label);view.setTextSize(sp);view.setTextColor(Color.rgb(37,50,72));
        view.setPadding(0,dp(8),0,dp(12));layout.addView(view);
        return view;
    }
    private Button button(LinearLayout layout,String label,Runnable onClick) {
        Button b=new Button(this);
        b.setText(label);b.setAllCaps(false);b.setOnClickListener(v->onClick.run());
        layout.addView(b,new LinearLayout.LayoutParams(-1,-2));
        return b;
    }
    private void show(String message) {
        authorizing=null;
        busy=false;
        status.setText((selected==null?"":selected.name+"\n\n")+message);
        choose.setEnabled(true);
        authorize.setVisibility(selected==null ? View.GONE:View.VISIBLE);
        authorize.setEnabled(true);
        forget.setVisibility(vault().contains("google") ? View.VISIBLE:View.GONE);
        forget.setEnabled(true);
    }
    private void pending(String message) {
        busy=true;status.setText(message);
        choose.setEnabled(false);authorize.setEnabled(false);forget.setEnabled(false);
    }
    private void pick() {
        if (busy) return;
        pending("等待 Google 帳號選擇器…");
        try {
            Intent intent=AccountManager.newChooseAccountIntent(null,null,new String[]{TYPE},
                "選取要連結到 AgenticOS 的 Google 帳號",null,null,null);
            startActivityForResult(intent,PICK);
        } catch (RuntimeException e) { show("無法開啟 Google 帳號選擇器。"); }
    }
    @Override protected void onActivityResult(int request,int result,Intent reply) {
        super.onActivityResult(request,result,reply);
        if (request==CONSENT) {
            if (authorizing==null) { show("授權程序已中斷，請重新按授權。");return; }
            if (reply==null) { show("Google 授權未完成，沒有收到授權結果。");return; }
            try {
                AuthorizationResult grant=Identity.getAuthorizationClient(this).getAuthorizationResultFromIntent(reply);
                if (result!=RESULT_OK) { show("Google 授權已取消，未儲存新權杖。");return; }
                acceptGrant(grant);
            } catch (ApiException | RuntimeException e) { authorizationFailed(e); }
            return;
        }
        if (request!=PICK) return;
        String name=reply==null ? null : reply.getStringExtra(AccountManager.KEY_ACCOUNT_NAME);
        if (result!=RESULT_OK || name==null || name.isEmpty() ||
                !TYPE.equals(reply.getStringExtra(AccountManager.KEY_ACCOUNT_TYPE))) {
            show("Google 尚未完成登入或選擇帳號。");
            return;
        }
        Account candidate=new Account(name,TYPE);
        if (!Arrays.asList(AccountManager.get(this).getAccountsByType(TYPE)).contains(candidate)) {
            show("Android 尚未授予此帳號的存取權。");return;
        }
        try {
            if (!candidate.equals(selected)) save(candidate,"");
            show("已用 Android 金鑰保存帳號。可授權 AgenticOS 讀取電子郵件地址並加密保存存取權杖。");
        } catch (Exception e) { show("金鑰無法使用，未保存新的帳號。"); }
    }
    // 只顯示官方狀態碼，不輸出例外內容、授權回覆或權杖。
    private void authorizationFailed(Exception e) {
        if (!(e instanceof ApiException)) {
            show("無法啟動或接收 Google 授權，請確認 Play 服務可用。");return;
        }
        int code=((ApiException)e).getStatusCode();
        String message;
        switch (code) {
        case CommonStatusCodes.DEVELOPER_ERROR:
            message="請核對 Android OAuth 用戶端的套件名稱和簽署憑證 SHA-1。";break;
        case CommonStatusCodes.NETWORK_ERROR:
        case CommonStatusCodes.TIMEOUT:
            message="連線失敗或逾時，請確認 Android 的網路連線。";break;
        case CommonStatusCodes.CANCELED:
            message="授權未完成，沒有儲存新權杖。";break;
        default:
            message="未取得存取權杖，請檢查 Google Play 服務及應用程式授權設定。";
        }
        show("Google 授權錯誤 "+code+"。"+message);
    }
    private void acceptGrant(AuthorizationResult grant) {
        if (authorizing==null || !authorizing.equals(selected) ||
                !Arrays.asList(AccountManager.get(this).getAccountsByType(TYPE)).contains(authorizing)) {
            show("帳號連結已變更，請重新選取帳號。");return;
        }
        if (grant==null || grant.hasResolution()) { show("Google 尚未完成授權。");return; }
        if (!EmailGrant.permitted(grant.getGrantedScopes())) {
            show("授權範圍與電子郵件地址不符，未儲存新權杖。");return;
        }
        String token=grant.getAccessToken();
        if (token==null || token.isEmpty()) { show("Google 未回傳存取權杖。");return; }
        try {
            save(authorizing,token);
            show("已用 Android 金鑰加密保存帳號及電子郵件地址的存取權杖。權杖可能到期。");
        } catch (Exception e) { show("已取得授權，但無法確認 Android 金庫寫入成功。"); }
    }
    private void authorize() {
        if (busy || selected==null) return;
        pending("等候 Google 授權…");
        try {
            int availability=GoogleApiAvailabilityLight.getInstance().isGooglePlayServicesAvailable(this);
            if (availability!=ConnectionResult.SUCCESS) {
                show("Google Play 服務無法使用，狀態碼 "+availability+"。");return;
            }
            authorizing=selected;
            AuthorizationRequest request=AuthorizationRequest.builder()
                .setAccount(authorizing)
                .setRequestedScopes(Collections.singletonList(new Scope(EmailGrant.EMAIL)))
                .setOptOutIncludingGrantedScopes(true)
                .build();
            Identity.getAuthorizationClient(this).authorize(request).addOnCompleteListener(task->{
                if (isFinishing() || isDestroyed() || authorizing==null) return;
                if (task.isCanceled()) { show("Google 授權已取消。");return; }
                if (!task.isSuccessful()) { authorizationFailed(task.getException());return; }
                try {
                    AuthorizationResult grant=task.getResult();
                    if (!grant.hasResolution()) { acceptGrant(grant);return; }
                    PendingIntent consent=grant.getPendingIntent();
                    if (consent==null) { show("Google 未提供授權畫面。");return; }
                    startIntentSenderForResult(consent.getIntentSender(),CONSENT,null,0,0,0);
                } catch (IntentSender.SendIntentException | RuntimeException e) { authorizationFailed(e); }
            });
        } catch (RuntimeException e) { authorizationFailed(e); }
    }
    private void remove() {
        new android.app.AlertDialog.Builder(this).setMessage("移除這個環境的 AgenticOS 帳號連結與本機權杖？Google 系統帳號仍保留。")
          .setNegativeButton("取消",null).setPositiveButton("移除",(d,b)->{
            try {
                keyStore().deleteEntry(KEY);
                if (!vault().edit().clear().commit()) throw new IOException();
                indicators(false,false); selected=null; show("已移除本機連結。");
            } catch (Exception e) {show("未能完成移除，請重試。");}
          }).show();
    }
    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        ScrollView page=new ScrollView(this);
        LinearLayout content=new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(22),dp(32),dp(22),dp(36));
        page.addView(content);
        text(content,"AgenticOS  /  憑證金庫",15);
        text(content,"Google 帳號",25);
        status=text(content,"",16);
        choose=button(content,"選取或新增 Google 帳號",this::pick);
        authorize=button(content,"授權並儲存權杖",this::authorize);
        forget=button(content,"移除本機連結",this::remove);
        setContentView(page);
        show("請在 Google 系統畫面登入，這裡不接收密碼。");
        try {
            if (vault().contains("google")) restore();
            else {
                byte[] probe=new byte[]{1,2,3};
                if (!Arrays.equals(probe,unseal(seal(probe)))) throw new IOException();
                if (saved==null) pick();
            }
        } catch (Exception e) {show("Android Keystore 尚未就緒，不會以明文儲存資料。");}
    }
}
