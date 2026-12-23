package org.example.navigation;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.os.Bundle;
import android.view.View;
import android.view.LayoutInflater;
import android.widget.ImageView;
import android.graphics.Bitmap;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.VectorDrawable;
import android.graphics.drawable.BitmapDrawable;
import android.content.Context;
import android.content.res.TypedArray;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.util.AttributeSet;
import java.util.ArrayList;
import java.util.TreeMap;

// 用呼叫順序、狀態與實際畫面共同檢查。第二輪透過返回鍵取消。
public final class First extends Activity implements View.OnClickListener, LayoutInflater.Factory2 {
    public static final class StackProbe {
        public static Class<?> read() throws Exception {
            return (Class<?>)Class.forName("dalvik.system.VMStack").getMethod("getStackClass2").invoke(null);
        }
    }
    public static final class StackCaller {
        public static Class<?> call() throws Exception { return StackProbe.read(); }
    }
    public static final class ObserveChildren extends android.widget.FrameLayout {
        int adds, removes, completed, inserted;
        @Override public void addView(View child, android.view.ViewGroup.LayoutParams params){
            if(child.getParent()!=null || params==null) throw new AssertionError("掛入前的子檢視狀態");
            super.addView(child,params);
            if(child.getParent()!=this || child.getLayoutParams()!=params)
                throw new AssertionError("掛入後的子檢視狀態");
            inserted++;
        }
        public ObserveChildren(Context c, AttributeSet a){ super(c,a); }
        public void checkParentCanvas(){super.onDraw(new android.graphics.Canvas());}
        public void onViewAdded(View child){
            super.onViewAdded(child);
            if(child.getParent()!=this || (child instanceof ObserveChildren && ((ObserveChildren)child).completed!=1))
                throw new AssertionError("加入子檢視的時間錯誤");
            adds++;
        }
        public void onViewRemoved(View child){super.onViewRemoved(child);removes++;}
        protected void onFinishInflate(){
            super.onFinishInflate();
            if(inserted!=1 || adds!=1 || getParent()!=null || findViewById(R.id.observed)==null)
                throw new AssertionError("子樹完成或 include 屬性設定順序錯誤");
            completed++;
        }
    }
    static int phase;
    static int boundEvents;
    static int serviceStarts;
    public static final class Bound extends android.app.Service {
        public void onCreate() { super.onCreate(); boundEvents++; }
        public int onStartCommand(Intent intent,int flags,int id){
            if (++serviceStarts!=id || flags!=0 || intent.getIntExtra("arg",0)!=17 || getApplication()==null)
                throw new AssertionError("服務啟動序號、環境或 Intent 快照");
            if (stopSelfResult(id)!=(id==2)) throw new AssertionError("只可停止最後的啟動要求");
            return START_NOT_STICKY;
        }
        public android.os.IBinder onBind(Intent intent) {
            if (intent.getIntExtra("arg",0)!=17) throw new AssertionError("繫結的 Intent 快照");
            boundEvents+=10;
            return new android.os.Binder();
        }
        public boolean onUnbind(Intent intent) { boundEvents+=1000; return false; }
        public void onDestroy() { boundEvents+=10000; super.onDestroy(); }
    }
    private void bindingTest() {
        android.content.ServiceConnection cb=new android.content.ServiceConnection(){
            public void onServiceConnected(android.content.ComponentName name, android.os.IBinder binder) {
                if (!Bound.class.getName().equals(name.getClassName()) || !binder.isBinderAlive())
                    throw new AssertionError("服務身分或繫結失敗");
                boundEvents+=100;
                unbindService(this);
            }
            public void onServiceDisconnected(android.content.ComponentName name) { throw new AssertionError(); }
        };
        Intent missing=new Intent("org.example.lookup").setPackage("org.example.unknown");
        if (bindService(missing,cb,Context.BIND_AUTO_CREATE)) throw new AssertionError("未知服務");
        unbindService(cb);
        Intent request=new Intent(this,Bound.class).putExtra("arg",17);
        if(startService(missing)!=null || stopService(missing) ||
               !Bound.class.getName().equals(startService(request).getClassName()) ||
               startService(request)==null || serviceStarts!=0)
            throw new AssertionError("服務解析或延後建立");
        if (!bindService(request,cb,Context.BIND_AUTO_CREATE) || boundEvents!=0) throw new AssertionError("延後繫結");
        request.putExtra("arg",23);
        if (!bindService(new Intent(this,Bound.class).putExtra("arg",17),Context.BIND_AUTO_CREATE,
                new java.util.concurrent.Executor(){
                    public void execute(Runnable r){ boundEvents+=100000; r.run(); }
                }, new android.content.ServiceConnection(){
                    public void onServiceConnected(android.content.ComponentName n,android.os.IBinder binder){
                        boundEvents+=1000000; unbindService(this);
                    }
                    public void onServiceDisconnected(android.content.ComponentName n){ throw new AssertionError(); }
                })) throw new AssertionError("指定回呼執行器");
        try { throw new android.os.RemoteException("remote"); }
        catch (android.util.AndroidException problem) {
            if (!"remote".equals(problem.getMessage())) throw new AssertionError("平台例外訊息");
        }
    }
    View root;
    int visits;
    boolean postedCreate;
    int postedResumes;

    protected void onPostCreate(Bundle saved) {
        super.onPostCreate(saved);
        if (postedCreate || phase != 1 || saved != null)
            throw new AssertionError("建立後回呼時序錯誤");
        postedCreate = true;
    }

    protected void onPostResume() {
        super.onPostResume();
        if (!postedCreate || phase != (visits == 0 ? 2 : 13) || postedResumes != visits)
            throw new AssertionError("恢復後回呼時序錯誤");
        postedResumes++;
    }
    boolean posted;
    int drawableCalls;
    static final class FrameTask implements Runnable {
        final First first;
        FrameTask(First first) { this.first = first; }
        public void run() {
            if (first.posted) throw new IllegalStateException("動畫回呼重複執行");
            first.posted = true;
        }
    }

    static void step(int before, int after) {
        if (phase != before) throw new IllegalStateException("生命週期順序不符");
        phase = after;
    }

    public View onCreateView(View parent, String name, Context context, AttributeSet attrs) {
        if (context != this || parent != null || !"View".equals(name))
            throw new IllegalStateException("Factory 收到錯誤參數");
        String ns="http://schemas.android.com/apk/res/android";
        if (attrs.getAttributeCount()!=2 || !attrs.getAttributeBooleanValue(ns,"clickable",false) ||
            !"true".equals(attrs.getAttributeValue(ns,"clickable")) || attrs.getAttributeValue(null,"clickable")!=null ||
            attrs.getAttributeNameResource(0)==0 || attrs.getAttributeValue(1)==null)
            throw new IllegalStateException("XML 屬性名稱空間、索引或型別錯誤");
        TypedArray xml = context.obtainStyledAttributes(attrs, new int[]{android.R.attr.clickable, android.R.attr.padding}, 0, 0);
        if (!xml.getBoolean(0, false) || xml.getDimensionPixelSize(1, 0) != 4
                || xml.getDimensionPixelOffset(1, 0) != 3) throw new IllegalStateException("XML 屬性遺失");
        xml.recycle();
        return root;
    }

    public View onCreateView(String name, Context context, AttributeSet attrs) {
        throw new IllegalStateException("應優先派送 Factory2");
    }

    static void testTheme(Activity activity, boolean first) {
        int[] attrs = {android.R.attr.windowNoTitle, android.R.attr.windowBackground};
        TypedArray values = activity.obtainStyledAttributes(null, attrs);
        if (values.length() != 2 || !values.hasValue(0) || values.getBoolean(0, !first) != first
                || values.getColor(1, 0) != 0xff112233)
            throw new IllegalStateException("視窗主題繼承錯誤");
        values.recycle();
        try {
            values.getColor(1, 0);
        } catch (RuntimeException expected) {
            return;
        }
        throw new IllegalStateException("已回收的樣式陣列仍可存取");
    }

    void testServices() {
        if (!"Home".equals(getTitle())) throw new IllegalStateException("預設標題不符");
        setTitle("Updated");
        if (!"Updated".equals(getTitle())) throw new IllegalStateException("標題未更新");
        if (getWindow().getCallback() != this)
            throw new IllegalStateException("視窗回呼不符");
        LayoutInflater inflater = getLayoutInflater();
        class Params extends android.widget.FrameLayout.LayoutParams {
            Params(Context context, AttributeSet attrs) {super(context,attrs);}
        }
        android.widget.FrameLayout frame=new android.widget.FrameLayout(this) {
            public LayoutParams generateLayoutParams(AttributeSet attrs) {return new Params(getContext(),attrs);}
        };
        android.widget.FrameLayout container=new android.widget.FrameLayout(this);
        if(View.inflate(this,R.layout.parameters,container)!=container || container.getChildCount()!=1 ||
           container.getChildAt(0).getParent()!=container || View.inflate(this,R.layout.parameters,null).getParent()!=null)
            throw new AssertionError("靜態版面載入與自動掛回");
        android.widget.TextView limited=new android.widget.TextView(this);
        limited.setText("12345678901234567890");
        android.widget.TextView lines=new android.widget.TextView(this);
        lines.setText("one\ntwo\nthree");
        android.widget.FrameLayout inheritedText=new android.widget.FrameLayout(this);
        android.widget.TextView nestedText=new android.widget.TextView(this);
        inheritedText.setTextAlignment(View.TEXT_ALIGNMENT_TEXT_START);
        inheritedText.setTextDirection(View.TEXT_DIRECTION_FIRST_STRONG_RTL);
        inheritedText.addView(nestedText);
        if(nestedText.getTextAlignment()!=View.TEXT_ALIGNMENT_TEXT_START ||
           nestedText.getTextDirection()!=View.TEXT_DIRECTION_FIRST_STRONG_RTL) throw new AssertionError("文字方向繼承");
        nestedText.setTextAlignment(View.TEXT_ALIGNMENT_CENTER);
        nestedText.setTextDirection(View.TEXT_DIRECTION_LTR);
        nestedText.setShadowLayer(3f,1f,-2f,0xff334455);
        if(nestedText.getTextAlignment()!=View.TEXT_ALIGNMENT_CENTER ||
                nestedText.getTextDirection()!=View.TEXT_DIRECTION_LTR || nestedText.getShadowColor()!=0xff334455 ||
                nestedText.getShadowRadius()!=3f || nestedText.getShadowDx()!=1f || nestedText.getShadowDy()!=-2f)
            throw new AssertionError("文字對齊及陰影屬性");
        if(!lines.getIncludeFontPadding()) throw new AssertionError("預設字型留白");
        lines.measure(0,0);
        int paddedHeight=lines.getMeasuredHeight();
        android.graphics.Paint.FontMetricsInt fm=lines.getPaint().getFontMetricsInt();
        lines.setIncludeFontPadding(false);
        lines.measure(0,0);
        if(lines.getIncludeFontPadding() || paddedHeight-lines.getMeasuredHeight()!=
                Math.max(0,fm.ascent-fm.top)+Math.max(0,fm.bottom-fm.descent)) throw new AssertionError("首尾行字型留白");
        int natural=lines.getLineHeight();
        lines.setLineSpacing(5f,1.5f);
        int advance=lines.getLineHeight();
        lines.measure(0,0);
        if(advance!=Math.round(natural*1.5f+5f) || lines.getLineSpacingExtra()!=5f ||
           lines.getLineSpacingMultiplier()!=1.5f || lines.getMeasuredHeight()!=2*advance+natural)
            throw new AssertionError("三行之間應套用兩次行距");
        lines.setMaxLines(2);
        lines.measure(0,0);
        if(lines.getMeasuredHeight()!=advance+natural) throw new AssertionError("只計入可見行之間的間距");
        limited.setMaxWidth(40); limited.setMaxHeight(24);
        limited.measure(0,0);
        if(limited.getMaxWidth()!=40 || limited.getMeasuredWidth()!=40 || limited.getMaxHeight()!=24 ||
           limited.getMeasuredHeight()>24) throw new AssertionError("文字量測上限");
        View parameterView=inflater.inflate(R.layout.parameters,frame,false);
        Params params=(Params)parameterView.getLayoutParams();
        if (params.width!=43 || params.height!=25 || params.topMargin!=7 || frame.getChildCount()!=0)
            throw new IllegalStateException("自訂父容器的 XML 版面參數");
        android.widget.FrameLayout outer=(android.widget.FrameLayout)inflater.inflate(R.layout.lazy,null);
        android.view.ViewStub pending=(android.view.ViewStub)outer.findViewById(R.id.placeholder);
        if (pending.getLayoutResource()!=R.layout.parameters||pending.getVisibility()!=View.GONE)
            throw new IllegalStateException("延遲版面的預設狀態");
        final View[] inflated={null};
        pending.setOnInflateListener(new android.view.ViewStub.OnInflateListener(){
            public void onInflate(android.view.ViewStub stub,View child){inflated[0]=child;}
        });
        pending.setVisibility(View.VISIBLE);
        if (outer.getChildCount()!=2 || outer.getChildAt(1)!=inflated[0] || inflated[0].getId()!=R.id.inserted ||
                inflated[0].getLayoutParams().width!=56 || pending.getParent()!=null)
            throw new IllegalStateException("替換時的索引與版面參數");
        pending.setVisibility(View.GONE);
        if(inflated[0].getVisibility()!=View.GONE)throw new IllegalStateException("延遲版面明暗狀態");
        XmlChecks.reused(this);
        ObserveChildren observed=(ObserveChildren)inflater.inflate(R.layout.hierarchy,null);
        if(observed.completed!=1) throw new AssertionError("版面重複完成");
        observed.checkParentCanvas();
        observed.removeViewAt(0);
        observed.addView(new View(this));
        if(observed.adds!=2||observed.removes!=1)throw new AssertionError("檢視變更通知");
        android.widget.TextView themed=(android.widget.TextView)inflater.inflate(R.layout.themed,null);
        themed.measure(View.MeasureSpec.makeMeasureSpec(180,View.MeasureSpec.AT_MOST),
                       View.MeasureSpec.makeMeasureSpec(120,View.MeasureSpec.AT_MOST));
        if(themed.getMeasuredWidth()!=52 || themed.getMeasuredHeight()!=39)
            throw new AssertionError("文字元件固定寬高");
        if(themed.getAlpha()!=0.375f || ((android.graphics.drawable.ColorDrawable)themed.getBackground()).getColor()!=0xff112233 ||
            themed.getCurrentTextColor()!=getColor(R.color.theme_color))
            throw new AssertionError("XML 背景及文字取自主題與語系資源");
        android.widget.AbsListView.LayoutParams childSize=new android.widget.AbsListView.LayoutParams(71,43,2);
        android.widget.AbsListView.LayoutParams childCopy=new android.widget.AbsListView.LayoutParams(childSize);
        if(childCopy.width!=71 || childCopy.height!=43) throw new AssertionError("清單列尺寸複製");
        inflater.setFactory2(this);
        LayoutInflater clonedInflater=inflater.cloneInContext(getApplicationContext());
        if(clonedInflater==inflater || clonedInflater.getContext()!=getApplicationContext() || clonedInflater.getFactory2()!=this)
            throw new IllegalStateException("版面載入器複本與繼承的工廠");
        if (inflater != LayoutInflater.from(this) || inflater.getFactory() != this
                || inflater.getFactory2() != this || inflater.inflate(R.layout.factory, null) != root)
            throw new IllegalStateException("Factory 派送錯誤");
        try {
            ActivityInfo info = getPackageManager().getActivityInfo(
                    getComponentName(), PackageManager.GET_META_DATA);
            if (!info.exported || !info.enabled || info.metaData.getInt("example") != 25)
                throw new IllegalStateException("清單屬性錯誤");
        } catch (PackageManager.NameNotFoundException error) {
            throw new IllegalStateException("找不到自己的 Activity");
        }
        ShortcutManager shortcuts = getSystemService(ShortcutManager.class);
        if (shortcuts != getSystemService(Context.SHORTCUT_SERVICE))
            throw new IllegalStateException("系統服務實例不一致");
        ImageView image = new ImageView(this);
        image.setImageResource(R.drawable.icon);
        Drawable vector = image.getDrawable();
        image.setImageLevel(42);
        if (!(vector instanceof VectorDrawable) || vector != image.getDrawable()
                || vector.getLevel() != 42)
            throw new IllegalStateException("向量圖實例或層級錯誤");
        Bitmap bitmap = Bitmap.createBitmap(8, 8, Bitmap.Config.ARGB_8888);
        android.graphics.drawable.ShapeDrawable circle = new android.graphics.drawable.ShapeDrawable(new android.graphics.drawable.shapes.OvalShape());
        android.graphics.Rect padProbe=new android.graphics.Rect(8,8,8,8);
        if(circle.getPadding(padProbe)||padProbe.left!=0||padProbe.bottom!=0) throw new AssertionError("清除舊內距");
        circle.setPadding(1,2,3,4);
        if(!circle.getPadding(padProbe)||padProbe.left!=1||padProbe.bottom!=4) throw new AssertionError("圖形內距");
        circle.setBounds(0,0,8,8);
        circle.getPaint().setColor(0xffaa5500);
        circle.draw(new android.graphics.Canvas(bitmap));
        if (bitmap.getPixel(4,4)!=0xffaa5500 || bitmap.getPixel(0,0)!=0)
            throw new IllegalStateException("橢圓形繪圖範圍錯誤");
        android.graphics.Bitmap.Config configValue=android.graphics.Bitmap.Config.ARGB_8888;
        if(configValue.hashCode()!=System.identityHashCode(configValue) ||
                android.graphics.Paint.Style.FILL.hashCode()!=System.identityHashCode(android.graphics.Paint.Style.FILL))
            throw new AssertionError("平台列舉繼承物件身分雜湊");
        android.graphics.Bitmap cutout=android.graphics.Bitmap.createBitmap(16,16,android.graphics.Bitmap.Config.ARGB_8888);
        android.graphics.drawable.ShapeDrawable shaped=new android.graphics.drawable.ShapeDrawable(
            new android.graphics.drawable.shapes.RoundRectShape(new float[]{8,8,0,0,0,0,0,0},
                new android.graphics.RectF(4,4,4,4),null));
        shaped.setBounds(0,0,16,16);
        shaped.getPaint().setColor(0xff559922);
        shaped.draw(new android.graphics.Canvas(cutout));
        if(cutout.getPixel(0,0)!=0 || cutout.getPixel(15,0)!=0xff559922 || cutout.getPixel(8,8)!=0 ||
                cutout.getPixel(3,8)!=0xff559922) throw new AssertionError("非對稱圓角與鏤空繪製");
        android.graphics.Bitmap targetBitmap=android.graphics.Bitmap.createBitmap(40,40,android.graphics.Bitmap.Config.ARGB_8888);
        android.graphics.Canvas translated=new android.graphics.Canvas(targetBitmap);
        translated.drawBitmap(cutout,new android.graphics.Rect(12,0,16,4),new android.graphics.RectF(1.25f,2.25f,9.25f,10.25f),null);
        android.graphics.Matrix translation=new android.graphics.Matrix();
        translation.setTranslate(20,20);
        translated.drawBitmap(cutout,translation,null);
        if(targetBitmap.getPixel(5,6)!=0xff559922 || targetBitmap.getPixel(10,6)!=0 ||
                targetBitmap.getPixel(35,20)!=0xff559922 || targetBitmap.getPixel(28,28)!=0)
            throw new AssertionError("點陣圖取樣與浮點矩形或矩陣定位");
        android.graphics.drawable.PaintDrawable pill = new android.graphics.drawable.PaintDrawable(0xff0055aa);
        pill.setBounds(0,0,8,8);
        pill.setCornerRadius(4f);
        if (!(pill.getShape() instanceof android.graphics.drawable.shapes.RoundRectShape)
                || pill.getPaint().getColor()!=0xff0055aa) throw new AssertionError("圓角圖形與畫筆");
        pill.draw(new android.graphics.Canvas(bitmap));
        if (bitmap.getPixel(4,4)!=0xff0055aa || bitmap.getPixel(0,0)!=0)
            throw new AssertionError("圓角圖形繪製");
        pill.setCornerRadius(0);
        pill.draw(new android.graphics.Canvas(bitmap));
        if (bitmap.getPixel(0,0)!=0xff0055aa || pill.getShape()!=null)
            throw new AssertionError("取消圓角");
        android.graphics.drawable.InsetDrawable inset = new android.graphics.drawable.InsetDrawable(pill,1,2,3,1);
        final int[] invalidated={0};
        inset.setCallback(new android.graphics.drawable.Drawable.Callback(){
            public void invalidateDrawable(android.graphics.drawable.Drawable who){ if(who==inset) invalidated[0]++; }
            public void scheduleDrawable(android.graphics.drawable.Drawable who,Runnable job,long due){}
            public void unscheduleDrawable(android.graphics.drawable.Drawable who,Runnable job){}
        });
        pill.setCallback(inset);
        pill.invalidateSelf();
        if (invalidated[0]!=1) throw new AssertionError("圖形重繪應轉交包裝層");
        inset.setCallback(null);
        pill.setPadding(1,1,1,1);
        inset.setBounds(0,0,8,8);
        if(inset.getDrawable()!=pill || !inset.getPadding(padProbe) || padProbe.left!=2 || padProbe.top!=3
                || padProbe.right!=4 || padProbe.bottom!=2 || pill.getBounds().right!=5 || pill.getBounds().top!=2)
            throw new AssertionError("圖形內縮與內距");
        pill.getPaint().setColor(0xff33bb22);
        inset.draw(new android.graphics.Canvas(bitmap));
        if(bitmap.getPixel(1,2)!=0xff33bb22 || bitmap.getPixel(5,6)!=0xff0055aa)
            throw new AssertionError("圖形內縮繪圖");
        image.setImageBitmap(bitmap);
        if (((BitmapDrawable) image.getDrawable()).getBitmap() != bitmap)
            throw new IllegalStateException("點陣圖實例不符");
        image.setImageDrawable(null);
        if (image.getDrawable() != null) throw new IllegalStateException("圖片未清除");
        Intent action = new Intent(this, Next.class).setAction(Intent.ACTION_VIEW);
        ShortcutInfo item = new ShortcutInfo.Builder(this, "next").setShortLabel("Next")
                .setIntent(action).build();
        ArrayList<ShortcutInfo> rows = new ArrayList<>();
        rows.add(item);
        if (!shortcuts.setDynamicShortcuts(rows))
            throw new IllegalStateException("捷徑儲存失敗");
        action.setAction(Intent.ACTION_SEND);
        ShortcutInfo copy = shortcuts.getDynamicShortcuts().get(0);
        if (!"next".equals(copy.getId()) || !Intent.ACTION_VIEW.equals(copy.getIntent().getAction()))
            throw new IllegalStateException("捷徑未保留快照");
        shortcuts.removeAllDynamicShortcuts();
        if (shortcuts.getDynamicShortcuts().size() != 0)
            throw new IllegalStateException("捷徑未移除");
        if (System.getenv("AGENTICOS_TEST_PRIVATE") != null)
            throw new IllegalStateException("主機環境變數外洩");
        ArrayList<String> names = new ArrayList<>();
        names.add("A");
        names.add("B");
        names.add("A");
        if (!names.removeAll(java.util.Collections.singleton("A")) || names.size() != 1
                || !"B".equals(names.get(0)))
            throw new IllegalStateException("集合刪除錯誤");
        java.util.concurrent.ConcurrentHashMap<String,String> map =
                new java.util.concurrent.ConcurrentHashMap<>();
        if (map.putIfAbsent("A", "first") != null
                || !"first".equals(map.putIfAbsent("A", "second"))
                || !map.replace("A", "first", "last") || !"last".equals(map.get("A")))
            throw new IllegalStateException("條件更新錯誤");
        TreeMap<String,String> sorted = new TreeMap<>();
        sorted.put("B", "one");
        sorted.put("A", "two");
        if (!"A".equals(sorted.firstKey()) || !"B".equals(sorted.lastKey())
                || !"one".equals(sorted.put("B", "new")) || !"two".equals(sorted.remove("A"))
                || sorted.size() != 1 || !"new".equals(sorted.get("B")))
            throw new IllegalStateException("對照表順序錯誤");
    }

    public void onCreate(Bundle state) {
        super.onCreate(state);
        if (!getWindow().hasFeature(android.view.Window.FEATURE_OPTIONS_PANEL) ||
                !requestWindowFeature(android.view.Window.FEATURE_NO_TITLE) ||
                !getWindow().hasFeature(android.view.Window.FEATURE_NO_TITLE) ||
                getWindow().requestFeature(android.view.Window.FEATURE_ACTION_BAR))
            throw new AssertionError("視窗功能選取");
        closeOptionsMenu();
        getWindow().setStatusBarColor(0xff121212);
        getWindow().setNavigationBarColor(0xff343434);
        getWindow().setNavigationBarDividerColor(0xff565656);
        if(getWindow().getStatusBarColor()!=0xff121212 || getWindow().getNavigationBarColor()!=0xff343434 ||
                getWindow().getNavigationBarDividerColor()!=0xff565656) throw new AssertionError("視窗列顏色應分開保存");
        bindingTest();
        {
            Intent withExtras=new Intent().putExtra("k",123);
            Intent extrasSource=new Intent("source").putExtra("k",24).putExtra("extra",999);
            Intent merged=new Intent("original").putExtra("old",1).putExtra("k",0).putExtras(extrasSource);
            extrasSource.putExtra("k",30);
            merged.putExtras(merged);
            if(merged.getIntExtra("k",0)!=24 || merged.getIntExtra("old",0)!=1 || merged.getIntExtra("extra",0)!=999
                    || !"original".equals(merged.getAction()) || new Intent().putExtras(new Intent()).getExtras()!=null)
                throw new AssertionError("合併 Intent 額外資料");
            withExtras.setExtrasClassLoader(getClassLoader());
            if(withExtras.getExtras().getClassLoader()!=getClassLoader()) throw new AssertionError("額外資料載入器");
            java.util.TimeZone utc=java.util.TimeZone.getTimeZone("UTC");
            if(!utc.hasSameRules(java.util.TimeZone.getTimeZone("GMT")) ||
                    utc.hasSameRules(java.util.TimeZone.getTimeZone("GMT+01:00")) || utc.hasSameRules(null))
                throw new AssertionError("時區規則");
            String probe="org.example.smoke.temp";
            if(System.setProperty(probe,"17")!=null || Integer.getInteger(probe,0)!=17 ||
                !"17".equals(System.setProperty(probe,"true")) || !Boolean.getBoolean(probe) ||
                !"true".equals(System.clearProperty(probe)) || !"none".equals(System.getProperty(probe,"none")))
                throw new AssertionError("工作階段系統屬性");
            java.util.Properties properties=System.getProperties();
            if(properties!=System.getProperties() || !"/".equals(properties.getProperty("file.separator")) ||
                    properties.getProperty("user.home")!=null || properties.setProperty(probe,"test")!=null ||
                    !"test".equals(System.getProperty(probe)) || !"test".equals(System.setProperty(probe,"1")) ||
                    !"1".equals(properties.remove(probe)) || System.getProperty(probe)!=null)
                throw new AssertionError("同一套件的系統屬性表");
            String old=System.clearProperty("line.separator");
            if(!"\n".equals(old) || System.getProperty("line.separator")!=null ||
                System.setProperty("line.separator",old)!=null) throw new AssertionError("內建系統屬性");
            if(!System.getenv("ANDROID_DATA").equals(System.getenv().get("ANDROID_DATA")) ||
                System.getenv().containsKey("HOME")) throw new AssertionError("主機環境隔離");
            try { System.getenv().put("x","y"); throw new AssertionError("環境必須唯讀"); }
            catch(UnsupportedOperationException expected) {}
            try {
                if(StackCaller.call()!=First.class) throw new AssertionError("只取 APK 呼叫鏈的第三層");
            } catch(Exception failure){throw new AssertionError(failure);}
            android.os.WorkSource source=new android.os.WorkSource();
            android.os.WorkSource copy=new android.os.WorkSource(source);
            copy.clear();
            copy.set(source);
            if(!source.equals(copy) || source.hashCode()!=copy.hashCode() || copy.add(source) || copy.remove(source))
                throw new AssertionError("空工作來源");
            android.os.Parcel workParcel=android.os.Parcel.obtain();
            source.writeToParcel(workParcel,0);
            workParcel.writeParcelable(copy,0);
            workParcel.setDataPosition(0);
            if(!source.equals(android.os.WorkSource.CREATOR.createFromParcel(workParcel))
                || !copy.equals(workParcel.readParcelable(null)) || workParcel.dataAvail()!=0
                || android.os.WorkSource.CREATOR.newArray(3).length!=3)
                throw new AssertionError("工作來源寫入與還原");
            workParcel.recycle();
            android.os.Parcel stateParcel=android.os.Parcel.obtain();
            Bundle parcelBundle=new Bundle();
            parcelBundle.putString("name","內容");
            parcelBundle.writeToParcel(stateParcel,0);
            stateParcel.setDataPosition(0);
            if(!"內容".equals(Bundle.CREATOR.createFromParcel(stateParcel).getString("name")) ||
                stateParcel.dataAvail()!=0 || Bundle.CREATOR.newArray(2).length!=2)
                throw new AssertionError("Bundle 建立器與型別陣列");
            stateParcel.recycle();
            android.app.AppOpsManager ops=(android.app.AppOpsManager)getSystemService(APP_OPS_SERVICE);
            if(android.os.Build.getRadioVersion()!=null) throw new AssertionError("沒有數據機的工作階段");
            int callerUid=android.os.Process.myUid();
            ops.checkPackage(callerUid,getPackageName());
            if (!android.app.AppOpsManager.OPSTR_FINE_LOCATION.equals(android.app.AppOpsManager.permissionToOp("android.permission.ACCESS_FINE_LOCATION"))
                    || !"android:add_voicemail".equals(android.app.AppOpsManager.permissionToOp("com.android.voicemail.permission.ADD_VOICEMAIL"))
                    || !"android:start_foreground".equals(android.app.AppOpsManager.permissionToOp("android.permission.FOREGROUND_SERVICE"))
                    || android.app.AppOpsManager.permissionToOp("android.permission.INTERNET")!=null
                    || android.app.AppOpsManager.permissionToOp("org.example.navigation.PRIVATE")!=null)
                throw new AssertionError("系統權限與 AppOps 名稱");
            try { ops.checkPackage(callerUid+1,getPackageName()); throw new AssertionError("錯誤套件身分"); }
            catch(SecurityException expected) {}
            if(ops.checkOpNoThrow(android.app.AppOpsManager.OPSTR_FINE_LOCATION,callerUid,getPackageName())==
                    android.app.AppOpsManager.MODE_ALLOWED) throw new AssertionError("未授權位置");
        }
        java.text.ParsePosition pos=new java.text.ParsePosition(4);
        if(pos.getErrorIndex()!=-1 || pos.getIndex()!=4) throw new AssertionError("解析位置初始值");
        pos.setErrorIndex(5);
        pos.setIndex(7);
        if(pos.getIndex()!=7 || pos.getErrorIndex()!=5) throw new AssertionError("解析位置更新");
        android.os.BatteryManager battery=getSystemService(android.os.BatteryManager.class);
        if(battery!=getSystemService(BATTERY_SERVICE) || battery.isCharging() ||
                battery.getIntProperty(android.os.BatteryManager.BATTERY_PROPERTY_CAPACITY)!=Integer.MIN_VALUE ||
                battery.getLongProperty(android.os.BatteryManager.BATTERY_PROPERTY_CAPACITY)!=Long.MIN_VALUE ||
                battery.computeChargeTimeRemaining()!=-1L) throw new AssertionError("未提供電池狀態時的回傳值");
        android.app.ActivityManager manager=(android.app.ActivityManager)getSystemService(ACTIVITY_SERVICE);
        if(manager.getAppTasks().size()!=1) throw new AssertionError("工作清單");
        android.app.ActivityManager.AppTask appTask=manager.getAppTasks().get(0);
        android.app.ActivityManager.TaskDescription taskStyle=
            new android.app.ActivityManager.TaskDescription("測試工作",(android.graphics.Bitmap)null,0xff123456);
        setTaskDescription(taskStyle);
        android.app.ActivityManager.RecentTaskInfo snap=appTask.getTaskInfo();
        if(!"測試工作".equals(snap.taskDescription.getLabel()) ||
                snap.taskDescription.getPrimaryColor()!=0xff123456 || snap.taskDescription.getIcon()!=null)
            throw new AssertionError("工作說明");
        try {
            new android.app.ActivityManager.TaskDescription("錯誤主色",0,0x40123456);
            throw new AssertionError("工作說明主色不可半透明");
        } catch(IllegalArgumentException expected) {}
        if(snap.id!=getTaskId() || !snap.baseActivity.equals(getComponentName()) ||
            !snap.topActivity.equals(getComponentName()) || snap.numActivities!=1)
            throw new AssertionError("工作中的啟動頁面");
        snap.baseIntent.setAction(Intent.ACTION_VIEW);
        if(!Intent.ACTION_MAIN.equals(appTask.getTaskInfo().baseIntent.getAction()))
            throw new AssertionError("工作快照隔離");
        if(!isTaskRoot() || getTaskId()<0 || getCallingActivity()!=null || getCallingPackage()!=null ||
                isInMultiWindowMode() || isInPictureInPictureMode())
            throw new IllegalStateException("主頁必須是工作根頁");
        if (getIntent().getData() != null || !getIntent().hasCategory(Intent.CATEGORY_LAUNCHER))
            throw new IllegalStateException("入口類別與資料錯誤");
        if (!new Intent().setClassName(this, First.class.getName()).getComponent()
                .equals(new Intent().setClassName(getPackageName(), First.class.getName()).getComponent()))
            throw new IllegalStateException("指定元件名稱錯誤");
        if(!toString().equals(getClass().getName()+"@"+Integer.toHexString(hashCode())))
            throw new AssertionError("繼承的 Object.toString");
        if(getReferrer()!=null) throw new AssertionError("入口來源");
        android.content.res.TypedArray styled=obtainStyledAttributes(new int[]{android.R.attr.textColor});
        if(styled.getResources()!=getResources()) throw new AssertionError("樣式的來源資源");
        styled.recycle();
        android.content.res.Resources local=getResources();
        android.content.res.TypedArray viaTheme=local.newTheme().obtainStyledAttributes(new int[0]);
        if(viaTheme.getResources()!=local) throw new AssertionError("主題的來源資源");
        viaTheme.recycle();
        String summary=new Intent(Intent.ACTION_VIEW,android.net.Uri.parse("https://example.invalid/?q=private-query"))
                .setPackage("org.example.test").putExtra("param","private-data").toString();
        if(!summary.contains("act=android.intent.action.VIEW") || !summary.contains("pkg=org.example.test") ||
                !summary.contains("(has extras)") || summary.contains("private-")) throw new AssertionError("意圖的顯示資訊");
        Intent launcher=getIntent();
        super.onNewIntent(new Intent(Intent.ACTION_VIEW));
        if(getIntent()!=launcher) throw new AssertionError("新意圖回呼不能自行替換原始意圖");
        Bundle tags=new Bundle();
        tags.putString(Intent.EXTRA_REFERRER_NAME,"test://from-name");
        setIntent(new Intent().replaceExtras(tags));
        tags.clear();
        if(!"test://from-name".equals(getReferrer().toString())) throw new AssertionError("文字來源與額外資料快照");
        android.net.Uri explicit=android.net.Uri.parse("test://from-uri");
        getIntent().putExtra(Intent.EXTRA_REFERRER,explicit);
        if(!explicit.equals(getReferrer())) throw new AssertionError("網址來源優先");
        getIntent().replaceExtras((Bundle)null);
        if(getReferrer()!=null) throw new AssertionError("移除額外資料");
        setIntent(launcher);
        Intent source = new Intent(Intent.ACTION_VIEW, android.net.Uri.parse("test://demo/a%2Fb"));
        source.addCategory("first");
        Intent copy = new Intent(source);
        Intent rich=new Intent(copy).putExtra("private","不應被複製").setFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        rich.setSelector(new Intent("org.example.SELECT"));
        Intent filtered=rich.cloneFilter();
        Intent.FilterComparison originalKey=new Intent.FilterComparison(rich);
        Intent.FilterComparison cloneKey=new Intent.FilterComparison(filtered);
        java.util.HashMap<Intent.FilterComparison,String> filters=new java.util.HashMap<>();
        filters.put(originalKey,"match");
        if(filtered==rich || filtered.getExtras()!=null || filtered.getSelector()!=null || filtered.getFlags()!=0
                || !rich.filterEquals(filtered) || rich.filterEquals(null) || filtered.filterHashCode()!=rich.filterHashCode()
                || originalKey.getIntent()!=rich || !cloneKey.equals(originalKey) || cloneKey.hashCode()!=rich.filterHashCode()
                || !"match".equals(filters.get(cloneKey)))
            throw new AssertionError("Intent 篩選條件快照與索引");
        filtered.removeCategory("first");
        if(!rich.hasCategory("first") || rich.filterEquals(filtered) || originalKey.equals(cloneKey))
            throw new AssertionError("篩選條件的類別必須獨立");
        source.removeCategory("first");
        source.setType("text/plain");
        if (source.getData() != null || source.getCategories() != null
                || !copy.getCategories().contains("first") || !"test".equals(copy.getScheme())
                || !"test://demo/a%2Fb".equals(copy.getDataString()))
            throw new IllegalStateException("Intent 資料與類別快照錯誤");
        if (getIntent() != getIntent() || !Intent.ACTION_MAIN.equals(getIntent().getAction()))
            throw new IllegalStateException("入口 Intent 錯誤");
        try {
            startActivity(new Intent(this, Hidden.class));
            throw new IllegalStateException("清單外的 Activity 不應被開啟");
        } catch (ActivityNotFoundException expected) {
            step(0, 1);
        }
        root = new View(this);
        root.setId(0x5001);
        final int[] initResult = {42};
        android.speech.tts.TextToSpeech speech = new android.speech.tts.TextToSpeech(this,
            new android.speech.tts.TextToSpeech.OnInitListener(){
                public void onInit(int status) { initResult[0]=status; }
            });
        if(initResult[0]!=android.speech.tts.TextToSpeech.ERROR || speech.isSpeaking() ||
           speech.getVoice()!=null || speech.isLanguageAvailable(java.util.Locale.US)!=-2 ||
           speech.speak("test",0,null,"one")!=-1) throw new AssertionError("無合成引擎時的語音回呼");
        speech.shutdown();
        testServices();
        testResultReceivers();
        testOrderedBroadcast();
        Storage.exercise(this);
        Annotations.exercise();
        RuntimeChecks.exercise(this);
        android.animation.TimeAnimator timer=new android.animation.TimeAnimator();
        timer.setTimeListener(new android.animation.TimeAnimator.TimeListener(){
            public void onTimeUpdate(android.animation.TimeAnimator a,long total,long delta){
                if (timeEvents++!=0 || total!=0L || delta!=0L || !a.isRunning())
                    throw new AssertionError("畫格時鐘初始狀態");
                a.cancel();
            }
        });
        timer.start();
        final View animated = new View(this);
        animated.setRotation(25f);
        android.view.ViewPropertyAnimator motion = animated.animate();
        if (motion!=animated.animate() || motion.setDuration(48).setStartDelay(7).getDuration()!=48L ||
                motion.getStartDelay()!=7L) throw new IllegalStateException("動畫控制器與時間");
        motion.alpha(0.25f).withEndAction(new Runnable(){
            public void run(){throw new AssertionError("已取消的結束動作");}
        }).start();
        motion.cancel();
        motion.setListener(new android.animation.AnimatorListenerAdapter(){
            public void onAnimationStart(android.animation.Animator a){ motionEvents+=10; }
            public void onAnimationEnd(android.animation.Animator a){ motionEvents+=100; }
        }).withStartAction(new Runnable(){public void run(){motionEvents++;}})
          .withLayer().alpha(0.75f).rotationBy(15f).withEndAction(new Runnable(){
            public void run(){
                if(motionEvents!=111 || animated.getLayerType()!=View.LAYER_TYPE_NONE ||
                        animated.getRotation()!=40f || animated.getAlpha()!=0.75f)
                    throw new AssertionError("屬性或回呼順序錯誤");
                motionEvents+=1000;
            }
        }).start();
        root.addOnLayoutChangeListener(new View.OnLayoutChangeListener(){
            public void onLayoutChange(View v,int l,int t,int r,int b,int oldL,int oldT,int oldR,int oldB){
                if(!v.isInLayout() || animated.isInLayout()) throw new AssertionError("排版中只包含已掛接的檢視");
                layoutObserved=true;
            }
        });
        android.graphics.drawable.ColorDrawable rear=new android.graphics.drawable.ColorDrawable(0xff102030);
        android.graphics.drawable.ColorDrawable front=new android.graphics.drawable.ColorDrawable(0);
        root.setBackground(rear);
        root.setForeground(front);
        if(rear.getCallback()!=root||front.getCallback()!=root)throw new AssertionError("檢視圖示回呼");
        Runnable shared=new Runnable(){public void run(){drawableCalls++;}};
        Runnable canceled=new Runnable(){public void run(){throw new AssertionError("圖示回呼應已取消");}};
        rear.scheduleSelf(shared,0);
        front.scheduleSelf(shared,0);
        rear.scheduleSelf(canceled,0);
        front.scheduleSelf(canceled,0);
        root.unscheduleDrawable(rear);
        front.unscheduleSelf(canceled);
        root.setOnClickListener(this);
        setContentView(root);
        FrameTask task = new FrameTask(this);
        root.postOnAnimation(task);
        root.removeCallbacks(task);
        root.postOnAnimation(task);
    }

    static final class RecyclingGroup extends android.widget.FrameLayout {
        int added, removed;
        RecyclingGroup(Activity ctx) {super(ctx);}
        public void onViewAdded(View v) { added++; }
        public void onViewRemoved(View v) { removed++; }
        void reorder(View v) {
            detachViewFromParent(0);
            if(v.getParent()!=null || !v.isAttachedToWindow() || getChildCount()!=0)
                throw new AssertionError("暫時移除期間的父容器及視窗");
            attachViewToParent(v,-1,v.getLayoutParams());
            detachViewFromParent(v);
            attachViewToParent(v,0,v.getLayoutParams());
            detachViewsFromParent(0,1);
            attachViewToParent(v,0,v.getLayoutParams());
            if(v.getParent()!=this || !v.isAttachedToWindow() || added!=1 || removed!=0)
                throw new AssertionError("重新掛接不應重複通知");
        }
        void discard(View v) {
            detachAllViewsFromParent();
            removeDetachedView(v,false);
            if(v.isAttachedToWindow() || removed!=1) throw new AssertionError("完成移除應解除視窗");
        }
    }

    private int deliveries,ordered;
    private boolean emptyResult;
    private void testOrderedBroadcast(){
        sendOrderedBroadcast(new Intent("org.example.NO_TARGET"),null,new android.content.BroadcastReceiver(){
            public void onReceive(android.content.Context ctx, Intent event){
                if(getResultCode()!=4 || !"initial".equals(getResultData())) throw new AssertionError("空廣播初始結果");
                emptyResult=true;
            }
        },null,4,"initial",null);
        String action="org.example.TEST_ORDER";
        android.content.BroadcastReceiver receiver=new android.content.BroadcastReceiver(){
            public void onReceive(android.content.Context ctx,Intent intent){
                if(!isOrderedBroadcast() || getResultCode()!=6 || ordered!=0)throw new AssertionError("廣播派送順序");
                getResultExtras(true).putInt("id",7);
                setResultCode(9);
                abortBroadcast();
                ordered=1;
            }
        };
        android.content.BroadcastReceiver skipped=new android.content.BroadcastReceiver(){
            public void onReceive(android.content.Context ctx,Intent intent){throw new AssertionError("廣播應已中止");}
        };
        android.content.IntentFilter high=new android.content.IntentFilter(action);
        high.setPriority(5);
        registerReceiver(skipped,new android.content.IntentFilter(action));
        registerReceiver(receiver,high);
        sendOrderedBroadcast(new Intent(action),null,new android.content.BroadcastReceiver(){
            public void onReceive(android.content.Context ctx, Intent event){
                if(ordered!=1 || getResultCode()!=9 || getResultExtras(false).getInt("id")!=7)
                    throw new AssertionError("廣播結果未傳回");
                ordered=2;
                unregisterReceiver(skipped);
                unregisterReceiver(receiver);
            }
        },null,6,null,null);
    }
    private void testResultReceivers() {
        final Bundle payload=new Bundle();
        payload.putInt("n",7);
        class Receiver extends android.os.ResultReceiver {
            Receiver(android.os.Handler h) {super(h);}
            @Override protected void onReceiveResult(int code, Bundle data) {
                if(data.getInt("n")!=7 || code!=deliveries+1) throw new AssertionError("回傳狀態或順序錯誤");
                deliveries++;
            }
        }
        new Receiver(null).send(1,payload);
        new Receiver(new android.os.Handler(getMainLooper())).send(2,payload);
        getMainExecutor().execute(()->{if(deliveries!=2)throw new AssertionError("主佇列順序"); deliveries++;});
        if(deliveries!=1) throw new AssertionError("派送時機錯誤");
    }
    private boolean layoutObserved;
    private int motionEvents, timeEvents;
    public void onClick(View view) {
        if (ordered!=2 || !emptyResult) throw new AssertionError("未完成有序廣播");
        if (deliveries!=3) throw new AssertionError("主執行緒未收到工作");
        if (timeEvents!=1) throw new AssertionError("畫格時鐘應只呼叫一次");
        if (!view.isShown() || view.getWindowVisibility()!=View.VISIBLE) throw new AssertionError("已掛載的檢視應可見");
        view.setFocusableInTouchMode(true);
        final View[] focusPair = new View[2];
        android.view.ViewTreeObserver.OnGlobalFocusChangeListener globalFocus=(old,next)->{
            focusPair[0]=old;
            focusPair[1]=next;
        };
        view.getViewTreeObserver().addOnGlobalFocusChangeListener(globalFocus);
        if (!view.requestFocus() || getCurrentFocus()!=view || getWindow().getCurrentFocus()!=view)
            throw new AssertionError("Activity 與視窗焦點應一致");
        if(focusPair[1]!=view) throw new AssertionError("未回報焦點取得");
        view.clearFocus();
        view.getViewTreeObserver().removeOnGlobalFocusChangeListener(globalFocus);
        if(focusPair[0]!=view || focusPair[1]!=null) throw new AssertionError("未回報焦點清除");
        if(getCurrentFocus()!=null || getWindow().getCurrentFocus()!=null)
            throw new AssertionError("失焦後不應留有視窗焦點");
        android.app.Dialog extraWindow = new android.app.Dialog(this);
        View extraFocus = new View(this);
        extraFocus.setFocusableInTouchMode(true);
        extraWindow.setContentView(extraFocus);
        extraWindow.show();
        if (!extraFocus.requestFocus() || extraWindow.getCurrentFocus()!=extraFocus ||
                extraWindow.getWindow().getCurrentFocus()!=extraFocus || getCurrentFocus()!=null)
            throw new AssertionError("對話框焦點不應成為背景 Activity 的焦點");
        extraFocus.clearFocus();
        extraWindow.dismiss();
        if (!layoutObserved || view.isInLayout()) throw new AssertionError("排版回呼應已結束");
        if (motionEvents!=1111) throw new IllegalStateException("屬性動畫尚未結束 "+motionEvents);
        if (PlatformChecks.mediaEvents!=11) throw new AssertionError("媒體指令和銷毀事件");
        if (PlatformChecks.surfaceEvents!=22) throw new IllegalStateException("兩個畫格與兩份像素副本");
        if (boundEvents!=1111111 || serviceStarts!=2) throw new AssertionError("服務生命週期 "+boundEvents);
        if (PlatformChecks.asyncEvents!=1112) throw new IllegalStateException("非同步結果 "+PlatformChecks.asyncEvents);
        if (PlatformChecks.accountEvents!=2) throw new IllegalStateException("帳戶回呼次數");
        if (PlatformChecks.audioFocusEvents!=2) throw new IllegalStateException("音訊焦點遺失與恢復");
        if (PlatformChecks.audioEvents!=1) throw new IllegalStateException("混音器回呼取消和重複註冊");
        if (PlatformChecks.localBroadcasts!=1) throw new IllegalStateException("本機廣播派送次數不符");
        if (!posted) throw new IllegalStateException("沒有收到動畫回呼");
        if (drawableCalls!=1) throw new IllegalStateException("圖示回呼次數 "+drawableCalls);
        if (postedResumes != visits + 1) throw new AssertionError("操作前尚未完成恢復");
        android.view.ViewGroup window = (android.view.ViewGroup) getWindow().getDecorView();
        RecyclingGroup group = new RecyclingGroup(this);
        final StringBuilder events = new StringBuilder();
        View leaf = new View(this);
        group.addView(leaf);
        View.OnAttachStateChangeListener recorder = new View.OnAttachStateChangeListener() {
            public void onViewAttachedToWindow(View v) { events.append(v == leaf ? "B" : "A"); }
            public void onViewDetachedFromWindow(View v) { events.append(v == leaf ? "b" : "a"); }
        };
        group.addOnAttachStateChangeListener(recorder);
        leaf.addOnAttachStateChangeListener(recorder);
        window.addView(group);
        if (!leaf.isAttachedToWindow() || !"AB".equals(events.toString()))
            throw new AssertionError("子樹須同步掛接");
        group.reorder(leaf);
        if (!"AB".equals(events.toString())) throw new AssertionError("暫時移除期間不解除視窗");
        window.startViewTransition(group);
        window.removeView(group);
        if (!leaf.isAttachedToWindow()) throw new AssertionError("轉場中需保留子樹");
        window.endViewTransition(group);
        window.addView(group);
        window.removeView(group);
        if (leaf.isAttachedToWindow() || !"ABbaABba".equals(events.toString()))
            throw new AssertionError("子樹解除與重新掛接的順序");
        window.addView(group);
        group.discard(leaf);
        window.removeView(group);
        if (!"ABbaABbaABba".equals(events.toString())) throw new AssertionError("最後釋放子檢視");
        if (InfoProvider.inserts!=1 || InfoProvider.deletes!=2) throw new AssertionError("近期查詢保存與清除");
        step(2, 3);
        Intent message = new Intent(this, Next.class).putExtra("value", 23);
        if (visits == 0) getApplication().registerActivityLifecycleCallbacks(new Observer());
        startActivityForResult(message, 17);
        // 驗證排入的 Intent 不會被呼叫者後續修改。
        message.putExtra("value", 42);
        step(3, 4);
    }

    protected void onPause() {
        super.onPause();
        if (!isFinishing()) step(4, 5);
    }

    protected void onStop() {
        super.onStop();
        if (!isFinishing()) step(7, 8);
    }

    protected void onRestart() {
        super.onRestart();
        step(9, 10);
    }

    protected void onStart() {
        super.onStart();
        if (phase != 1) step(10, 11);
    }

    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (Observer.created != visits + 1) throw new AssertionError("應送出一次 Activity 建立通知");
        if (request != 17) throw new IllegalStateException("請求代碼錯誤");
        if (visits == 0) {
            if (result != RESULT_OK || !data.hasExtra("answer")
                    || data.getIntExtra("answer", 0) != 46)
                throw new IllegalStateException("回傳資料錯誤");
            root.setBackgroundColor(0xff202020);
            root.setForeground(new Drawable(){
                public void draw(android.graphics.Canvas canvas){
                    if(getBounds().width()<=0 || getCallback()!=root) throw new AssertionError("前景範圍與回呼");
                    canvas.drawColor(0xff11cc44);
                }
                public int getOpacity(){return android.graphics.PixelFormat.OPAQUE;}
                public void setAlpha(int value){}
                public void setColorFilter(android.graphics.ColorFilter filter){}
            });
        } else {
            if (result != RESULT_CANCELED || data != null)
                throw new IllegalStateException("取消結果錯誤");
            Drawable oldFront=root.getForeground();
            root.setForeground(null);
            if(oldFront.getCallback()!=null) throw new AssertionError("移除前景回呼");
            root.setBackgroundColor(0xff6633cc);
        }
        visits++;
        step(11, 12);
    }

    protected void onResume() {
        super.onResume();
        testTheme(this, true);
        if (getWindow().peekDecorView() == null || getWindow().getDecorView() != getWindow().peekDecorView())
            throw new AssertionError("視窗應保留已建立的根檢視");
        reportFullyDrawn();
        if (phase == 1) step(1, 2);
        else step(12, 13);
    }

    private static final class Observer implements android.app.Application.ActivityLifecycleCallbacks {
        static int created;
        public void onActivityPreCreated(Activity a, Bundle state) {
            throw new AssertionError("Android 9 不派送建立前回呼");
        }
        public void onActivityCreated(Activity a, Bundle state) { if (a instanceof Next) created++; }
        public void onActivityPostCreated(Activity a, Bundle state) {
            throw new AssertionError("Android 9 不派送建立後回呼");
        }
        public void onActivityStarted(Activity a) {}
        public void onActivityResumed(Activity a) {}
        public void onActivityPaused(Activity a) {}
        public void onActivityStopped(Activity a) {}
        public void onActivitySaveInstanceState(Activity a, Bundle state) {}
        public void onActivityDestroyed(Activity a) {}
    }
    static int holderEvents;
    protected void onDestroy() {
        super.onDestroy();
        if (holderEvents != 111) throw new AssertionError("畫面生命週期 " + holderEvents);
    }

    public static final class Hidden extends Activity {}

    // 類別名稱與 Android 元件型別刻意不一致。
    static final class PlainButton extends View {
        PlainButton(Activity activity) { super(activity); }
    }
    static final class Action extends android.widget.Button {
        Action(Activity activity) { super(activity); }
    }

    public static final class Next extends Activity implements View.OnClickListener {
        private final View[] tiles = new View[12];
        private int declined, backEvents;
        private boolean checkBack;
        public void onCreate(Bundle state) {
            super.onCreate(state);
            if(isTaskRoot() || isChild() || getParent()!=null || getCallingActivity()==null ||
                    !First.class.getName().equals(getCallingActivity().getClassName()) ||
                    !("android-app://"+getPackageName()).equals(getReferrer().toString()) ||
                    !getPackageName().equals(getCallingPackage()))
                throw new IllegalStateException("第二頁的呼叫者與工作狀態");
            step(5, 6);
            android.widget.FrameLayout root = new android.widget.FrameLayout(this) {
                { setChildrenDrawingOrderEnabled(true); }
                private android.graphics.Canvas drawing;
                private int requests;
                @Override protected void dispatchDraw(android.graphics.Canvas canvas) {
                    drawing=canvas;
                    requests=0;
                    super.dispatchDraw(canvas);
                    drawing=null;
                    if(requests!=getChildCount()) throw new AssertionError("每個子檢視都要在畫布啟用期間決定繪製順序");
                }
                @Override protected int getChildDrawingOrder(int count,int position) {
                    if(drawing==null || requests++!=position) throw new AssertionError("必須在 dispatchDraw 內依序查詢繪製順序");
                    if(position==0) drawing.drawColor(0xffee9900);
                    if(!isChildrenDrawingOrderEnabled()||count!=getChildCount()) throw new AssertionError("繪製順序參數錯誤");
                    return count-1-position;
                }
            };
            root.setBackgroundColor(0xffee9900);
            android.widget.RelativeLayout relations=new android.widget.RelativeLayout(this);
            View anchor=new View(this), removed=new View(this), after=new View(this);
            anchor.setId(0x6211); removed.setId(0x6212); after.setId(0x6213);
            removed.setVisibility(View.GONE);
            android.widget.RelativeLayout.LayoutParams right=new android.widget.RelativeLayout.LayoutParams(8,6);
            right.addRule(android.widget.RelativeLayout.RIGHT_OF,removed.getId());
            right.addRule(android.widget.RelativeLayout.CENTER_VERTICAL);
            right.setMargins(3,0,0,0);
            relations.addView(after,right);
            android.widget.RelativeLayout.LayoutParams hiddenRule=new android.widget.RelativeLayout.LayoutParams(8,6);
            hiddenRule.addRule(android.widget.RelativeLayout.RIGHT_OF,anchor.getId());
            relations.addView(removed,hiddenRule);
            android.widget.RelativeLayout.LayoutParams centerRule=new android.widget.RelativeLayout.LayoutParams(12,10);
            centerRule.addRule(android.widget.RelativeLayout.CENTER_IN_PARENT);
            relations.addView(anchor,centerRule);
            View fallback=new PlainButton(this);
            Action action=new Action(this);
            if (fallback.isClickable() || !action.isClickable()) throw new AssertionError("按鈕繼承關係");
            action.setId(0x6216);
            android.widget.Button original=new android.widget.Button(this);
            original.setId(0x6217);
            relations.addView(action,new android.widget.RelativeLayout.LayoutParams(44,16));
            relations.addView(original,new android.widget.RelativeLayout.LayoutParams(44,16));
            fallback.setId(0x6214);
            android.widget.RelativeLayout.LayoutParams missing=new android.widget.RelativeLayout.LayoutParams(10,7);
            missing.addRule(android.widget.RelativeLayout.START_OF,removed.getId());
            missing.addRule(android.widget.RelativeLayout.ABOVE,0x6215);
            missing.alignWithParent=true;
            missing.setMargins(0,0,3,2);
            relations.addView(fallback,new android.widget.RelativeLayout.LayoutParams(missing));
            root.addView(relations,new android.widget.FrameLayout.LayoutParams(100,24,android.view.Gravity.TOP|android.view.Gravity.LEFT));
            for (int i=0;i<tiles.length;i++){
                android.widget.FrameLayout cell=new android.widget.FrameLayout(this){
                    @Override protected void onLayout(boolean changed,int l,int t,int r,int b){
                        getChildAt(0).layout(1,1,3,4);
                    }
                };
                tiles[i]=new View(this);
                cell.addView(tiles[i]);
                root.addView(cell,new android.widget.FrameLayout.LayoutParams(6,6));
            }
            if (Observer.created==0) {
                ImageView tinted=new ImageView(this);
                tinted.setImageResource(R.drawable.icon);
                android.widget.FrameLayout.LayoutParams iconSize=new android.widget.FrameLayout.LayoutParams(8,8,android.view.Gravity.CENTER);
                iconSize.rightMargin=2;
                root.addView(tinted,iconSize);
                View behind=new View(this);
                behind.setBackgroundColor(0xff00cc00);
                root.addView(behind,new android.widget.FrameLayout.LayoutParams(8,8,android.view.Gravity.CENTER));
            } else {
                android.view.SurfaceView output = new android.view.SurfaceView(this);
                android.view.SurfaceHolder holder = output.getHolder();
                if (holder != output.getHolder() || holder.getSurface().isValid()) throw new AssertionError("畫面尚未掛接");
                holder.setFixedSize(9, 5);
                holder.setFormat(android.graphics.PixelFormat.RGBA_8888);
                android.view.SurfaceHolder.Callback listener = new android.view.SurfaceHolder.Callback() {
                    public void surfaceCreated(android.view.SurfaceHolder h) {
                        if (!h.isCreating() || !h.getSurface().isValid()) throw new AssertionError("畫面無效");
                        holderEvents++;
                    }
                    public void surfaceChanged(android.view.SurfaceHolder h, int format, int w, int height) {
                        if (holderEvents != 1 || w != 9 || height != 5 || format != 1 || h.getSurfaceFrame().width() != 9)
                            throw new AssertionError("畫面尺寸或順序不符");
                        android.graphics.Canvas canvas = h.lockCanvas();
                        canvas.drawColor(0xff3a6b9c);
                        h.unlockCanvasAndPost(canvas);
                        holderEvents+=10;
                    }
                    public void surfaceDestroyed(android.view.SurfaceHolder h) {
                        if (!h.getSurface().isValid()) throw new AssertionError("過早釋放畫面");
                        holderEvents+=100;
                    }
                };
                holder.addCallback(listener);
                holder.addCallback(listener);
                output.setZOrderOnTop(true);
                root.addView(output, new android.widget.FrameLayout.LayoutParams(36,20,android.view.Gravity.CENTER));
                // 另一個控制項後加入且覆蓋中心點。中心仍須是 Surface 的像素。
                View underSurface=new View(this);
                underSurface.setBackgroundColor(0xffef0102);
                root.addView(underSurface,new android.widget.FrameLayout.LayoutParams(10,10,android.view.Gravity.CENTER));
            }
            View observer = new View(this) {
                public boolean onTouchEvent(android.view.MotionEvent e) {
                    if(e.getActionMasked()!=0) throw new AssertionError("未接手 DOWN 不應收到後續事件");
                    declined++;
                    return false;
                }
            };
            root.addView(observer, new android.widget.FrameLayout.LayoutParams(42,40,android.view.Gravity.CENTER));
            root.setOnClickListener(this);
            setContentView(root);
            if (Observer.created!=0) {
                checkBack=true;
                root.setFocusableInTouchMode(true);
                root.setOnKeyListener(new View.OnKeyListener(){
                    public boolean onKey(View source,int key,android.view.KeyEvent event){
                        if (key!=android.view.KeyEvent.KEYCODE_BACK || event.getKeyCode()!=key ||
                            event.getAction()!=backEvents++ || event.getRepeatCount()!=0)
                            throw new AssertionError("返回鍵事件順序");
                        return false;
                    }
                });
                if (!root.requestFocus()) throw new AssertionError("返回鍵測試未取得焦點");
            }
        }

        protected void onResume() {
            super.onResume();
            testTheme(this, false);
            step(6, 7);
        }

        public void onClick(View view) {
            if (declined!=1) throw new AssertionError("子檢視拒絕觸控後應由父檢視接手");
            for(View tile:tiles){
                if(tile.getWidth()!=2 || tile.getHeight()!=3)
                    throw new AssertionError("同一輪的所有分支均應收到子檢視配置");
            }
            int value = getIntent().getIntExtra("value", -1);
            setResult(RESULT_OK, new Intent().putExtra("answer", 2 * value));
            try {
                finishAffinity();
                throw new AssertionError("已設定結果不可一起關閉");
            } catch (IllegalStateException expected) {}
            finish();
        }

        protected void onPause() {
            super.onPause();
            if (checkBack && backEvents!=2) throw new AssertionError("未收到按下及放開");
            if (!isFinishing()) throw new IllegalStateException("子頁面尚未結束");
            step(8, 9);
        }

        protected void onDestroy() {
            super.onDestroy();
            step(13, 2);
        }
    }
}

final class InfoProvider extends android.content.ContentProvider {
    static int inserts,deletes;
    public boolean onCreate(){return true;}
    public String getType(android.net.Uri u){return null;}
    public android.database.Cursor query(android.net.Uri u,String[] a,String s,String[] b,String o){return null;}
    public int update(android.net.Uri u,android.content.ContentValues v,String s,String[] a){return 0;}
    public android.net.Uri insert(android.net.Uri u,android.content.ContentValues v){
        if(!"org.example.aux".equals(u.getAuthority()) || !"/suggestions".equals(u.getPath()) ||
            !"橘子".equals(v.getAsString("query")) || !"橘子".equals(v.getAsString("display1")) ||
            !"水果".equals(v.getAsString("display2")) || ((Long)v.get("date")).longValue()<=0)
            throw new AssertionError("近期查詢資料");
        inserts++;
        return null;
    }
    public int delete(android.net.Uri u,String s,String[] a){
        if(deletes==0?s!=null:!s.contains("OFFSET 250")) throw new AssertionError("歷史筆數限制");
        deletes++;
        return 0;
    }
}
