// 兩個後端接收同一份背景格點，並用相同的整數捨入混色。
#define THEME_BACKDROP_FLAG 16u
#define THEME_SHADOW_FLAG 32u
uvec3 themeBackdropTint(uvec3 sum,uvec3 tint,uint opacity) {
    return (sum / 9u * (255u - opacity) + tint * opacity + 127u) / 255u;
}

uint themeShadowAlpha(vec2 local,uint radius) {
    const float spread = 6.0;
    vec2 q = vec2(float(radius)+spread-0.5)-local;
    float distance = length(max(q,vec2(0.0)))+min(max(q.x,q.y),0.0)-float(radius);
    float strength = max(0.0,1.0-max(distance,0.0)/spread);
    return uint(strength*strength*42.0);
}
