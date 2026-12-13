// news_img.h - a greyscale photo to the panel's 1 bit, as plain helpers the
// host tests run on real BBC pictures.
//
// Three steps, settled on the Mac mock (firmware/previews/news):
//   1. Crop to the shape wanted around a focus point and area-average down.
//   2. Auto-levels (1st to 99th percentile), then gamma 1.5: dither lifts
//      the mid-tones, and this pulls them back so light detail keeps its ink.
//   3. Atkinson's dither, MacPaint's: 6/8 of the error passed on, the rest
//      dropped, which keeps highlights and shadows clean.
//
// The output is packed like Display::fb: a set bit is white, bit 0 the
// leftmost pixel of its byte.
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

namespace NewsImg {

inline int16_t stride(int16_t w) { return (int16_t)((w + 7) / 8); }

// The largest part of the source with the output's shape, centred on (fx, fy)
// (0..1) as far as the edges allow, averaged down into `dst`. A source smaller
// than the crop is stretched (nearest), which only a tiny picture ever needs.
inline void cropScale(const uint8_t* src, int sw, int sh, float fx, float fy,
                      uint8_t* dst, int dw, int dh) {
  float want = (float)dw / dh;
  int cw = sw, ch = sh;
  if ((float)sw / sh > want) cw = (int)(sh * want + 0.5f); else ch = (int)(sw / want + 0.5f);
  if (cw < 1) cw = 1;
  if (ch < 1) ch = 1;
  int cx = (int)(fx * sw - cw / 2.0f), cy = (int)(fy * sh - ch / 2.0f);
  if (cx + cw > sw) cx = sw - cw;
  if (cy + ch > sh) cy = sh - ch;
  if (cx < 0) cx = 0;
  if (cy < 0) cy = 0;
  for (int y = 0; y < dh; y++) {
    int y0 = cy + y * ch / dh, y1 = cy + (y + 1) * ch / dh;
    if (y1 <= y0) y1 = y0 + 1;
    for (int x = 0; x < dw; x++) {
      int x0 = cx + x * cw / dw, x1 = cx + (x + 1) * cw / dw;
      if (x1 <= x0) x1 = x0 + 1;
      uint32_t sum = 0, n = 0;
      for (int yy = y0; yy < y1; yy++) {
        const uint8_t* r = src + yy * sw;
        for (int xx = x0; xx < x1; xx++) sum += r[xx];
        n += (uint32_t)(x1 - x0);
      }
      dst[y * dw + x] = (uint8_t)(sum / n);
    }
  }
}

inline void levels(uint8_t* g, size_t n, float gamma = 1.5f) {
  uint32_t hist[256] = {};
  for (size_t i = 0; i < n; i++) hist[g[i]]++;
  uint32_t acc = 0; int lo = 0, hi = 255;
  for (int i = 0; i < 256; i++) { acc += hist[i]; if (acc > n / 100) { lo = i; break; } }
  acc = 0;
  for (int i = 255; i >= 0; i--) { acc += hist[i]; if (acc > n / 100) { hi = i; break; } }
  if (hi - lo < 8) { lo = 0; hi = 255; }       // a flat picture: leave its tones alone
  uint8_t lut[256];
  for (int i = 0; i < 256; i++) {
    int t = (i - lo) * 255 / (hi - lo);
    t = t < 0 ? 0 : t > 255 ? 255 : t;
    lut[i] = (uint8_t)lroundf(255.0f * powf(t / 255.0f, gamma));
  }
  for (size_t i = 0; i < n; i++) g[i] = lut[g[i]];
}

// Atkinson into packed bits. The error is carried in three rolling rows, so
// a 400 px photo needs 2.4 KB of scratch rather than a 16-bit copy of itself.
// False only when that scratch cannot be had.
inline bool atkinson(const uint8_t* g, int w, int h, uint8_t* bits) {
  const int W = w + 4;                       // two spare columns either side
  int16_t* e = (int16_t*)calloc((size_t)W * 3, sizeof(int16_t));
  if (!e) return false;
  const int16_t s = stride((int16_t)w);
  memset(bits, 0, (size_t)s * h);
  for (int y = 0; y < h; y++) {
    int16_t* r0 = e + (y % 3) * W + 2;
    int16_t* r1 = e + ((y + 1) % 3) * W + 2;
    int16_t* r2 = e + ((y + 2) % 3) * W + 2;
    uint8_t* out = bits + (size_t)y * s;
    for (int x = 0; x < w; x++) {
      int v = g[y * w + x] + r0[x];
      int q;
      if (v >= 128) { out[x >> 3] |= (uint8_t)(1 << (x & 7)); q = v - 255; }
      else q = v;
      int a = q / 8;
      r0[x + 1] += a; r0[x + 2] += a;
      r1[x - 1] += a; r1[x] += a; r1[x + 1] += a;
      r2[x] += a;
    }
    memset(r0 - 2, 0, sizeof(int16_t) * W);   // becomes y + 3's row
  }
  free(e);
  return true;
}

// All three steps, `scratch` being dw * dh bytes.
inline bool toBits(const uint8_t* src, int sw, int sh, float fx, float fy,
                   int dw, int dh, uint8_t* scratch, uint8_t* bits) {
  cropScale(src, sw, sh, fx, fy, scratch, dw, dh);
  levels(scratch, (size_t)dw * dh);
  return atkinson(scratch, dw, dh, bits);
}

}  // namespace NewsImg
