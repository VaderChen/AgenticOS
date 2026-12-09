#include <cairo.h>
#include <cairo-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>

static const double tau = 6.283185307179586;
static void source(cairo_t *c, unsigned rgb, double alpha) {
    cairo_set_source_rgba(c, (rgb >> 16) / 255.0, ((rgb >> 8) & 255) / 255.0,
                          (rgb & 255) / 255.0, alpha);
}
static void stop(cairo_pattern_t *p, double at, unsigned rgb, double alpha) {
    cairo_pattern_add_color_stop_rgba(p, at, (rgb >> 16) / 255.0,
        ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}
static void plaque(cairo_t *c, int right, double phase) {
    const double shapes[2][4][2] = {
        {{2,15},{7,5},{13,5},{8,15}}, {{12,18},{17,8},{22,8},{17,18}}
    };
    const double (*v)[2] = shapes[right];
    double breath = sin(phase * tau);
    cairo_save(c);
    cairo_translate(c, 320.0 - 12 * 6.3 + (right ? 1 : -1) * 1.3 * breath,
                    164.0 - 11.5 * 6.3 + (right ? 1 : -1) * 1.7 * breath);
    cairo_scale(c, 6.3, 6.3);
    cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(c, v[0][0], v[0][1]);
    for(int i=1;i<4;i++) cairo_line_to(c,v[i][0],v[i][1]);
    cairo_close_path(c);
    cairo_pattern_t *fill=cairo_pattern_create_linear(4,5,20,19);
    stop(fill,0,right ? 0x476c9b : 0x457e97,0.40);
    stop(fill,1,right ? 0x21394e : 0x285165,0.18);
    cairo_set_source(c,fill);
    cairo_fill_preserve(c);
    cairo_pattern_destroy(fill);
    double l=v[0][0], r=v[2][0];
    cairo_pattern_t *ink=cairo_pattern_create_linear(l,7,r,17);
    stop(ink,0,right?0x90a9ef:0x96eddc,1);stop(ink,.52,right?0xbed6ff:0xc4f5fd,1);
    stop(ink,1,right?0x628ad6:0x66b6dd,1);
    cairo_set_source(c,ink);cairo_set_line_width(c,1.27);cairo_stroke_preserve(c);
    cairo_pattern_destroy(ink);
    // 亮帶越過兩個斜框，兩端位於圖形外，讓首尾自然銜接。
    double x=-11 + phase*48;
    cairo_pattern_t *light=cairo_pattern_create_linear(x-4,0,x+3.5,2.2);
    stop(light,0,0xf2ffff,0);stop(light,.42,0xd9f8ff,.15);stop(light,.64,0xffffff,1);
    stop(light,1,0xf2ffff,0);
    cairo_set_source(c,light);cairo_set_line_width(c,.83);cairo_stroke(c);
    cairo_pattern_destroy(light);
    cairo_restore(c);
}
int main(void) {
    FT_Library ft; FT_Face face;
    if(FT_Init_FreeType(&ft) || FT_New_Face(ft,"assets/fonts/noto/NotoSans.ttf",0,&face)) return 1;
    cairo_font_face_t *font=cairo_ft_font_face_create_for_ft_face(face,0);
    const int width = 2880, height = 1800;
    cairo_surface_t *s=cairo_image_surface_create(CAIRO_FORMAT_RGB24,width,height);
    cairo_t *c=cairo_create(s);
    cairo_scale(c,width / 640.0,height / 400.0);
    for(unsigned n=0;n<36;n++) {
        double t=n/36.;
        source(c,0x0b1420,1);cairo_paint(c);
        cairo_save(c);cairo_translate(c,320,170);cairo_scale(c,1,.72);
        cairo_pattern_t *glow=cairo_pattern_create_radial(0,0,0,0,0,196);
        stop(glow,0,0x20384b,.75);stop(glow,.48,0x182c40,.64);stop(glow,1,0x0b1420,0);
        cairo_set_source(c,glow);cairo_paint(c);cairo_pattern_destroy(glow);cairo_restore(c);
        plaque(c,0,t);plaque(c,1,t);
        cairo_set_font_face(c,font);cairo_set_font_size(c,33);
        cairo_font_options_t *opts=cairo_font_options_create();
        cairo_font_options_set_variations(opts,"wght=560,wdth=100");
        cairo_font_options_set_hint_style(opts,CAIRO_HINT_STYLE_NONE);
        cairo_font_options_set_antialias(opts,CAIRO_ANTIALIAS_GRAY);
        cairo_set_font_options(c,opts);cairo_font_options_destroy(opts);
        cairo_text_extents_t ext;cairo_text_extents(c,"AgenticOS",&ext);
        cairo_move_to(c,320-ext.x_bearing-ext.width/2,261);
        source(c,0xe2eaf3,1);cairo_show_text(c,"AgenticOS");
        // 獨立的循環指示燈，往返時保留整條軌道。
        cairo_set_line_cap(c,CAIRO_LINE_CAP_ROUND);cairo_set_line_width(c,2.5);
        source(c,0x344354,1);cairo_move_to(c,295,287);cairo_line_to(c,345,287);cairo_stroke(c);
        double x=300+40*(.5-.5*cos(t*tau));
        cairo_pattern_t *lamp=cairo_pattern_create_linear(x-7,287,x+7,287);
        stop(lamp,0,0x7ccae4,0);stop(lamp,.5,0xafdef2,.94);stop(lamp,1,0x7ccae4,0);
        cairo_set_source(c,lamp);cairo_move_to(c,295,287);cairo_line_to(c,345,287);cairo_stroke(c);
        cairo_pattern_destroy(lamp);
        cairo_surface_flush(s);
        char name[100];snprintf(name,sizeof name,"build/boot-animation/art/frame-%02u.png",n);
        if(cairo_surface_write_to_png(s,name)!=CAIRO_STATUS_SUCCESS) return 1;
    }
    cairo_destroy(c);cairo_surface_destroy(s);cairo_font_face_destroy(font);
    FT_Done_Face(face);FT_Done_FreeType(ft);
}
