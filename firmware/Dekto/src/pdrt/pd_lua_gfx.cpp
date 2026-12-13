// pd_lua_gfx.cpp — playdate.graphics: drawing state, primitives, text,
// images, image tables and fonts, bound onto the raster core in pd_gfx.
#include "pd_lua.h"
#include "pd_assets.h"
#include <math.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace pdrt {

pdg::Bitmap gScreen;
pdg::Bitmap gLastFrame;

using pdg::ctx;

// ---------------------------------------------------------------- state
struct Saved { pdg::Ctx c; LFont* font; int fontRef; int targetRef; };
static Saved   gStack[16];
static int     gDepth = 0;
static LFont*  gFont = nullptr;
static int     gFontRef = LUA_NOREF;
static int     gTargetRef = LUA_NOREF;     // the image being drawn into, if any
static uint8_t gBackground = pdg::WHITE;

void graphicsFrameStart() {
  if (ctx.target == &gScreen) pdg::resetClip();
}

void graphicsReset() {
  gDepth = 0;
  ctx.target = &gScreen;
  gTargetRef = LUA_NOREF;
  pdg::resetClip();
}

// ---------------------------------------------------------------- arguments
static float numf(lua_State* L, int i, float def = 0) {
  return lua_isnoneornil(L, i) ? def : (float)luaL_checknumber(L, i);
}

static float field(lua_State* L, int t, const char* k, float def = 0) {
  lua_getfield(L, t, k);
  float v = lua_isnumber(L, -1) ? (float)lua_tonumber(L, -1) : def;
  lua_pop(L, 1);
  return v;
}

// Reads x, y from either two numbers or a point table at `i`. Returns the
// next argument index.
static int pointArg(lua_State* L, int i, float* x, float* y) {
  if (lua_istable(L, i)) { *x = field(L, i, "x"); *y = field(L, i, "y"); return i + 1; }
  *x = numf(L, i); *y = numf(L, i + 1);
  return i + 2;
}

// Reads x, y, w, h from four numbers or a rect table at `i`.
static int rectArg(lua_State* L, int i, float* r) {
  if (lua_istable(L, i)) {
    r[0] = field(L, i, "x"); r[1] = field(L, i, "y");
    r[2] = field(L, i, "width"); r[3] = field(L, i, "height");
    return i + 1;
  }
  for (int k = 0; k < 4; k++) r[k] = numf(L, i + k);
  return i + 4;
}

static uint8_t flipArg(lua_State* L, int i) {
  if (lua_type(L, i) == LUA_TSTRING) {
    const char* s = lua_tostring(L, i);
    if (!strcmp(s, "flipX")) return pdg::FLIP_X;
    if (!strcmp(s, "flipY")) return pdg::FLIP_Y;
    if (!strcmp(s, "flipXY")) return pdg::FLIP_XY;
    return pdg::UNFLIPPED;
  }
  return (uint8_t)luaL_optinteger(L, i, 0);
}

// Numbers are drawn as their text, as on the device. lua_tostring converts in place.
static const char* textArg(lua_State* L, int i) {
  if (lua_isstring(L, i)) return lua_tostring(L, i);
  return luaL_tolstring(L, i, nullptr);
}

// ---------------------------------------------------------------- userdata
LImage* pushImage(lua_State* L) {
  LImage* im = (LImage*)lua_newuserdatauv(L, sizeof(LImage), 0);
  new (im) LImage();
  luaL_setmetatable(L, IMAGE_MT);
  return im;
}

LImage* checkImage(lua_State* L, int i) { return (LImage*)luaL_checkudata(L, i, IMAGE_MT); }
LFont*  checkFont(lua_State* L, int i)  { return (LFont*)luaL_checkudata(L, i, FONT_MT); }

static LFont* loadFontPath(lua_State* L, const char* path);

static LFont* gSystemFont = nullptr;
static int    gSystemFontRef = LUA_NOREF;

// The Playdate system font is not ours to ship. A face the game packed stands
// in for it — preferably one with the button glyphs (Ⓐ, Ⓑ) the system font
// has, since games print those with it.
static LFont* systemFont(lua_State* L) {
  if (gSystemFont) return gSystemFont;
  const PdAsset* pick = nullptr;
  for (uint16_t i = 0; i < kPdAssetCount; i++) {
    const char* p = kPdAssets[i].path;
    size_t n = strlen(p);
    if (n <= 4 || strcmp(p + n - 4, ".fnt")) continue;
    if (!pick) pick = &kPdAssets[i];
    if (strstr((const char*)kPdAssets[i].data, "\xE2\x92\xB6")) { pick = &kPdAssets[i]; break; }
  }
  if (!pick) return nullptr;
  char base[128];
  snprintf(base, sizeof(base), "%.*s", (int)(strlen(pick->path) - 4), pick->path);
  gSystemFont = loadFontPath(L, base);
  if (gSystemFont) gSystemFontRef = luaL_ref(L, LUA_REGISTRYINDEX);
  return gSystemFont;
}

LFont* currentFont(lua_State* L) {
  if (!gFont && systemFont(L)) {
    gFont = gSystemFont;
    lua_rawgeti(L, LUA_REGISTRYINDEX, gSystemFontRef);
    gFontRef = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  return gFont;
}

bool loadImage(lua_State*, const char* path, pdg::Bitmap& out) {
  char key[160];
  size_t n = strlen(path);
  if (n > 4 && !strcmp(path + n - 4, ".png")) n -= 4;
  snprintf(key, sizeof(key), "%.*s.pdi", (int)n, path);
  const PdAsset* a = pdAssetFind(key);
  return a && pdg::bitmapFromPdi(out, a->data, a->len);
}

// ---------------------------------------------------------------- state API
static int g_setColor(lua_State* L) { pdg::setSolid((uint8_t)luaL_checkinteger(L, 1)); return 0; }
static int g_getColor(lua_State* L) { lua_pushinteger(L, ctx.ink.color); return 1; }
static int g_setBackgroundColor(lua_State* L) { gBackground = (uint8_t)luaL_checkinteger(L, 1); return 0; }
static int g_getBackgroundColor(lua_State* L) { lua_pushinteger(L, gBackground); return 1; }

static int g_setDitherPattern(lua_State* L) {
  pdg::setDither(numf(L, 1), (uint8_t)luaL_optinteger(L, 2, 7));
  return 0;
}

static int g_setPattern(lua_State* L) {
  uint8_t rows[8], mask[8];
  bool hasMask = false;
  luaL_checktype(L, 1, LUA_TTABLE);
  if (lua_rawlen(L, 1) >= 16) hasMask = true;
  for (int i = 0; i < 8; i++) {
    lua_rawgeti(L, 1, i + 1); rows[i] = (uint8_t)lua_tointeger(L, -1); lua_pop(L, 1);
    if (hasMask) { lua_rawgeti(L, 1, i + 9); mask[i] = (uint8_t)lua_tointeger(L, -1); lua_pop(L, 1); }
  }
  pdg::setPattern(rows, hasMask ? mask : nullptr);
  return 0;
}

static int g_setLineWidth(lua_State* L) { ctx.lineWidth = (int16_t)luaL_checknumber(L, 1); return 0; }
static int g_getLineWidth(lua_State* L) { lua_pushinteger(L, ctx.lineWidth); return 1; }
static int g_setStrokeLocation(lua_State* L) { ctx.stroke = (uint8_t)luaL_checkinteger(L, 1); return 0; }
static int g_getStrokeLocation(lua_State* L) { lua_pushinteger(L, ctx.stroke); return 1; }

static int g_setImageDrawMode(lua_State* L) {
  if (lua_type(L, 1) == LUA_TSTRING) {
    static const char* names[] = {"copy", "whiteTransparent", "blackTransparent", "fillWhite",
                                  "fillBlack", "XOR", "NXOR", "inverted"};
    const char* s = lua_tostring(L, 1);
    for (uint8_t i = 0; i < 8; i++) if (!strcmp(s, names[i])) ctx.mode = i;
  } else {
    ctx.mode = (uint8_t)luaL_checkinteger(L, 1);
  }
  return 0;
}
static int g_getImageDrawMode(lua_State* L) { lua_pushinteger(L, ctx.mode); return 1; }

static int g_setClipRect(lua_State* L) {
  float r[4];
  rectArg(L, 1, r);
  int x = (int)floorf(r[0]) + ctx.offX, y = (int)floorf(r[1]) + ctx.offY;
  ctx.clip = pdg::Rect{(int16_t)x, (int16_t)y, (int16_t)r[2], (int16_t)r[3]};
  return 0;
}
static int g_setScreenClipRect(lua_State* L) {
  float r[4];
  rectArg(L, 1, r);
  ctx.clip = pdg::Rect{(int16_t)r[0], (int16_t)r[1], (int16_t)r[2], (int16_t)r[3]};
  return 0;
}
static int g_getClipRect(lua_State* L) {
  lua_pushinteger(L, ctx.clip.x - ctx.offX); lua_pushinteger(L, ctx.clip.y - ctx.offY);
  lua_pushinteger(L, ctx.clip.w); lua_pushinteger(L, ctx.clip.h);
  return 4;
}
static int g_clearClipRect(lua_State*) { pdg::resetClip(); return 0; }

static int g_setDrawOffset(lua_State* L) {
  ctx.offX = (int16_t)numf(L, 1); ctx.offY = (int16_t)numf(L, 2);
  return 0;
}
static int g_getDrawOffset(lua_State* L) {
  lua_pushinteger(L, ctx.offX); lua_pushinteger(L, ctx.offY);
  return 2;
}

static int g_pushContext(lua_State* L) {
  if (gDepth >= 16) return luaL_error(L, "pushContext: stack overflow");
  Saved& s = gStack[gDepth++];
  s.c = ctx; s.font = gFont; s.fontRef = gFontRef; s.targetRef = gTargetRef;
  if (gFont) { lua_rawgeti(L, LUA_REGISTRYINDEX, gFontRef); gFontRef = luaL_ref(L, LUA_REGISTRYINDEX); }
  if (!lua_isnoneornil(L, 1)) {
    LImage* im = checkImage(L, 1);
    lua_pushvalue(L, 1);
    gTargetRef = luaL_ref(L, LUA_REGISTRYINDEX);
    ctx.target = &im->bm;
    ctx.offX = ctx.offY = 0;
    pdg::resetClip();
  }
  return 0;
}

static int g_popContext(lua_State* L) {
  if (gDepth == 0) return 0;
  Saved& s = gStack[--gDepth];
  if (gTargetRef != s.targetRef) luaL_unref(L, LUA_REGISTRYINDEX, gTargetRef);
  if (gFontRef != s.fontRef) luaL_unref(L, LUA_REGISTRYINDEX, gFontRef);
  ctx = s.c; gFont = s.font; gFontRef = s.fontRef; gTargetRef = s.targetRef;
  return 0;
}

// ---------------------------------------------------------------- primitives
static int g_clear(lua_State* L) {
  pdg::clear((uint8_t)luaL_optinteger(L, 1, gBackground));
  return 0;
}

static int g_fillRect(lua_State* L) { float r[4]; rectArg(L, 1, r); pdg::fillRect(r[0], r[1], r[2], r[3]); return 0; }
static int g_drawRect(lua_State* L) { float r[4]; rectArg(L, 1, r); pdg::drawRect(r[0], r[1], r[2], r[3]); return 0; }

static int g_fillRoundRect(lua_State* L) {
  float r[4];
  int i = rectArg(L, 1, r);
  pdg::fillRoundRect(r[0], r[1], r[2], r[3], numf(L, i));
  return 0;
}
static int g_drawRoundRect(lua_State* L) {
  float r[4];
  int i = rectArg(L, 1, r);
  pdg::drawRoundRect(r[0], r[1], r[2], r[3], numf(L, i));
  return 0;
}

static int g_fillCircleAtPoint(lua_State* L) {
  float x, y;
  int i = pointArg(L, 1, &x, &y);
  float r = numf(L, i);
  pdg::fillEllipse(x - r, y - r, 2 * r + 1, 2 * r + 1);
  return 0;
}
static int g_drawCircleAtPoint(lua_State* L) {
  float x, y;
  int i = pointArg(L, 1, &x, &y);
  float r = numf(L, i);
  pdg::drawEllipse(x - r, y - r, 2 * r + 1, 2 * r + 1);
  return 0;
}
static int g_fillEllipseInRect(lua_State* L) { float r[4]; rectArg(L, 1, r); pdg::fillEllipse(r[0], r[1], r[2], r[3]); return 0; }
static int g_drawEllipseInRect(lua_State* L) { float r[4]; rectArg(L, 1, r); pdg::drawEllipse(r[0], r[1], r[2], r[3]); return 0; }

static int g_drawLine(lua_State* L) {
  float x0, y0, x1, y1;
  if (lua_istable(L, 1) && lua_isnoneornil(L, 2)) {   // a lineSegment
    x0 = field(L, 1, "x1"); y0 = field(L, 1, "y1"); x1 = field(L, 1, "x2"); y1 = field(L, 1, "y2");
  } else {
    int i = pointArg(L, 1, &x0, &y0);
    pointArg(L, i, &x1, &y1);
  }
  pdg::drawLine(x0, y0, x1, y1);
  return 0;
}

static int g_drawPixel(lua_State* L) { float x, y; pointArg(L, 1, &x, &y); pdg::drawPixel(x, y); return 0; }

static int polyArgs(lua_State* L, float* xy, int max) {
  int n = 0;
  int top = lua_gettop(L);
  if (top == 1 && lua_istable(L, 1)) {      // a polygon object or a flat table
    int len = (int)lua_rawlen(L, 1);
    for (int k = 1; k + 1 <= len && n < max; k += 2) {
      lua_rawgeti(L, 1, k); xy[2 * n] = (float)lua_tonumber(L, -1);
      lua_rawgeti(L, 1, k + 1); xy[2 * n + 1] = (float)lua_tonumber(L, -1);
      lua_pop(L, 2); n++;
    }
    return n;
  }
  for (int i = 1; i + 1 <= top && n < max; n++) {
    if (lua_istable(L, i)) { xy[2 * n] = field(L, i, "x"); xy[2 * n + 1] = field(L, i, "y"); i++; }
    else { xy[2 * n] = numf(L, i); xy[2 * n + 1] = numf(L, i + 1); i += 2; }
  }
  return n;
}

static int g_fillPolygon(lua_State* L) { float xy[64]; int n = polyArgs(L, xy, 32); pdg::fillPolygon(xy, n); return 0; }
static int g_drawPolygon(lua_State* L) { float xy[64]; int n = polyArgs(L, xy, 32); pdg::drawPolygon(xy, n, true); return 0; }

static int g_perlin(lua_State* L) {
  lua_pushnumber(L, pdg::perlin(numf(L, 1), numf(L, 2), numf(L, 3), (int)luaL_optinteger(L, 4, 0)));
  return 1;
}

// ---------------------------------------------------------------- text
static LFont* fontArg(lua_State* L, int i) {
  if (lua_isuserdata(L, i)) return checkFont(L, i);
  if (lua_istable(L, i)) {   // a font family: take the regular face
    lua_rawgeti(L, i, 0);
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_getfield(L, i, "regular"); }
    LFont* f = lua_isuserdata(L, -1) ? checkFont(L, lua_gettop(L)) : nullptr;
    lua_pop(L, 1);
    if (f) return f;
  }
  return currentFont(L);
}

static int g_setFont(lua_State* L) {
  LFont* f = checkFont(L, 1);
  // Only the regular variant is drawn here; bold and italic requests are noted
  // and ignored so markup still lays out.
  if (lua_type(L, 2) == LUA_TSTRING && strcmp(lua_tostring(L, 2), "normal")) return 0;
  lua_pushvalue(L, 1);
  if (gFontRef != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, gFontRef);
  gFontRef = luaL_ref(L, LUA_REGISTRYINDEX);
  gFont = f;
  return 0;
}

static int g_getFont(lua_State* L) {
  if (!currentFont(L)) return 0;
  lua_rawgeti(L, LUA_REGISTRYINDEX, gFontRef);
  return 1;
}

static int pushTextSize(lua_State* L, int w, int h) { lua_pushinteger(L, w); lua_pushinteger(L, h); return 2; }

static LFont* fontArg(lua_State* L, int i);

// drawText(text, x, y, [width, height], [font], [leading], [wrap], [align])
static int drawTextCommon(lua_State* L, LFont* f, int first) {
  const char* s = textArg(L, first);
  float x, y;
  int i = pointArg(L, first + 1, &x, &y);
  bool box = lua_isnumber(L, i) && lua_isnumber(L, i + 1);
  int fi = box ? i + 2 : i;
  if (lua_isuserdata(L, fi) || lua_istable(L, fi)) f = fontArg(L, fi);
  if (!f) return 0;
  if (box) {   // width, height given: wrap into the box
    int w = (int)numf(L, i), h = (int)numf(L, i + 1, 10000);
    int lead = lua_isnumber(L, i + 3) ? (int)lua_tonumber(L, i + 3) : 0, uw, uh;
    uint8_t align = (uint8_t)(lua_isnumber(L, i + 5) ? lua_tointeger(L, i + 5) : 0);
    pdg::drawTextInRect(f->f, s, (int)x, (int)y, w, h, align, lead, &uw, &uh);
    return pushTextSize(L, uw, uh);
  }
  int h, w = pdg::drawText(f->f, s, (int)x, (int)y, &h);
  return pushTextSize(L, w, h);
}

static int g_drawText(lua_State* L) { return drawTextCommon(L, currentFont(L), 1); }

static int g_drawTextAligned(lua_State* L) {
  const char* s = textArg(L, 1);
  LFont* f = currentFont(L);
  if (!f) return 0;
  float x, y;
  int i = pointArg(L, 2, &x, &y);
  int savedLead = f->f.leading;
  f->f.leading = (int16_t)(f->f.leading + (int)numf(L, i + 1));
  int h, w = pdg::drawTextAligned(f->f, s, (int)x, (int)y, (uint8_t)luaL_optinteger(L, i, 0), &h);
  f->f.leading = (int16_t)savedLead;
  return pushTextSize(L, w, h);
}

static int g_drawTextInRect(lua_State* L) {
  const char* s = textArg(L, 1);
  float r[4];
  int i = rectArg(L, 2, r);
  int lead = (int)numf(L, i);
  uint8_t align = (uint8_t)luaL_optinteger(L, i + 2, 0);
  LFont* f = lua_isnoneornil(L, i + 3) ? currentFont(L) : fontArg(L, i + 3);
  if (!f) return 0;
  int uw, uh;
  bool cut = pdg::drawTextInRect(f->f, s, (int)r[0], (int)r[1], (int)r[2], (int)r[3], align, lead, &uw, &uh);
  lua_pushinteger(L, uw); lua_pushinteger(L, uh); lua_pushboolean(L, cut);
  return 3;
}

static int g_getTextSize(lua_State* L) {
  const char* s = textArg(L, 1);
  LFont* f = lua_isnoneornil(L, 2) ? currentFont(L) : fontArg(L, 2);
  if (!f) return pushTextSize(L, 0, 0);
  int w, h;
  int16_t saved = f->f.leading;
  f->f.leading = (int16_t)(f->f.leading + (int)numf(L, 3));
  pdg::textSize(f->f, s, &w, &h);
  f->f.leading = saved;
  return pushTextSize(L, w, h);
}

static int g_imageWithText(lua_State* L) {
  const char* s = textArg(L, 1);
  int maxW = (int)luaL_checknumber(L, 2), maxH = (int)numf(L, 3, 10000);
  uint8_t bg = (uint8_t)luaL_optinteger(L, 4, pdg::CLEAR);
  int lead = (int)numf(L, 5);
  uint8_t align = (uint8_t)luaL_optinteger(L, 7, 0);
  LFont* f = lua_isnoneornil(L, 8) ? currentFont(L) : fontArg(L, 8);
  if (!f) return 0;
  // Measure by drawing into a scratch the size of the box, then crop.
  pdg::Bitmap scratch;
  if (!pdg::bitmapInit(scratch, (int16_t)maxW, (int16_t)(maxH > 2000 ? 2000 : maxH), pdg::CLEAR)) return luaL_error(L, "out of memory");
  pdg::Ctx saved = ctx;
  ctx.target = &scratch; ctx.offX = ctx.offY = 0; ctx.mode = pdg::MODE_COPY;
  pdg::resetClip();
  int uw, uh;
  bool cut = pdg::drawTextInRect(f->f, s, 0, 0, maxW, scratch.h, align, lead, &uw, &uh);
  ctx = saved;
  int outW = align == pdg::ALIGN_LEFT ? uw : maxW;
  if (outW < 1) outW = 1;
  if (uh < 1) uh = 1;
  LImage* im = pushImage(L);
  if (!pdg::bitmapInit(im->bm, (int16_t)outW, (int16_t)uh, bg)) { pdg::bitmapFree(scratch); return luaL_error(L, "out of memory"); }
  pdg::Ctx s2 = ctx;
  ctx.target = &im->bm; ctx.offX = ctx.offY = 0; ctx.mode = pdg::MODE_COPY;
  pdg::resetClip();
  pdg::drawBitmap(scratch, 0, 0, pdg::UNFLIPPED, 0, 0, outW, uh);
  ctx = s2;
  pdg::bitmapFree(scratch);
  lua_pushboolean(L, cut);
  return 2;
}

// ---------------------------------------------------------------- display images
static int pushCopy(lua_State* L, const pdg::Bitmap& src) {
  LImage* im = pushImage(L);
  if (!pdg::bitmapCopy(im->bm, src)) return luaL_error(L, "out of memory");
  return 1;
}
static int g_getDisplayImage(lua_State* L) { return pushCopy(L, gLastFrame); }
static int g_getWorkingImage(lua_State* L) { return pushCopy(L, gScreen); }

// ---------------------------------------------------------------- image
static int i_new(lua_State* L) {
  if (lua_type(L, 1) == LUA_TSTRING) {
    const char* path = lua_tostring(L, 1);
    LImage* im = pushImage(L);
    if (!loadImage(L, path, im->bm)) {
      lua_pushnil(L);
      lua_pushfstring(L, "image not found: %s", path);
      return 2;
    }
    return 1;
  }
  int w = (int)luaL_checknumber(L, 1), h = (int)luaL_checknumber(L, 2);
  uint8_t bg = (uint8_t)luaL_optinteger(L, 3, pdg::CLEAR);
  LImage* im = pushImage(L);
  if (!pdg::bitmapInit(im->bm, (int16_t)w, (int16_t)h, bg)) return luaL_error(L, "out of memory");
  return 1;
}

static int i_gc(lua_State* L) {
  LImage* im = checkImage(L, 1);
  if (ctx.target == &im->bm) graphicsReset();
  pdg::bitmapFree(im->bm);
  return 0;
}

static int i_draw(lua_State* L) {
  LImage* im = checkImage(L, 1);
  float x, y;
  int i = pointArg(L, 2, &x, &y);
  uint8_t flip = flipArg(L, i);
  int sx = 0, sy = 0, sw = im->bm.w, sh = im->bm.h;
  if (!lua_isnoneornil(L, i + 1)) {
    float r[4];
    rectArg(L, i + 1, r);
    sx = (int)r[0]; sy = (int)r[1]; sw = (int)r[2]; sh = (int)r[3];
  }
  pdg::drawBitmap(im->bm, (int)floorf(x), (int)floorf(y), flip, sx, sy, sw, sh);
  return 0;
}

static int i_drawAnchored(lua_State* L) {
  LImage* im = checkImage(L, 1);
  float x = numf(L, 2), y = numf(L, 3), ax = numf(L, 4), ay = numf(L, 5);
  pdg::drawBitmap(im->bm, (int)floorf(x - ax * im->bm.w), (int)floorf(y - ay * im->bm.h),
                  flipArg(L, 6), 0, 0, im->bm.w, im->bm.h);
  return 0;
}

static int i_drawCentered(lua_State* L) {
  LImage* im = checkImage(L, 1);
  pdg::drawBitmap(im->bm, (int)floorf(numf(L, 2) - im->bm.w / 2.0f), (int)floorf(numf(L, 3) - im->bm.h / 2.0f),
                  flipArg(L, 4), 0, 0, im->bm.w, im->bm.h);
  return 0;
}

static int i_drawIgnoringOffset(lua_State* L) {
  int16_t ox = ctx.offX, oy = ctx.offY;
  ctx.offX = ctx.offY = 0;
  i_draw(L);
  ctx.offX = ox; ctx.offY = oy;
  return 0;
}

static int i_drawScaled(lua_State* L) {
  LImage* im = checkImage(L, 1);
  float s = numf(L, 4, 1);
  pdg::drawBitmapScaled(im->bm, (int)floorf(numf(L, 2)), (int)floorf(numf(L, 3)), s, numf(L, 5, s));
  return 0;
}

static int i_drawFaded(lua_State* L) {
  LImage* im = checkImage(L, 1);
  pdg::drawBitmapFaded(im->bm, (int)floorf(numf(L, 2)), (int)floorf(numf(L, 3)), numf(L, 4, 1),
                       (uint8_t)luaL_optinteger(L, 5, 7));
  return 0;
}

static int i_rotatedImage(lua_State* L) {
  LImage* im = checkImage(L, 1);
  float s = numf(L, 3, 1);
  LImage* out = pushImage(L);
  if (!pdg::rotated(out->bm, im->bm, numf(L, 2), s, numf(L, 4, s))) return luaL_error(L, "out of memory");
  return 1;
}

static int i_drawRotated(lua_State* L) {
  LImage* im = checkImage(L, 1);
  float s = numf(L, 5, 1);
  pdg::Bitmap tmp;
  if (!pdg::rotated(tmp, im->bm, numf(L, 4), s, numf(L, 6, s))) return luaL_error(L, "out of memory");
  pdg::drawBitmap(tmp, (int)floorf(numf(L, 2) - tmp.w / 2.0f), (int)floorf(numf(L, 3) - tmp.h / 2.0f),
                  pdg::UNFLIPPED, 0, 0, tmp.w, tmp.h);
  pdg::bitmapFree(tmp);
  return 0;
}

static int i_scaledImage(lua_State* L) {
  LImage* im = checkImage(L, 1);
  float s = numf(L, 2, 1), ys = numf(L, 3, s);
  LImage* out = pushImage(L);
  int w = (int)lrintf(im->bm.w * s), h = (int)lrintf(im->bm.h * ys);
  if (!pdg::bitmapInit(out->bm, (int16_t)w, (int16_t)h, pdg::CLEAR)) return luaL_error(L, "out of memory");
  pdg::Ctx saved = ctx;
  ctx.target = &out->bm; ctx.offX = ctx.offY = 0; ctx.mode = pdg::MODE_COPY;
  pdg::resetClip();
  pdg::drawBitmapScaled(im->bm, 0, 0, s, ys);
  ctx = saved;
  return 1;
}

static int i_invertedImage(lua_State* L) {
  LImage* im = checkImage(L, 1);
  LImage* out = pushImage(L);
  if (!pdg::bitmapCopy(out->bm, im->bm)) return luaL_error(L, "out of memory");
  size_t n = (size_t)out->bm.stride * out->bm.h;
  for (size_t k = 0; k < n; k++) out->bm.px[k] = (uint8_t)~out->bm.px[k];
  return 1;
}

static int i_fadedImage(lua_State* L) {
  LImage* im = checkImage(L, 1);
  LImage* out = pushImage(L);
  if (!pdg::bitmapInit(out->bm, im->bm.w, im->bm.h, pdg::CLEAR)) return luaL_error(L, "out of memory");
  pdg::Ctx saved = ctx;
  ctx.target = &out->bm; ctx.offX = ctx.offY = 0; ctx.mode = pdg::MODE_COPY;
  pdg::resetClip();
  pdg::drawBitmapFaded(im->bm, 0, 0, numf(L, 2, 1), (uint8_t)luaL_optinteger(L, 3, 7));
  ctx = saved;
  return 1;
}

static int i_copy(lua_State* L) { return pushCopy(L, checkImage(L, 1)->bm); }

static int i_getSize(lua_State* L) {
  LImage* im = checkImage(L, 1);
  lua_pushinteger(L, im->bm.w); lua_pushinteger(L, im->bm.h);
  return 2;
}

static int i_clear(lua_State* L) {
  pdg::bitmapFill(checkImage(L, 1)->bm, (uint8_t)luaL_checkinteger(L, 2));
  return 0;
}

static int i_addMask(lua_State* L) {
  LImage* im = checkImage(L, 1);
  bool opaque = lua_isnoneornil(L, 2) ? true : lua_toboolean(L, 2);
  if (!im->bm.mask) pdg::bitmapAddMask(im->bm, opaque);
  return 0;
}
static int i_hasMask(lua_State* L) { lua_pushboolean(L, checkImage(L, 1)->bm.mask != nullptr); return 1; }
static int i_removeMask(lua_State* L) {
  LImage* im = checkImage(L, 1);
  if (im->bm.mask) { pdg::release(im->bm.mask); im->bm.mask = nullptr; }
  return 0;
}

static int i_getMaskImage(lua_State* L) {
  LImage* im = checkImage(L, 1);
  LImage* out = pushImage(L);
  if (!pdg::bitmapInit(out->bm, im->bm.w, im->bm.h, pdg::WHITE)) return luaL_error(L, "out of memory");
  if (im->bm.mask) memcpy(out->bm.px, im->bm.mask, (size_t)im->bm.stride * im->bm.h);
  return 1;
}

static int i_setMaskImage(lua_State* L) {
  LImage* im = checkImage(L, 1);
  LImage* m = checkImage(L, 2);
  if (!pdg::bitmapAddMask(im->bm, true)) return luaL_error(L, "out of memory");
  for (int y = 0; y < im->bm.h; y++)
    for (int x = 0; x < im->bm.w; x++) {
      bool on = x < m->bm.w && y < m->bm.h && pdg::getPx(m->bm, x, y) && pdg::isOpaque(m->bm, x, y);
      uint8_t bit = (uint8_t)(1u << (x & 7));
      uint8_t& b = im->bm.mask[y * im->bm.stride + (x >> 3)];
      b = on ? (uint8_t)(b | bit) : (uint8_t)(b & ~bit);
    }
  return 0;
}

static int i_setInverted(lua_State* L) { checkImage(L, 1)->bm.inverted = lua_toboolean(L, 2); return 0; }

static int i_sample(lua_State* L) {
  LImage* im = checkImage(L, 1);
  int x = (int)numf(L, 2), y = (int)numf(L, 3);
  if (x < 0 || y < 0 || x >= im->bm.w || y >= im->bm.h || !pdg::isOpaque(im->bm, x, y)) lua_pushinteger(L, pdg::CLEAR);
  else lua_pushinteger(L, pdg::getPx(im->bm, x, y) != im->bm.inverted ? pdg::WHITE : pdg::BLACK);
  return 1;
}

static int i_index(lua_State* L) {
  LImage* im = checkImage(L, 1);
  const char* k = lua_tostring(L, 2);
  if (k && !strcmp(k, "width")) { lua_pushinteger(L, im->bm.w); return 1; }
  if (k && !strcmp(k, "height")) { lua_pushinteger(L, im->bm.h); return 1; }
  luaL_getmetatable(L, IMAGE_MT);
  lua_getfield(L, -1, "__methods");
  lua_pushvalue(L, 2);
  lua_rawget(L, -2);
  return 1;
}

// Image tables: "<path>-table-W-H" grids or "<path>-table-1..N" sequences,
// returned to Lua as a list of images (CoreLibs wraps it in the imagetable API).
static int g_loadImageTable(lua_State* L) {
  const char* path = luaL_checkstring(L, 1);
  char prefix[160];
  snprintf(prefix, sizeof(prefix), "%s-table-", path);
  size_t pn = strlen(prefix);
  lua_newtable(L);
  int count = 0;
  for (int n = 1;; n++) {
    char key[180];
    snprintf(key, sizeof(key), "%s%d.pdi", prefix, n);
    const PdAsset* a = pdAssetFind(key);
    if (!a) break;
    LImage* im = pushImage(L);
    if (!pdg::bitmapFromPdi(im->bm, a->data, a->len)) return luaL_error(L, "bad image %s", key);
    lua_rawseti(L, -2, ++count);
  }
  if (count) return 1;
  const PdAsset* a = pdAssetFindPrefix(prefix);
  int cw, ch;
  if (!a || sscanf(a->path + pn, "%d-%d.pdi", &cw, &ch) != 2 || cw <= 0 || ch <= 0) { lua_pushnil(L); return 1; }
  pdg::Bitmap sheet;
  if (!pdg::bitmapFromPdi(sheet, a->data, a->len)) return luaL_error(L, "bad image %s", a->path);
  for (int y = 0; y + ch <= sheet.h; y += ch)
    for (int x = 0; x + cw <= sheet.w; x += cw) {
      LImage* im = pushImage(L);
      if (!pdg::bitmapInit(im->bm, (int16_t)cw, (int16_t)ch, pdg::CLEAR)) { pdg::bitmapFree(sheet); return luaL_error(L, "out of memory"); }
      pdg::Ctx saved = ctx;
      ctx.target = &im->bm; ctx.offX = ctx.offY = 0; ctx.mode = pdg::MODE_COPY;
      pdg::resetClip();
      pdg::drawBitmap(sheet, 0, 0, pdg::UNFLIPPED, x, y, cw, ch);
      ctx = saved;
      lua_rawseti(L, -2, ++count);
    }
  pdg::bitmapFree(sheet);
  return 1;
}

// ---------------------------------------------------------------- font
static LFont* loadFontPath(lua_State* L, const char* path) {
  char key[160];
  snprintf(key, sizeof(key), "%s.fnt", path);
  const PdAsset* fnt = pdAssetFind(key);
  snprintf(key, sizeof(key), "%s-table-", path);
  const PdAsset* table = pdAssetFindPrefix(key);
  int cw, ch;
  if (!fnt || !table || sscanf(table->path + strlen(key), "%d-%d.pdi", &cw, &ch) != 2) return nullptr;
  LFont* f = (LFont*)lua_newuserdatauv(L, sizeof(LFont), 0);
  new (f) LFont();
  luaL_setmetatable(L, FONT_MT);
  if (!pdg::fontLoad(f->f, (const char*)fnt->data, table->data, table->len, (int16_t)cw, (int16_t)ch)) {
    lua_pop(L, 1);
    return nullptr;
  }
  return f;
}

// "/System/Fonts/Roobert-11-Bold" and friends live in the Playdate firmware,
// not the game. Stand in the packed face whose cell height is closest to the
// size in the name — a fresh instance, so setLeading on it stays local.
static bool loadSystemStandIn(lua_State* L, const char* path) {
  if (strncmp(path, "/System/Fonts/", 14)) return false;
  int want = 0;
  for (const char* p = path + 14; *p && !want; p++) if (*p >= '0' && *p <= '9') want = atoi(p);
  const PdAsset* best = nullptr;
  int bestDiff = 1 << 30;
  for (uint16_t i = 0; i < kPdAssetCount; i++) {
    const char* p = kPdAssets[i].path;
    const char* t = strstr(p, "-table-");
    int cw, ch;
    if (!t || sscanf(t, "-table-%d-%d.pdi", &cw, &ch) != 2) continue;
    char fnt[160];
    snprintf(fnt, sizeof(fnt), "%.*s.fnt", (int)(t - p), p);
    if (!pdAssetFind(fnt)) continue;
    int diff = abs(ch - (want ? want + 3 : 14));   // a 11 pt face has ~14 px cells
    if (diff < bestDiff) { bestDiff = diff; best = &kPdAssets[i]; }
  }
  if (!best) return false;
  char base[160];
  snprintf(base, sizeof(base), "%.*s", (int)(strstr(best->path, "-table-") - best->path), best->path);
  return loadFontPath(L, base) != nullptr;
}

static int f_new(lua_State* L) {
  const char* path = luaL_checkstring(L, 1);
  if (!loadFontPath(L, path) && !loadSystemStandIn(L, path)) {
    lua_pushnil(L);
    lua_pushfstring(L, "font not found: %s", path);
    return 2;
  }
  return 1;
}

static int f_newFamily(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_newtable(L);
  lua_pushnil(L);
  while (lua_next(L, 1)) {
    if (lua_type(L, -1) == LUA_TSTRING) {
      if (!loadFontPath(L, lua_tostring(L, -1))) lua_pushnil(L);
      lua_pushvalue(L, -3);
      lua_insert(L, -2);
      lua_settable(L, -5);
    }
    lua_pop(L, 1);
  }
  return 1;
}

static int f_gc(lua_State* L) {
  LFont* f = checkFont(L, 1);
  if (gFont == f) gFont = nullptr;
  if (gSystemFont == f) gSystemFont = nullptr;
  pdg::fontFree(f->f);
  return 0;
}

static int f_drawText(lua_State* L) { return drawTextCommon(L, checkFont(L, 1), 2); }

static int f_drawTextAligned(lua_State* L) {
  LFont* f = checkFont(L, 1);
  const char* s = textArg(L, 2);
  float x, y;
  int i = pointArg(L, 3, &x, &y);
  int h, w = pdg::drawTextAligned(f->f, s, (int)x, (int)y, (uint8_t)luaL_optinteger(L, i, 0), &h);
  return pushTextSize(L, w, h);
}

static int f_getTextWidth(lua_State* L) {
  LFont* f = checkFont(L, 1);
  int w;
  pdg::textSize(f->f, textArg(L, 2), &w, nullptr);
  lua_pushinteger(L, w);
  return 1;
}
static int f_getHeight(lua_State* L) { lua_pushinteger(L, checkFont(L, 1)->f.cellH); return 1; }
static int f_setTracking(lua_State* L) { checkFont(L, 1)->f.tracking = (int16_t)luaL_checknumber(L, 2); return 0; }
static int f_getTracking(lua_State* L) { lua_pushinteger(L, checkFont(L, 1)->f.tracking); return 1; }
static int f_setLeading(lua_State* L) { checkFont(L, 1)->f.leading = (int16_t)luaL_checknumber(L, 2); return 0; }
static int f_getLeading(lua_State* L) { lua_pushinteger(L, checkFont(L, 1)->f.leading); return 1; }

static int g_getSystemFont(lua_State* L) {
  if (!systemFont(L)) return 0;
  lua_rawgeti(L, LUA_REGISTRYINDEX, gSystemFontRef);
  return 1;
}

// ---------------------------------------------------------------- registration
static void setInts(lua_State* L, const char* const* names, int n, int first = 0) {
  for (int i = 0; i < n; i++) { lua_pushinteger(L, first + i); lua_setfield(L, -2, names[i]); }
}

void openGraphics(lua_State* L) {
  ctx = pdg::Ctx();
  ctx.target = &gScreen;
  gDepth = 0; gFont = nullptr; gFontRef = LUA_NOREF; gTargetRef = LUA_NOREF;
  gSystemFont = nullptr; gSystemFontRef = LUA_NOREF;
  gBackground = pdg::WHITE;

  static const luaL_Reg imageMethods[] = {
    {"draw", i_draw}, {"drawAnchored", i_drawAnchored}, {"drawCentered", i_drawCentered},
    {"drawIgnoringOffset", i_drawIgnoringOffset}, {"drawScaled", i_drawScaled},
    {"drawFaded", i_drawFaded}, {"drawRotated", i_drawRotated}, {"rotatedImage", i_rotatedImage},
    {"scaledImage", i_scaledImage}, {"invertedImage", i_invertedImage}, {"fadedImage", i_fadedImage},
    {"copy", i_copy}, {"getSize", i_getSize}, {"clear", i_clear}, {"addMask", i_addMask},
    {"hasMask", i_hasMask}, {"removeMask", i_removeMask}, {"getMaskImage", i_getMaskImage},
    {"setMaskImage", i_setMaskImage}, {"setInverted", i_setInverted}, {"sample", i_sample},
    {nullptr, nullptr},
  };
  luaL_newmetatable(L, IMAGE_MT);
  lua_pushcfunction(L, i_gc); lua_setfield(L, -2, "__gc");
  lua_pushcfunction(L, i_index); lua_setfield(L, -2, "__index");
  luaL_newlib(L, imageMethods); lua_setfield(L, -2, "__methods");
  lua_pop(L, 1);

  static const luaL_Reg fontMethods[] = {
    {"drawText", f_drawText}, {"drawTextAligned", f_drawTextAligned}, {"getTextWidth", f_getTextWidth},
    {"getHeight", f_getHeight}, {"setTracking", f_setTracking}, {"getTracking", f_getTracking},
    {"setLeading", f_setLeading}, {"getLeading", f_getLeading}, {nullptr, nullptr},
  };
  luaL_newmetatable(L, FONT_MT);
  lua_pushcfunction(L, f_gc); lua_setfield(L, -2, "__gc");
  luaL_newlib(L, fontMethods); lua_setfield(L, -2, "__index");
  lua_pop(L, 1);

  static const luaL_Reg gfxFns[] = {
    {"setColor", g_setColor}, {"getColor", g_getColor},
    {"setBackgroundColor", g_setBackgroundColor}, {"getBackgroundColor", g_getBackgroundColor},
    {"setDitherPattern", g_setDitherPattern}, {"setPattern", g_setPattern},
    {"setLineWidth", g_setLineWidth}, {"getLineWidth", g_getLineWidth},
    {"setStrokeLocation", g_setStrokeLocation}, {"getStrokeLocation", g_getStrokeLocation},
    {"setImageDrawMode", g_setImageDrawMode}, {"getImageDrawMode", g_getImageDrawMode},
    {"setClipRect", g_setClipRect}, {"getClipRect", g_getClipRect}, {"clearClipRect", g_clearClipRect},
    {"setScreenClipRect", g_setScreenClipRect}, {"getScreenClipRect", g_getClipRect},
    {"setDrawOffset", g_setDrawOffset}, {"getDrawOffset", g_getDrawOffset},
    {"pushContext", g_pushContext}, {"popContext", g_popContext},
    {"clear", g_clear}, {"fillRect", g_fillRect}, {"drawRect", g_drawRect},
    {"fillRoundRect", g_fillRoundRect}, {"drawRoundRect", g_drawRoundRect},
    {"fillCircleAtPoint", g_fillCircleAtPoint}, {"drawCircleAtPoint", g_drawCircleAtPoint},
    {"fillEllipseInRect", g_fillEllipseInRect}, {"drawEllipseInRect", g_drawEllipseInRect},
    {"fillCircleInRect", g_fillEllipseInRect}, {"drawCircleInRect", g_drawEllipseInRect},
    {"drawLine", g_drawLine}, {"drawPixel", g_drawPixel},
    {"fillPolygon", g_fillPolygon}, {"drawPolygon", g_drawPolygon},
    {"fillTriangle", g_fillPolygon}, {"drawTriangle", g_drawPolygon},
    {"perlin", g_perlin},
    {"setFont", g_setFont}, {"getFont", g_getFont}, {"getSystemFont", g_getSystemFont},
    {"drawText", g_drawText}, {"drawTextAligned", g_drawTextAligned},
    {"drawTextInRect", g_drawTextInRect}, {"getTextSize", g_getTextSize},
    {"imageWithText", g_imageWithText},
    {"getDisplayImage", g_getDisplayImage}, {"getWorkingImage", g_getWorkingImage},
    {"__loadImageTable", g_loadImageTable},
    {nullptr, nullptr},
  };

  lua_getglobal(L, "playdate");
  luaL_newlib(L, gfxFns);

  static const char* const colors[] = {"kColorBlack", "kColorWhite", "kColorClear", "kColorXOR"};
  setInts(L, colors, 4);
  static const char* const modes[] = {"kDrawModeCopy", "kDrawModeWhiteTransparent", "kDrawModeBlackTransparent",
                                      "kDrawModeFillWhite", "kDrawModeFillBlack", "kDrawModeXOR",
                                      "kDrawModeNXOR", "kDrawModeInverted"};
  setInts(L, modes, 8);
  static const char* const flips[] = {"kImageUnflipped", "kImageFlippedX", "kImageFlippedY", "kImageFlippedXY"};
  setInts(L, flips, 4);
  static const char* const strokes[] = {"kStrokeCentered", "kStrokeOutside", "kStrokeInside"};
  setInts(L, strokes, 3);
  static const char* const lines[] = {"kLineCapStyleButt", "kLineCapStyleSquare", "kLineCapStyleRound"};
  setInts(L, lines, 3);

  // playdate.graphics.image
  static const luaL_Reg imageFns[] = {{"new", i_new}, {nullptr, nullptr}};
  luaL_newlib(L, imageFns);
  static const char* const dithers[] = {"kDitherTypeNone", "kDitherTypeDiagonalLine", "kDitherTypeVerticalLine",
                                        "kDitherTypeHorizontalLine", "kDitherTypeScreen", "kDitherTypeBayer2x2",
                                        "kDitherTypeBayer4x4", "kDitherTypeBayer8x8", "kDitherTypeFloydSteinberg",
                                        "kDitherTypeBurkes", "kDitherTypeAtkinson"};
  setInts(L, dithers, 11);
  luaL_getmetatable(L, IMAGE_MT);
  lua_getfield(L, -1, "__methods");
  lua_remove(L, -2);
  lua_setfield(L, -2, "__methods");   // so CoreLibs can add Lua methods to images
  lua_setfield(L, -2, "image");

  // playdate.graphics.font
  static const luaL_Reg fontFns[] = {{"new", f_new}, {"newFamily", f_newFamily}, {nullptr, nullptr}};
  luaL_newlib(L, fontFns);
  lua_pushstring(L, "normal"); lua_setfield(L, -2, "kVariantNormal");
  lua_pushstring(L, "bold"); lua_setfield(L, -2, "kVariantBold");
  lua_pushstring(L, "italic"); lua_setfield(L, -2, "kVariantItalic");
  lua_setfield(L, -2, "font");

  lua_setfield(L, -2, "graphics");
  lua_pop(L, 1);
}

}  // namespace pdrt
