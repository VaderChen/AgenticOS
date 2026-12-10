// 在面板的實體畫素座標上算球面、傾斜光環與霧帶，保留桌面上的視窗遮蔽。
vec3 orbColor(uint c) { return vec3(channels(c))/255.0; }
float fog(float distance, float width) {
    float v = clamp(1.0-abs(distance)/width,0.0,1.0);
    return v*v;
}
struct RibbonColumn {
    float fade, center, fold, width;
    vec3 tint;
};
RibbonColumn ribbonColumn(float px, float loud, float time, vec3 a, vec3 b, vec3 c) {
    RibbonColumn col;
    col.fade=clamp((235.0-abs(px))/85.0,0.0,1.0);
    col.center=sin(px*0.02148+time)*(22.0+loud/5.0)
              +sin(px*0.03528-time/2.0+1.35)*8.0;
    col.fold=sin(px*0.02454-time+1.89)*(12.0+loud/8.0);
    col.width=12.0+6.4*(1.0+sin(px*0.02454+time))+loud/10.0;
    float x=clamp((px+210.0)/210.0+sin(time+px*0.00614)*0.125,0.0,2.0);
    col.tint=x<1.0?mix(a,b,x):mix(b,c,x-1.0);
    return col;
}
vec3 ribbonLight(float y, RibbonColumn col, vec3 a, vec3 c) {
    float fade=col.fade*clamp((92.0-abs(y))/25.5,0.0,1.0);
    float d=y-col.center, fold=col.fold, width=col.width;
    vec3 tint=col.tint;
    return vec3(7,12,25)/255.0+fade*(
          fog(d,52.0)*0.62*tint+fog(d-fold,width)*0.86*tint
        + fog(d-fold+width/4.0,4.0)*1.16*mix(tint,vec3(1),0.28)
        + fog(d+fold,width+8.0)*0.52*mix(tint,a,0.31)
        + fog(d+fold+width/3.0,5.0)*0.57*mix(tint,c,0.35));
}
vec3 voiceRibbon(vec2 p, float loud, float time, vec3 a, vec3 b, vec3 c) {
    return ribbonLight(p.y,ribbonColumn(p.x,loud,time,a,b,c),a,c);
}
vec3 sphereAndRing(vec2 p, float radius, float ring, float px, vec3 mist,
                   vec3 a, vec3 b, vec3 c, float loud, float time) {
    float d=length(p), e=length(vec2(p.x,(p.y-p.x/11.0)*3.0));
    float halo=fog(e-ring,24.0);
    vec3 outside=mist+halo*(0.50+loud/300.0)*c
                     +fog(e-ring,5.0)*0.67*mix(c,vec3(1),0.24);
    float coverage=1.0-smoothstep(-0.65*px,0.65*px,d-radius);
    if(coverage<=0.0)return outside;
    float z=sqrt(max(0.0,radius*radius-dot(p,p)));
    float lighting=clamp((z*5.0-p.x*2.0-p.y*3.0)/(radius*7.0)*0.83+0.14,0.0,1.0);
    vec3 pearl=mix(b,vec3(0.81,0.91,0.96),0.49);
    vec3 surface=mix(vec3(0.063,0.10,0.20),mix(a,b,0.39),lighting);
    surface+=pow(1.0-z/radius,2.0)*0.75*mix(a,vec3(0.91,0.96,1),0.43);
    surface+=fog(p.y+p.x/4.0-sin(time+p.x*0.025)*2.6+radius/3.0,10.0)*z/(radius*3.0)*pearl;
    vec2 glint=p+vec2(radius/3.0,radius/2.0);
    surface+=fog(glint.x*glint.x+2.0*glint.y*glint.y,radius*radius/4.0)*0.5*pearl;
    surface+=smoothstep(-px,px,p.y-p.x/11.0)*halo*0.25*c;
    return mix(outside,surface,coverage);
}
vec3 orbMist(vec2 p, float loud, float time, vec3 a, vec3 b, vec3 c) {
    float fade=clamp((235.0-abs(p.x))/85.0,0.0,1.0);
    float center=sin(p.x*0.01227+time)*(11.0+loud/8.0)
               +sin(p.x*0.02454+time/2.0)*5.0-p.x/25.0;
    float fold=sin(p.x*0.01227-2.0*time+1.28)*(9.0+loud/9.0);
    float width=12.0+6.4*(1.0+sin(p.x*0.02454+time))+loud/10.0;
    float pos=clamp((p.x+210.0)/210.0+sin(time+p.x*0.00614)*0.125,0.0,2.0);
    vec3 tint=pos<1.0?mix(a,b,pos):mix(b,c,pos-1.0);
    vec3 mist=vec3(7,12,25)/255.0;
    mist+=fade*(fog(p.y-center,44.0+loud/7.0)*(0.34+loud/500.0)*tint
              +fog(p.y-center-fold,width)*0.67*tint
              +fog(p.y-center-fold+width/3.0,4.0+loud/20.0)*0.33*mix(tint,vec3(1),0.29)
              +fog(p.y-center+fold+6.0,9.0)*0.33*mix(tint,a,0.33));
    mist+=fog(p.x+55.0-sin(time)*21.0,38.0)*fog(p.y-center-fold,22.0)*b;
    mist+=fog(p.x-113.0+sin(time+0.74)*21.0,69.0)*fog(p.y-center+fold-7.0,29.0)*0.73*c;
    return mist;
}
vec3 orbSurface(vec2 p, vec2 stepSize, vec3 mist, float loud, float time, vec3 a, vec3 b, vec3 c) {
    float px=max(stepSize.x,stepSize.y);
    float radius=34.0+loud/12.0,ring=62.0+sin(time+p.x/123.0)*2.56+loud/9.0;
    vec3 light=mist;
    if(abs(p.x)<99.0 && abs(p.y)<radius+4.0*px+3.0) {
        float edge=abs(length(p)-radius);
        float ringEdge=abs(length(vec2(p.x,(p.y-p.x/11.0)*3.0))-ring);
        if(edge<2.0*px || ringEdge<4.0*px) {
            // 旋轉網格的四個子畫素樣本僅落在球面與亮環邊界。
            const vec2 taps[4]={vec2(-0.375,-0.125),vec2(0.125,-0.375),
                                vec2(0.375,0.125),vec2(-0.125,0.375)};
            light=vec3(0);
            for(int i=0;i<4;i++)light+=sphereAndRing(p+taps[i]*stepSize,radius,ring,px*0.5,mist,a,b,c,loud,time);
            light*=0.25;
        } else light=sphereAndRing(p,radius,ring,px,mist,a,b,c,loud,time);
    }
    return light;
}
