#include "png_writer.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];
static bool crc_ready = false;

static void crc_prepare(void) {
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        crc_table[n] = c;
    }
    crc_ready = true;
}

static uint32_t crc_update(uint32_t crc, const uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++) {
        crc = crc_table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc;
}

static void put_u32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static bool write_chunk(FILE *file, const char type[4], const uint8_t *data, uint32_t length) {
    uint8_t header[8];
    put_u32(header, length);
    memcpy(header + 4, type, 4);
    uint32_t crc = crc_update(0xFFFFFFFFu, (const uint8_t *)type, 4);
    crc = crc_update(crc, data, length) ^ 0xFFFFFFFFu;
    uint8_t footer[4];
    put_u32(footer, crc);
    return fwrite(header, 1, 8, file) == 8 &&
        (length == 0 || fwrite(data, 1, length, file) == length) &&
        fwrite(footer, 1, 4, file) == 4;
}

// Deshace la premultiplicación del alfa: los PNG guardan color directo.
static void unpremultiply(uint32_t pixel, uint8_t rgba[4]) {
    uint8_t a = (uint8_t)(pixel >> 24);
    uint8_t r = (uint8_t)(pixel >> 16);
    uint8_t g = (uint8_t)(pixel >> 8);
    uint8_t b = (uint8_t)pixel;
    if (a > 0 && a < 255) {
        r = (uint8_t)((r * 255 + a / 2) / a);
        g = (uint8_t)((g * 255 + a / 2) / a);
        b = (uint8_t)((b * 255 + a / 2) / a);
    }
    rgba[0] = r;
    rgba[1] = g;
    rgba[2] = b;
    rgba[3] = a;
}

static bool write_png(FILE *file, const uint32_t *pixels, int width, int height, size_t stride) {
    if (!crc_ready) {
        crc_prepare();
    }
    static const uint8_t signature[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    uint8_t header[13] = { 0 };
    put_u32(header, (uint32_t)width);
    put_u32(header + 4, (uint32_t)height);
    header[8] = 8;  // bits por canal
    header[9] = 6;  // RGBA
    if (fwrite(signature, 1, 8, file) != 8 || !write_chunk(file, "IHDR", header, 13)) {
        return false;
    }

    // zlib con bloques "stored" (sin compresión) de hasta 65535 bytes.
    size_t row = (size_t)width * 4 + 1;
    size_t raw_size = row * (size_t)height;
    size_t blocks = raw_size / 65535 + 1;
    size_t zlib_size = 2 + raw_size + blocks * 5 + 4;
    if (zlib_size > UINT32_MAX) {
        return false;
    }
    uint8_t *raw = malloc(raw_size);
    uint8_t *zlib = malloc(zlib_size);
    if (!raw || !zlib) {
        free(raw);
        free(zlib);
        return false;
    }
    for (int y = 0; y < height; y++) {
        uint8_t *line = raw + row * (size_t)y;
        line[0] = 0; // sin filtro
        for (int x = 0; x < width; x++) {
            unpremultiply(pixels[(size_t)y * stride + (size_t)x], line + 1 + x * 4);
        }
    }
    uint32_t adler_a = 1;
    uint32_t adler_b = 0;
    for (size_t i = 0; i < raw_size; i++) {
        adler_a = (adler_a + raw[i]) % 65521;
        adler_b = (adler_b + adler_a) % 65521;
    }
    size_t out = 0;
    zlib[out++] = 0x78;
    zlib[out++] = 0x01;
    size_t offset = 0;
    do {
        size_t length = raw_size - offset > 65535 ? 65535 : raw_size - offset;
        zlib[out++] = offset + length == raw_size ? 1 : 0;
        zlib[out++] = (uint8_t)length;
        zlib[out++] = (uint8_t)(length >> 8);
        zlib[out++] = (uint8_t)~length;
        zlib[out++] = (uint8_t)(~length >> 8);
        memcpy(zlib + out, raw + offset, length);
        out += length;
        offset += length;
    } while (offset < raw_size);
    put_u32(zlib + out, (adler_b << 16) | adler_a);
    out += 4;

    bool ok = write_chunk(file, "IDAT", zlib, (uint32_t)out) &&
        write_chunk(file, "IEND", NULL, 0);
    free(raw);
    free(zlib);
    return ok;
}

static void put_le32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}

static bool write_bmp(FILE *file, const uint32_t *pixels, int width, int height, size_t stride) {
    uint8_t header[54] = { 'B', 'M' };
    uint32_t data_size = (uint32_t)width * (uint32_t)height * 4;
    put_le32(header + 2, 54 + data_size);
    put_le32(header + 10, 54);
    put_le32(header + 14, 40);
    put_le32(header + 18, (uint32_t)width);
    put_le32(header + 22, (uint32_t)-height); // de arriba abajo
    header[26] = 1;
    header[28] = 32;
    put_le32(header + 34, data_size);
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header)) {
        return false;
    }
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            uint8_t rgba[4];
            unpremultiply(pixels[(size_t)y * stride + (size_t)x], rgba);
            uint8_t bgra[4] = { rgba[2], rgba[1], rgba[0], rgba[3] };
            if (fwrite(bgra, 1, 4, file) != 4) {
                return false;
            }
        }
    }
    return true;
}

// QOI (https://qoiformat.org): sin pérdida y mucho más pequeño que el PNG
// sin comprimir. Se usan las operaciones RUN, INDEX, DIFF, LUMA, RGB y RGBA.
static bool write_qoi(FILE *file, const uint32_t *pixels, int width, int height, size_t stride) {
    uint8_t header[14] = { 'q', 'o', 'i', 'f' };
    put_u32(header + 4, (uint32_t)width);
    put_u32(header + 8, (uint32_t)height);
    header[12] = 4; // RGBA
    header[13] = 0; // sRGB con alfa lineal
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header)) {
        return false;
    }
    uint8_t seen[64][4] = { { 0 } };
    uint8_t previous[4] = { 0, 0, 0, 255 };
    uint8_t out[8];
    int run = 0;
    size_t total = (size_t)width * (size_t)height;
    for (size_t i = 0; i < total; i++) {
        uint8_t pixel[4];
        unpremultiply(pixels[(i / (size_t)width) * stride + i % (size_t)width], pixel);
        if (memcmp(pixel, previous, 4) == 0) {
            run++;
            if (run == 62 || i + 1 == total) {
                out[0] = (uint8_t)(0xC0 | (run - 1));
                if (fwrite(out, 1, 1, file) != 1) return false;
                run = 0;
            }
            continue;
        }
        if (run > 0) {
            out[0] = (uint8_t)(0xC0 | (run - 1));
            if (fwrite(out, 1, 1, file) != 1) return false;
            run = 0;
        }
        int hash = (pixel[0] * 3 + pixel[1] * 5 + pixel[2] * 7 + pixel[3] * 11) % 64;
        size_t length;
        if (memcmp(seen[hash], pixel, 4) == 0) {
            out[0] = (uint8_t)hash;
            length = 1;
        } else {
            memcpy(seen[hash], pixel, 4);
            if (pixel[3] == previous[3]) {
                int dr = (int8_t)(pixel[0] - previous[0]);
                int dg = (int8_t)(pixel[1] - previous[1]);
                int db = (int8_t)(pixel[2] - previous[2]);
                int dr_dg = dr - dg;
                int db_dg = db - dg;
                if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
                    out[0] = (uint8_t)(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2));
                    length = 1;
                } else if (dg >= -32 && dg <= 31 && dr_dg >= -8 && dr_dg <= 7 && db_dg >= -8 && db_dg <= 7) {
                    out[0] = (uint8_t)(0x80 | (dg + 32));
                    out[1] = (uint8_t)(((dr_dg + 8) << 4) | (db_dg + 8));
                    length = 2;
                } else {
                    out[0] = 0xFE;
                    memcpy(out + 1, pixel, 3);
                    length = 4;
                }
            } else {
                out[0] = 0xFF;
                memcpy(out + 1, pixel, 4);
                length = 5;
            }
        }
        if (fwrite(out, 1, length, file) != length) {
            return false;
        }
        memcpy(previous, pixel, 4);
    }
    static const uint8_t end[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
    return fwrite(end, 1, sizeof(end), file) == sizeof(end);
}

static bool has_extension(const char *path, const char *extension) {
    const char *dot = strrchr(path, '.');
    if (!dot || strlen(dot + 1) != strlen(extension)) {
        return false;
    }
    for (size_t i = 0; extension[i]; i++) {
        if (tolower((unsigned char)dot[1 + i]) != extension[i]) {
            return false;
        }
    }
    return true;
}

bool trama_write_image(
    const char *path,
    const uint32_t *pixels,
    int width,
    int height,
    size_t stride_pixels
) {
    if (!path || !pixels || width <= 0 || height <= 0) {
        return false;
    }
    FILE *file = fopen(path, "wb");
    if (!file) {
        return false;
    }
    bool ok = has_extension(path, "bmp") ? write_bmp(file, pixels, width, height, stride_pixels)
        : has_extension(path, "qoi")     ? write_qoi(file, pixels, width, height, stride_pixels)
                                         : write_png(file, pixels, width, height, stride_pixels);
    return fclose(file) == 0 && ok;
}
