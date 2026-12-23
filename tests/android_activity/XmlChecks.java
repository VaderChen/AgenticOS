package org.example.navigation;

import android.app.Activity;
import android.content.res.Resources;
import android.content.res.TypedArray;
import android.content.res.XmlResourceParser;
import android.util.AttributeSet;
import android.util.Xml;
import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserException;
import static org.example.navigation.Storage.check;

final class XmlChecks {
    static final String ANDROID = "http://schemas.android.com/apk/res/android";
    static void reused(Activity ctx){
        android.view.LayoutInflater inflater=android.view.LayoutInflater.from(ctx);
        android.widget.FrameLayout target=new android.widget.FrameLayout(ctx);
        check(inflater.inflate(R.layout.combined,target,true)==target && target.getChildCount()==2 &&
                target.getChildAt(0).getId()==R.id.first_merged && target.getChildAt(1).getId()==R.id.second_merged,
                "merge 子檢視直掛到外層");
        try{
            inflater.inflate(R.layout.combined,target,false);
            check(false,"merge 不可獨立存在");
        } catch(android.view.InflateException expected){}
        TypedArray choice=ctx.obtainStyledAttributes(R.style.Choice,new int[]{android.R.attr.entries,android.R.attr.entryValues});
        CharSequence[] labels=choice.getTextArray(0);
        check(labels.length==2 && "first".equals(labels[0]) && ctx.getString(R.string.language_probe).equals(labels[1])
                && choice.getTextArray(1)==null && labels[1].equals(ctx.getResources().getTextArray(R.array.labels)[1]),
                "樣式內文字陣列與語系參照");
        choice.recycle();
        TypedArray varied=ctx.getResources().obtainTypedArray(R.array.varied);
        check(varied.getResources()==ctx.getResources(),"混合陣列的來源資源");
        check(varied.length()==4 && varied.getDimensionPixelSize(0,-1)==13 &&
                varied.getResourceId(1,0)==R.color.theme_color && !varied.hasValue(2) &&
                varied.getInt(3,0)==8,"混合型別的陣列資源");
        varied.recycle();
        android.view.View reused=android.view.LayoutInflater.from(ctx).inflate(R.layout.reused,null);
        android.view.View one=reused.findViewById(R.id.local_one);
        android.view.View two=reused.findViewById(R.id.local_two);
        android.view.View three=reused.findViewById(R.id.local_three);
        check(one!=null && two!=null && three!=null && one!=two &&
                one.getVisibility()==android.view.View.INVISIBLE && two.getVisibility()==android.view.View.GONE &&
                three.getVisibility()==android.view.View.VISIBLE && one.getLayoutParams().width==31 &&
                one.getLayoutParams().height==13 && two.getLayoutParams().width==43 &&
                ((android.widget.FrameLayout.LayoutParams)one.getLayoutParams()).gravity==android.view.Gravity.BOTTOM,
                "重用版面的識別碼、顯示狀態與參數覆寫");
    }
    static void exercise(Activity ctx) throws Exception {
        Resources resources=ctx.getResources();
        check(resources.getResourceEntryName(R.style.Child).equals("Child") &&
                resources.getResourceName(R.style.Inherited).equals(ctx.getPackageName()+":style/Inherited") &&
                resources.getResourcePackageName(R.style.Main).equals(ctx.getPackageName()) &&
                resources.getResourceTypeName(R.xml.test).equals("xml") &&
                resources.getIdentifier("test","xml",ctx.getPackageName())==R.xml.test &&
                resources.getIdentifier(resources.getResourceName(R.style.Child),null,null)==R.style.Child &&
                resources.getIdentifier("absent","xml",ctx.getPackageName())==0 &&
                resources.getIdentifier("android:string/ok",null,null)==android.R.string.ok &&
                resources.getResourceName(android.R.string.ok).equals("android:string/ok"),"資源名稱與編號往返");
        try {
            resources.getResourceEntryName(0);
            check(false,"應拒絕無效資源編號");
        } catch(Resources.NotFoundException expected) { }
        android.view.ContextThemeWrapper themed = new android.view.ContextThemeWrapper(ctx,R.style.Child);
        android.util.TypedValue title = new android.util.TypedValue();
        Resources.Theme selected = themed.getTheme();
        check(selected.resolveAttribute(android.R.attr.windowNoTitle,title,true) && title.data==0, "包裝環境主題");
        int[] styleKey={android.R.attr.textAppearance};
        TypedArray custom=selected.obtainStyledAttributes(styleKey);
        check(custom.getResourceId(0,-1)==R.style.LabelChild,"應用文字樣式優先");
        custom.recycle();
        TypedArray defaults=ctx.obtainStyledAttributes(styleKey);
        int appearance=defaults.getResourceId(0,-1);
        defaults.recycle();
        check(appearance==android.R.style.TextAppearance_Material,"系統文字樣式");
        TypedArray textStyle=ctx.getTheme().obtainStyledAttributes(appearance,
                new int[]{android.R.attr.textSize,android.R.attr.textColor,android.R.attr.fontFamily});
        check(textStyle.getDimensionPixelSize(0,-1)==14 && textStyle.getColorStateList(1)!=null &&
                "sans-serif".equals(textStyle.getString(2)),"系統文字樣式內容");
        check(textStyle.getFont(2)==null,"字族名稱不可視為字型檔案");
        textStyle.recycle();
        TypedArray fileStyle=ctx.obtainStyledAttributes(R.style.WithFont,new int[]{android.R.attr.fontFamily});
        android.graphics.Typeface face=fileStyle.getFont(0);
        check(face!=null && !face.isItalic() && face.getWeight()==400 &&
                face==resources.getFont(R.font.family) && resources.getFont(R.font.sample)!=null,"字型資源與字族快取");
        fileStyle.recycle();
        java.io.File localFont=new java.io.File(ctx.getCacheDir(),"font-copy.ttf");
        try(java.io.InputStream input=ctx.getAssets().open("fonts/test.ttf");
            java.io.OutputStream output=new java.io.FileOutputStream(localFont)){
            byte[] buffer=new byte[32768];
            for(int n;(n=input.read(buffer))!=-1;)output.write(buffer,0,n);
        }
        android.graphics.fonts.Font.Builder fromDescriptor;
        try(android.os.ParcelFileDescriptor descriptor=ctx.getContentResolver().openFileDescriptor(android.net.Uri.fromFile(localFont),"r")){
            fromDescriptor=new android.graphics.fonts.Font.Builder(descriptor);
        }
        check(localFont.delete() && fromDescriptor.build().getStyle().getWeight()==400,"讀取套件私有字型後關閉描述符");
        android.graphics.fonts.Font normal=new android.graphics.fonts.Font.Builder(resources,R.font.sample).setWeight(400).build();
        android.graphics.fonts.Font heavy=new android.graphics.fonts.Font.Builder(normal).setWeight(700).setSlant(1).build();
        android.graphics.fonts.FontFamily familyBuilderResult=new android.graphics.fonts.FontFamily.Builder(normal).addFont(heavy).build();
        android.graphics.Typeface selectedFace=new android.graphics.Typeface.CustomFallbackBuilder(familyBuilderResult)
                .setStyle(heavy.getStyle()).build();
        check(familyBuilderResult.getSize()==2 && familyBuilderResult.getFont(1)==heavy
                && heavy.getStyle().getSlant()==1 && normal.getStyle().getWeight()==400 &&
                selectedFace.isItalic() && selectedFace.getWeight()==700,"自訂字族依字重與斜體建立字型");
        themed.setTheme(R.style.Main);
        check(selected==themed.getTheme() && selected!=ctx.getTheme() &&
                selected.resolveAttribute(android.R.attr.windowNoTitle,title,true) && title.data!=0, "動態套用主題");
        Resources.Theme overlay=resources.newTheme();
        overlay.applyStyle(R.style.Overlay,true);
        android.util.TypedValue resolved=new android.util.TypedValue();
        check(overlay.resolveAttribute(R.attr.inheritedStyle,resolved,true) &&
                resolved.type==android.util.TypedValue.TYPE_REFERENCE &&
                resolved.data==R.style.Inherited && resolved.resourceId==R.style.Inherited &&
                overlay.resolveAttribute(R.attr.fullStyle,resolved,true) &&
                resolved.type==android.util.TypedValue.TYPE_REFERENCE &&
                resolved.data==R.style.Child && resolved.resourceId==R.style.Child,"複合資源參照");
        XmlResourceParser file=resources.getXml(R.xml.test);
        XmlPullParser parser=file;
        AttributeSet attrs=Xml.asAttributeSet(parser);
        check(file==attrs && parser.getDepth()==0 && attrs.getAttributeCount()==-1 &&
                parser.getEventType()==XmlPullParser.START_DOCUMENT, "XML 初始狀態");
        check(parser.next()==XmlPullParser.START_DOCUMENT &&
                parser.nextTag()==XmlPullParser.START_TAG && parser.getDepth()==1, "XML 第一個標籤");
        parser.require(XmlPullParser.START_TAG,"","root");
        check("local".equals(attrs.getAttributeValue(null,"name")) &&
                "platform".equals(attrs.getAttributeValue(ANDROID,"name")) &&
                attrs.getAttributeBooleanValue(ANDROID,"enabled",false) &&
                attrs.getIdAttributeResourceValue(-1)==R.id.unit &&
                attrs.getAttributeIntValue(null,"absent",-7)==-7, "XML 名稱空間與型別");
        int matches=0;
        for (int i=0;i<attrs.getAttributeCount();i++) {
            if(attrs.getAttributeNameResource(i)==android.R.attr.name) {
                check("name".equals(attrs.getAttributeName(i)) &&
                        ANDROID.equals(parser.getAttributeNamespace(i)), "XML 屬性索引");
                matches++;
            }
        }
        check(matches==1, "XML 名稱空間隔離");
        int[] keys={android.R.attr.name,android.R.attr.enabled,android.R.attr.color};
        TypedArray root=resources.obtainAttributes(attrs,keys);
        int mode=android.content.pm.ActivityInfo.CONFIG_UI_MODE;
        check((root.getChangingConfigurations() & mode)!=0 && (root.peekValue(2).changingConfigurations & mode)!=0 &&
                root.getColor(2,0)==0xff334455, "配置變動與預設資源");
        XmlResourceParser vector=resources.getXml(R.drawable.icon);
        while(vector.next()!=XmlPullParser.START_TAG) {}
        TypedArray data=ctx.getTheme().obtainStyledAttributes(vector,
                new int[]{android.R.attr.width,android.R.attr.viewportWidth},0,0);
        check(data.getDimension(0,-1)==8 && data.getFloat(1,-1)==8, "向量圖片尺寸");
        data.recycle();
        check(vector.nextTag()==XmlPullParser.START_TAG && "path".equals(vector.getName()), "向量路徑");
        TypedArray path=resources.obtainAttributes(vector,new int[]{android.R.attr.fillColor,android.R.attr.pathData});
        check(path.getColorStateList(0).getDefaultColor()==0xff0000ff && path.peekValue(0).data==0xff0000ff &&
                path.getString(1).equals("M0,0 L8,0 L8,8 Z"), "向量路徑取色");
        path.recycle();
        vector.close();
        vector.close();
        check(vector.next()==XmlPullParser.END_DOCUMENT, "關閉 XML 後仍有內容");
        check(parser.nextTag()==XmlPullParser.START_TAG && parser.getDepth()==2 &&
                "child".equals(attrs.getAttributeValue(ANDROID,"name")), "第二層屬性");
        check("測試漢字".equals(parser.nextText()) && parser.getDepth()==2 &&
                attrs.getAttributeCount()==-1 && "entry".equals(parser.getName()), "XML 文字及深度");
        check(parser.nextTag()==XmlPullParser.START_TAG && parser.nextText().length()==0 &&
                parser.nextTag()==XmlPullParser.END_TAG && parser.getDepth()==1 &&
                parser.nextToken()==XmlPullParser.END_DOCUMENT && parser.getDepth()==0, "結束標籤");
        file.close();
        check(root.getBoolean(1,false) && "platform".equals(root.getString(0)), "屬性快照");
        root.recycle();
        XmlResourceParser layout=resources.getLayout(R.layout.factory);
        while(layout.next()!=XmlPullParser.START_TAG) {}
        try {
            layout.require(XmlPullParser.START_TAG,null,"other");
            throw new IllegalStateException("錯誤的 XML 標籤");
        } catch (XmlPullParserException expected) {}
        try {
            layout.getAttributeName(100);
            throw new IllegalStateException("XML 屬性越界");
        } catch (IndexOutOfBoundsException expected) {}
        layout.close();
    }
}
