/* 同一套程序桌布供 C、GLSL 和 Metal 使用。phase 以循環毫秒表示。 */
#define THEME_WALLPAPER_FLAG 64u
#define THEME_WALLPAPER_PERIOD 24000u
#ifndef THEME_CPU
#define THEME_UINT uint
#define THEME_UINT_CAST(v) uint(v)
#define THEME_FLOAT(v) float(v)
#define THEME_SIN sin
#define THEME_ABS abs
#define THEME_SQRT sqrt
#define THEME_FLOOR floor
#endif

float themeUnit(float value) {
    return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
}

THEME_UINT themeMix(THEME_UINT a,THEME_UINT b,float t) {
    THEME_UINT rgb = 0u;
    t = themeUnit(t);
    for (THEME_UINT shift=0u; shift<24u; shift+=8u) {
        float from = THEME_FLOAT((a>>shift)&255u), to = THEME_FLOAT((b>>shift)&255u);
        rgb |= THEME_UINT_CAST(from+(to-from)*t+0.5f)<<shift;
    }
    return rgb;
}

/* 平滑色帶用於山脊、紙張邊緣與電路描線。 */
float themeFeather(float t) {
    t = themeUnit(t);
    return t*t*(3.0f-2.0f*t);
}
float themeGlow(float x,float y,float width,float height) {
    float dx = x*width, dy = y*height;
    float t = themeUnit(1.0f-dx*dx-dy*dy);
    return t*t;
}

THEME_UINT themeWallpaper(float x,float y,THEME_UINT style,float wave,float cross,
                         THEME_UINT ground,THEME_UINT horizon,THEME_UINT light) {
    if (style == 0u) {
        /* 經典操作：晨光越過三層藍色山脊，遠近山脊各自緩慢移動。 */
        THEME_UINT sky = themeMix(ground,light,themeFeather(y*1.6f));
        sky = themeMix(sky,0xffdaaf,0.72f*themeGlow(x-0.64f-wave*0.12f,y-0.43f,2.7f,4.0f));
        float far = y-0.54f-0.085f*THEME_SIN(5.1f*x+0.35f*wave)-0.04f*THEME_SIN(11.0f*x+0.2f*cross);
        sky = themeMix(sky,themeMix(horizon,0x9fbcc9,themeUnit(far*2.1f)),themeFeather(far*105.0f+0.5f)*0.9f);
        float ridge = y-0.70f+0.13f*THEME_SIN(4.9f*x-0.65f+0.32f*cross);
        sky = themeMix(sky,themeMix(0x9dd6dd,0x649ab7,y),themeFeather(ridge*90.0f+0.5f));
        float near = y-0.84f+0.085f*THEME_SIN(6.2f*x+1.5f+wave*0.25f);
        return themeMix(sky,themeMix(0x7db6c5,0x467998,x),themeFeather(near*100.0f+0.5f));
    }
    if (style == 1u) {
        /* 工作效率：靛藍摺面反射冷光，摺線之間透出琥珀色光源。 */
        float u = x+0.47f*y+0.035f*wave;
        float fold = u*4.0f;
        float facet = fold-THEME_FLOOR(fold);
        float edge = themeFeather((1.0f-facet)*24.0f);
        THEME_UINT plate = themeMix(ground,horizon,facet*facet*0.91f+0.09f*y);
        plate = themeMix(plate,0x45879e,0.68f*themeGlow(x-0.68f-0.12f*cross,y-0.23f,1.6f,2.0f)*facet);
        float ember = themeGlow(x-0.23f-0.12f*wave,y-0.71f,2.0f,2.5f);
        return themeMix(plate,light,ember*(0.16f*facet+0.77f*(1.0f-edge)));
    }
    if (style == 2u) {
        /* 美術設計：粉彩紙張、流動色墨及沿彎曲枝條交錯生長的葉片。 */
        float dy = y-0.59f-0.16f*THEME_SIN(x*4.0f+0.3f*wave);
        THEME_UINT paper = themeMix(light,ground,0.70f*themeFeather(dy*34.0f+0.5f));
        paper = themeMix(paper,0xd8b9a9,0.44f*themeGlow(x-0.22f-wave*0.08f,y-0.24f,2.0f,2.1f));
        paper = themeMix(paper,horizon,0.95f*themeGlow(x-0.75f,y-0.37f+cross*0.05f,1.9f,1.6f));
        float axis = 0.98f-0.48f*y-0.10f*y*y+0.016f*wave*y;
        float dx = x-axis;
        float stem = themeFeather(1.0f-THEME_ABS(dx)*420.0f);
        float segment = y*7.0f+0.15f;
        float index = THEME_FLOOR(segment);
        float local = segment-index;
        float side = index-2.0f*THEME_FLOOR(index*0.5f) < 0.5f ? 1.0f : -1.0f;
        float along = dx*side*11.0f;
        float blade = themeUnit(along)*themeUnit(1.0f-along);
        float leaf = themeFeather((blade*1.15f-THEME_ABS(local-0.63f+0.52f*along))*20.0f) *
                     themeFeather(along*22.0f)*themeFeather((1.0f-along)*22.0f);
        return themeMix(paper,side > 0.0f ? 0x859787 : 0xc28c77,0.44f*leaf+0.4f*stem);
    }
    /* 極客生活：多條斜切匯流排、焊點及沿線移動的青色脈衝。 */
    float duct = (y-0.40f)*7.0f;
    float bend = themeUnit((x-0.26f)*3.2f)-themeUnit((x-0.69f)*4.0f);
    float trace = duct+1.05f*bend;
    float lane = THEME_FLOOR(trace+0.5f);
    float offset = THEME_ABS(trace-lane);
    float line = themeFeather(1.0f-offset*25.0f);
    float terminal = 0.16f+0.065f*(lane+3.0f);
    float point = themeGlow(x-terminal,offset,95.0f,13.0f);
    float path = themeFeather((x-terminal)*100.0f);
    float pulse = themeGlow(x-0.5f-0.34f*wave-0.026f*lane,offset,7.0f,8.0f);
    THEME_UINT board = themeMix(ground,horizon,0.8f*themeGlow(x-0.56f,y-0.47f,1.3f,1.5f));
    board = themeMix(board,0x163e51,path*themeFeather(1.0f-offset*7.0f)*0.5f);
    return themeMix(board,light,themeUnit(path*line*(0.22f+0.64f*pulse)+0.60f*point));
}
