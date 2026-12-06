#include "tmp.h"
#include <math.h>
#include <png.h>
#include <jpeglib.h>
#include <openssl/evp.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct jpeg_error { struct jpeg_error_mgr base; jmp_buf recover; };
static void jpeg_error_exit(j_common_ptr cinfo) {
    struct jpeg_error *error = (struct jpeg_error *)cinfo->err;
    longjmp(error->recover, 1);
}
#define ART_MAX_DIM 640
static void sample(const Artwork *art, int ix, int iy, int rw, int rh, unsigned char rgb[3]);
static bool shrink_art(Artwork *art) {
    if (art->width <= ART_MAX_DIM && art->height <= ART_MAX_DIM) return false;
    int w, h;
    if (art->width >= art->height) {
        w = ART_MAX_DIM;
        h = (int)((long long)art->height * ART_MAX_DIM / art->width);
    } else {
        h = ART_MAX_DIM;
        w = (int)((long long)art->width * ART_MAX_DIM / art->height);
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    unsigned char *small = xmalloc((size_t)w * (size_t)h * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            sample(art, x, y, w, h, small + ((size_t)y * (size_t)w + (size_t)x) * 3);
        }
    }
    free(art->rgb);
    art->rgb = small;
    art->width = w;
    art->height = h;
    return true;
}
static void art_encode_png(Artwork *art) {
    png_image output = { .version = PNG_IMAGE_VERSION, .width = (png_uint_32)art->width,
                         .height = (png_uint_32)art->height, .format = PNG_FORMAT_RGB };
    size_t bytes = 0;
    if (!png_image_write_to_memory(&output, NULL, &bytes, 0, art->rgb, 0, NULL) || bytes > 8 * 1024 * 1024) return;
    unsigned char *encoded = xmalloc(bytes);
    if (png_image_write_to_memory(&output, encoded, &bytes, 0, art->rgb, 0, NULL)) {
        art->png = encoded;
        art->png_len = bytes;
    } else free(encoded);
}
static Artwork *png_decode(const unsigned char *data, size_t length) {
    png_image img = { .version = PNG_IMAGE_VERSION };
    if (!png_image_begin_read_from_memory(&img, data, length)) return NULL;
    if (img.width > 4096 || img.height > 4096) { png_image_free(&img); return NULL; }
    img.format = PNG_FORMAT_RGB;
    Artwork *art = xmalloc(sizeof *art);
    art->width = (int)img.width;
    art->height = (int)img.height;
    art->rgb = xmalloc(PNG_IMAGE_SIZE(img));
    if (!png_image_finish_read(&img, NULL, art->rgb, 0, NULL)) {
        artwork_free(art); png_image_free(&img); return NULL;
    }
    png_image_free(&img);
    bool resized = shrink_art(art);
    if (resized || length > 1024 * 1024) art_encode_png(art);
    else {
        art->png = xmalloc(length);
        memcpy(art->png, data, length);
        art->png_len = length;
    }
    return art;
}
static Artwork *jpeg_decode(const unsigned char *data, size_t length) {
    struct jpeg_decompress_struct j = {0};
    struct jpeg_error err;
    j.err = jpeg_std_error(&err.base);
    err.base.error_exit = jpeg_error_exit;
    if (setjmp(err.recover)) { jpeg_destroy_decompress(&j); return NULL; }
    jpeg_create_decompress(&j);
    jpeg_mem_src(&j, (unsigned char *)data, length);
    jpeg_read_header(&j, TRUE);
    j.out_color_space = JCS_RGB;
    for (unsigned scale = 1; scale <= 8; scale *= 2) {
        j.scale_num = 1;
        j.scale_denom = scale;
        jpeg_calc_output_dimensions(&j);
        if ((j.output_width <= ART_MAX_DIM && j.output_height <= ART_MAX_DIM) || scale == 8) break;
    }
    jpeg_start_decompress(&j);
    if (j.output_width > 4096 || j.output_height > 4096 || j.output_components != 3) {
        jpeg_destroy_decompress(&j); return NULL;
    }
    Artwork *art = xmalloc(sizeof *art);
    art->width = (int)j.output_width; art->height = (int)j.output_height;
    art->rgb = xmalloc((size_t)art->width * (size_t)art->height * 3);
    while (j.output_scanline < j.output_height) {
        JSAMPROW row[1] = { art->rgb + (size_t)j.output_scanline * (size_t)art->width * 3 };
        jpeg_read_scanlines(&j, row, 1);
    }
    jpeg_finish_decompress(&j);
    jpeg_destroy_decompress(&j);
    shrink_art(art);
    art_encode_png(art);
    return art;
}
Artwork *art_decode(const unsigned char *data, size_t len) {
    if (!data || len < 4) return NULL;
    if (len >= 8 && !png_sig_cmp((png_bytep)data, 0, 8)) return png_decode(data, len);
    if (data[0] == 0xff && data[1] == 0xd8) return jpeg_decode(data, len);
    return NULL;
}
void artwork_free(Artwork *art) {
    if (!art) return;
    free(art->rgb); free(art->png); free(art);
}
static void terminal_move(int x, int y) { printf("\033[%d;%dH", y + 1, x + 1); }
static void kitty_send(const Artwork *art, int x, int y, int cw, int ch) {
    if (!art->png || !art->png_len) return;
    terminal_move(x, y);
    size_t position = 0;
    bool first = true;
    while (position < art->png_len) {
        size_t size = art->png_len - position;
        if (size > 3072) size = 3072;
        unsigned char encoded[4098];
        int chars = EVP_EncodeBlock(encoded, art->png + position, (int)size);
        bool more = position + size < art->png_len;
        if (first) {
            printf("\033_Ga=T,f=100,t=d,q=2,c=%d,r=%d,C=1,m=%d;", cw, ch, more ? 1 : 0);
            first = false;
        } else printf("\033_Gm=%d;", more ? 1 : 0);
        fwrite(encoded, 1, (size_t)chars, stdout);
        fputs("\033\\", stdout);
        position += size;
    }
}
static void sample(const Artwork *art, int ix, int iy, int rw, int rh, unsigned char rgb[3]) {
    double fx = ((double)ix + .5) * art->width / rw - .5;
    double fy = ((double)iy + .5) * art->height / rh - .5;
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    int x0 = (int)fx, y0 = (int)fy;
    if (x0 >= art->width) x0 = art->width - 1;
    if (y0 >= art->height) y0 = art->height - 1;
    int x1 = x0 + 1 < art->width ? x0 + 1 : x0;
    int y1 = y0 + 1 < art->height ? y0 + 1 : y0;
    double dx = fx - x0, dy = fy - y0;
    for (int c = 0; c < 3; c++) {
        size_t p00 = ((size_t)y0 * art->width + x0) * 3 + c;
        size_t p10 = ((size_t)y0 * art->width + x1) * 3 + c;
        size_t p01 = ((size_t)y1 * art->width + x0) * 3 + c;
        size_t p11 = ((size_t)y1 * art->width + x1) * 3 + c;
        rgb[c] = (unsigned char)((1-dy)*((1-dx)*art->rgb[p00]+dx*art->rgb[p10])
                    + dy*((1-dx)*art->rgb[p01]+dx*art->rgb[p11]));
    }
}
void art_draw(App *app, int x, int y, int w, int h, bool kitty) {
    if (w < 4 || h < 3) return;
    if (!app->art) {
        terminal_move(x + w / 2, y + h / 2);
        fputs("\033[90m♫\033[0m", stdout);
        return;
    }
    Artwork *art = app->art;
    double scale = fmin((w * .85) / art->width, (h * 2. * .85) / art->height);
    int cw = (int)(art->width * scale);
    int ph = (int)(art->height * scale);
    if (cw < 1) cw = 1;
    if (ph < 2) ph = 2;
    int ch = ph / 2;
    cw = cw > w ? w : cw;
    ch = ch > h ? h : ch;
    ph = ch * 2;
    int ox = x + (w - cw) / 2, oy = y + (h - ch) / 2;
    if (kitty && art->png && art->png_len) {
        kitty_send(art, ox, oy, cw, ch);
        return;
    }
    for (int row = 0; row < ch; row++) {
        terminal_move(ox, oy + row);
        for (int col = 0; col < cw; col++) {
            unsigned char upper[3], lower[3];
            sample(art, col, row * 2, cw, ph, upper);
            sample(art, col, row * 2 + 1, cw, ph, lower);
            printf("\033[38;2;%u;%u;%um\033[48;2;%u;%u;%um▀", upper[0], upper[1], upper[2], lower[0], lower[1], lower[2]);
        }
        fputs("\033[0m", stdout);
    }
}
