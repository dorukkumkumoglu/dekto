#pragma once
#include "display.h"
#include <math.h>
#include <string.h>

// A sheet wraps around a tilted cylinder. The flat, curved and folded-back
// parts meet tangentially. Each diagonal parallel to the fold has the same
// source offset, so projection and lighting run once per diagonal.
namespace PageTurn {
constexpr uint8_t BAYER[4][4] = {{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
struct Sample { int16_t dx, dy; uint8_t shade; };
constexpr int MAX_RADIUS = SCREEN_W / 8;
inline Sample underside[SCREEN_W + MAX_RADIUS], face[MAX_RADIUS];

inline Sample sample(float travel, float slope, int shade) {
  float dx = travel / (1 + slope*slope);
  return {(int16_t)lroundf(dx), (int16_t)lroundf(-slope*dx), (uint8_t)shade};
}

// For News the turning page is mirrored about the spine on a backward
// turn. In Notes the incoming page unfolds from the left instead.
template<int W, int Spine>
void draw(const uint8_t* front, const uint8_t* back, int y0, int h, float t, bool backward, float curl = 1.f) {
  constexpr float pi = 3.14159265f;
  const bool mirror = Spine && backward;
  const bool returning = !Spine && backward;
  const float p = returning ? 1-t : t;
  // The corner leads while the opposite end of the crease is still off
  // the sheet. Straighten the crease before it reaches the binding.
  float lead = .72f * W * p * (2-p) * (1-p);
  float top = W*(1-p), bottom = top + lead;
  if (returning) { bottom = top; top += 1.4f*W*p*(1-p); }
  float slope = (bottom-top)*curl/h;
  int radius = (int)(W*.095f * curl * (4*p*(1-p)) + .5f);
  if (radius < 1) radius = 1;
  // d is the horizontal distance from the tangent line. The near half
  // of the cylinder covers the far half only where the paper reaches it.
  // A note's back is a 25% screen (2026-12-16; 12.5% read as the front).
  int paperShade = Spine ? (int)(8*p*(1-p)+.5f) : 4;
  for (int d=-W; d<radius; ++d) {
    float arc = 0;
    int shade = 0;
    if (d>=0) {
      float q = (d+.5f)/radius;
      arc = radius*asinf(q);
      shade = (int)(12*q*q*q);
      face[d] = sample(arc-d-.5f, slope, shade);
    }
    underside[W+d] = sample(pi*radius - arc - (d+.5f) - (d<0 ? d+.5f : 0),
                              slope, paperShade + shade*3/4);
  }
  const int shadow = 2 + radius/2;
  // Behind the tangent, the reflected surface is planar. Intersect each
  // scanline with its two free edges before looking up any pixels.
  float denom = 1+slope*slope;
  float across = denom/(1-slope*slope);
  float along = fabsf(slope) > .001f ? denom/(2*fabsf(slope)) : 10000.f;
  float arcX = pi*radius/denom;
  for (int y=0; y<h; ++y) {
    int crease = (int)(top + slope*(y+.5f) + .5f);
    int flat = crease < W ? crease : W;
    int sy = y0+y;
    uint8_t* dst = Display::fb[sy];
    // Copy only complete bytes, preserving the page underneath the curl.
    int bytes = flat/8;
    int start = mirror ? Spine/8-bytes : Spine/8;
    int offset = mirror ? W/8-bytes : 0;
    memcpy(dst+start, front+y*(W/8)+offset, bytes);
    float reach = (W-crease-arcX)*across;
    float vertical = (slope>0 ? y+.5f : h-y-.5f)*along - .5f*pi*radius;
    if (vertical < reach) reach = vertical;
    int lo = crease - (int)reach - 2;
    if (lo < crease-W) lo = crease-W;
    if (lo < -Spine) lo = -Spine;
    if (lo > bytes*8) lo = bytes*8;
    int end = crease+radius+shadow;
    if (end>W) end=W;
    // The back of a note is blank. Fill the interior eight pixels at a
    // time, reserving the cut edge and the curved strip for the sampler.
    int solid = (lo+10)&~7;
    int stop = flat&~7;
    if (!Spine && solid < stop) {
      memset(dst+solid/8, (sy&1) ? 0xff : 0xaa, (stop-solid)/8);   // BAYER < 4
    }
    for (int x=lo; x<end; ++x) {
      if (!Spine && x==solid && solid<stop) x=stop;
      int sx = mirror ? Spine-1-x : Spine+x;
      int d = x-crease;
      int bayer = BAYER[sy&3][sx&3];
      uint8_t mask = 1u << (sx&7);
      if (d>=radius) {
        if (bayer*shadow < 9*(shadow+radius-d)) dst[sx>>3] &= ~mask;
        continue;
      }
      const Sample& under = underside[W+d];
      int u = x+under.dx, v = y+under.dy;
      bool reverse = (unsigned)u < W && (unsigned)v < (unsigned)h;
      int shade = under.shade;
      if (!reverse) {
        if (x<0) continue;
        if (d<0) { u=x; v=y; shade=0; }
        else {
          const Sample& s = face[d];
          u=x+s.dx; v=y+s.dy; shade=s.shade;
          if ((unsigned)u>=W || (unsigned)v>=(unsigned)h) continue;
        }
      }
      bool rim = (reverse || d>=0) && (u==W-1 || v==0 || v==h-1);
      if (mirror != reverse) u=W-1-u;
      const uint8_t* src = reverse ? back : front;
      bool white = !rim && bayer>=shade && (!src || (src[v*(W/8)+(u>>3)] & (1u<<(u&7))));
      dst[sx>>3] = (dst[sx>>3] & ~mask) | (white ? mask : 0);
    }
  }
}
}
