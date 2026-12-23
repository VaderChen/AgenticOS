#pragma once
#include "wire.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <vector>
#include <cstring>
#include <cstdio>
#include <dlfcn.h>

enum { GL_V1 = 0x324c4741, OPEN = 1, PRESENT, CLOSE, RESIZE, MAX_GL = 16 * 1024 * 1024 };
struct Request {
    uint64_t stream;
    uint32_t magic, op, bytes, args[12], reserved;
};
struct Reply {
    uint32_t value, bytes;
};
static uint32_t bits(float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    return u;
}
static float asFloat(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}
// 對端會以同一組像素儲存參數重算長度；PBO 一律使用經檢查的位移。
struct PixelLayout {
    GLint alignment = 4, rowLength = 0, imageHeight = 0, skipPixels = 0, skipRows = 0, skipImages = 0;
    void update(GLenum name, GLint value, bool es3) {
        if (value < 0)
            return;
        if (name == GL_PACK_ALIGNMENT || name == GL_UNPACK_ALIGNMENT) {
            if (value == 1 || value == 2 || value == 4 || value == 8)
                alignment = value;
            return;
        }
        if (!es3)
            return;
        switch (name) {
        case GL_PACK_ROW_LENGTH:
        case GL_UNPACK_ROW_LENGTH:
            rowLength = value;
            break;
        case GL_PACK_SKIP_PIXELS:
        case GL_UNPACK_SKIP_PIXELS:
            skipPixels = value;
            break;
        case GL_PACK_SKIP_ROWS:
        case GL_UNPACK_SKIP_ROWS:
            skipRows = value;
            break;
        case GL_UNPACK_IMAGE_HEIGHT:
            imageHeight = value;
            break;
        case GL_UNPACK_SKIP_IMAGES:
            skipImages = value;
            break;
        }
    }
    size_t bytes(int w, int h, GLenum format, GLenum type, int depth = -1) const {
        if (w < 0 || h < 0 || depth < -1 || w > 8192 || h > 8192 || depth > 2048 || rowLength > MAX_GL ||
            imageHeight > MAX_GL || skipPixels > MAX_GL || skipRows > MAX_GL || skipImages > MAX_GL)
            return MAX_GL + 1;
        if (!w || !h || !depth)
            return 0;
        unsigned channels;
        switch (format) {
        case GL_RED:
        case GL_RED_INTEGER:
        case GL_LUMINANCE:
        case GL_ALPHA:
        case GL_DEPTH_COMPONENT:
        case GL_DEPTH_STENCIL:
        case 0x1901:
            channels = 1;
            break;
        case GL_RG:
        case GL_RG_INTEGER:
        case GL_LUMINANCE_ALPHA:
            channels = 2;
            break;
        case GL_RGB:
        case GL_RGB_INTEGER:
            channels = 3;
            break;
        case GL_RGBA:
        case GL_RGBA_INTEGER:
        case 0x80e1:
            channels = 4;
            break;
        default:
            return MAX_GL + 1;
        }
        size_t bpp;
        switch (type) {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
            bpp = channels;
            break;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_HALF_FLOAT:
        case 0x8d61:
            bpp = channels * 2;
            break;
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:
            bpp = channels * 4;
            break;
        case GL_UNSIGNED_SHORT_4_4_4_4:
        case GL_UNSIGNED_SHORT_5_5_5_1:
        case GL_UNSIGNED_SHORT_5_6_5:
            bpp = 2;
            break;
        case GL_UNSIGNED_INT_2_10_10_10_REV:
        case GL_UNSIGNED_INT_10F_11F_11F_REV:
        case GL_UNSIGNED_INT_5_9_9_9_REV:
        case GL_UNSIGNED_INT_24_8:
            bpp = 4;
            break;
        case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
            bpp = 8;
            break;
        default:
            return MAX_GL + 1;
        }
        size_t stride = ((rowLength ? rowLength : w) * bpp + alignment - 1) & ~size_t(alignment - 1);
        size_t rows = size_t(h - 1) + skipRows;
        if (depth > 0)
            rows += size_t(depth - 1 + skipImages) * (imageHeight ? imageHeight : h);
        if (rows > MAX_GL)
            return MAX_GL + 1;
        return stride * rows + size_t(w + skipPixels) * bpp;
    }
};
static bool isPack(GLenum name) {
    return name == GL_PACK_ALIGNMENT || name == GL_PACK_ROW_LENGTH || name == GL_PACK_SKIP_PIXELS ||
           name == GL_PACK_SKIP_ROWS;
}
static GLenum bindingFor(GLenum target) {
    switch (target) {
    case GL_ARRAY_BUFFER:
        return GL_ARRAY_BUFFER_BINDING;
    case GL_ELEMENT_ARRAY_BUFFER:
        return GL_ELEMENT_ARRAY_BUFFER_BINDING;
    case GL_COPY_READ_BUFFER:
    case GL_COPY_WRITE_BUFFER:
        return target;
    case GL_PIXEL_PACK_BUFFER:
        return GL_PIXEL_PACK_BUFFER_BINDING;
    case GL_PIXEL_UNPACK_BUFFER:
        return GL_PIXEL_UNPACK_BUFFER_BINDING;
    case GL_TRANSFORM_FEEDBACK_BUFFER:
        return GL_TRANSFORM_FEEDBACK_BUFFER_BINDING;
    case GL_UNIFORM_BUFFER:
        return GL_UNIFORM_BUFFER_BINDING;
    default:
        return 0;
    }
}
static unsigned elements(GLenum name) {
    switch (name) {
    case GL_BLEND_COLOR:
    case GL_COLOR_CLEAR_VALUE:
    case GL_COLOR_WRITEMASK:
    case GL_SCISSOR_BOX:
    case GL_VIEWPORT:
    case GL_CURRENT_VERTEX_ATTRIB:
        return 4;
    case GL_ALIASED_LINE_WIDTH_RANGE:
    case GL_ALIASED_POINT_SIZE_RANGE:
    case GL_DEPTH_RANGE:
    case GL_MAX_VIEWPORT_DIMS:
        return 2;
    default:
        return 1;
    }
}
