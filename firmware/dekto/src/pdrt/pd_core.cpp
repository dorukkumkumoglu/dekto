// pd_core.cpp — the runtime: Lua state, import, playdate.* system calls,
// files, input, the frame driver and the screen handed to the host.
#include "pdrt.h"
#include "pd_assets.h"
#include "pd_lua.h"
#include "pd_sound.h"
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pdg {
static pdrt::Host* gHostRef = nullptr;
static bool gFastAlloc = false;   // set while the screen buffers are allocated
void* alloc(size_t n) {
  if (gFastAlloc && gHostRef->allocFast)
    if (void* p = gHostRef->allocFast(n)) return p;
  return gHostRef->alloc(n);
}
void  release(void* p) { gHostRef->release(p); }
}  // namespace pdg

// ---------------------------------------------------------------- assets
const PdAsset* pdAssetFind(const char* path) {
  for (uint16_t i = 0; i < kPdAssetCount; i++)
    if (!strcmp(kPdAssets[i].path, path)) return &kPdAssets[i];
  return nullptr;
}

const PdAsset* pdAssetFindPrefix(const char* prefix) {
  size_t n = strlen(prefix);
  for (uint16_t i = 0; i < kPdAssetCount; i++)
    if (!strncmp(kPdAssets[i].path, prefix, n)) return &kPdAssets[i];
  return nullptr;
}

namespace pdrt {

static Host       gHost;
static lua_State* L = nullptr;
static char       gError[512];
static bool       gFailed = false;
static uint32_t   gBootMs = 0;

// Input as the game sees it this frame.
static uint8_t gCur = 0, gPrev = 0;
static float   gCrank = 0, gCrankPrevFrame = 0, gCrankLastQuery = 0;
static float   gRefresh = 30;

// Display state.
static int16_t gDispOffX = 0, gDispOffY = 0;
static bool    gDispInverted = false;
static uint8_t gDispScale = 1;
// What the panel gets, read by the host every frame. Allocated with the two
// screen buffers (fast RAM when the host has it) and freed with them, so a
// game that is not running holds none of it: on the device that is 12 KB of
// internal RAM the Assistant needs for a second TLS connection.
constexpr size_t OUT_BYTES = pdg::SCREEN_H * (pdg::SCREEN_W / 8);
static uint8_t* gOut = nullptr;
static char    gName[64] = "Game";

// FPS, measured over the last second of frames.
static uint32_t gFpsWindowStart = 0;
static uint16_t gFpsCount = 0, gFps = 0;

static uint32_t ms() { return gHost.millis() - gBootMs; }

static void logLine(const char* s) {
  if (gHost.log) gHost.log(s);
}

static void fail(const char* msg) {
  snprintf(gError, sizeof(gError), "%s", msg ? msg : "unknown error");
  gFailed = true;
  logLine(gError);
}

static int traceback(lua_State* Ls) {
  const char* m = lua_tostring(Ls, 1);
  luaL_traceback(Ls, Ls, m ? m : "(error object)", 1);
  return 1;
}

// Calls the function on top of the stack with `nargs` below it, protected.
static bool pcall(int nargs, int nres) {
  int base = lua_gettop(L) - nargs;
  lua_pushcfunction(L, traceback);
  lua_insert(L, base);
  int rc = lua_pcall(L, nargs, nres, base);
  lua_remove(L, base);
  if (rc != LUA_OK) {
    fail(lua_tostring(L, -1));
    lua_pop(L, 1);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- import
// Playdate resolves imports at compile time from the project root; here they
// resolve at run time from the pack, once each, in the same order.
static int l_import(lua_State* Ls) {
  const char* name = luaL_checkstring(Ls, 1);
  char key[160];
  size_t n = strlen(name);
  if (n > 4 && !strcmp(name + n - 4, ".lua")) n -= 4;
  snprintf(key, sizeof(key), "%.*s.lua", (int)n, name);
  lua_getfield(Ls, LUA_REGISTRYINDEX, "pdrt.imported");
  lua_getfield(Ls, -1, key);
  if (lua_toboolean(Ls, -1)) return 0;
  lua_pop(Ls, 1);
  lua_pushboolean(Ls, 1);
  lua_setfield(Ls, -2, key);
  const PdAsset* a = pdAssetFind(key);
  if (!a) return luaL_error(Ls, "import: no such file '%s'", key);
  char chunk[170];
  snprintf(chunk, sizeof(chunk), "@%s", key);
  if (luaL_loadbuffer(Ls, (const char*)a->data, a->len, chunk) != LUA_OK) return lua_error(Ls);
  lua_call(Ls, 0, 0);
  return 0;
}

// ---------------------------------------------------------------- input
static int l_setInput(lua_State* Ls) {
  gPrev = gCur;
  gCur = (uint8_t)luaL_checkinteger(Ls, 1);
  gCrankPrevFrame = gCrank;
  gCrank = (float)luaL_checknumber(Ls, 2);
  return 0;
}

static uint8_t buttonArg(lua_State* Ls, int i) {
  if (lua_type(Ls, i) == LUA_TSTRING) {
    const char* s = lua_tostring(Ls, i);
    if (!strcmp(s, "a")) return BTN_A;
    if (!strcmp(s, "b")) return BTN_B;
    if (!strcmp(s, "up")) return BTN_UP;
    if (!strcmp(s, "down")) return BTN_DOWN;
    if (!strcmp(s, "left")) return BTN_LEFT;
    if (!strcmp(s, "right")) return BTN_RIGHT;
    return 0;
  }
  return (uint8_t)luaL_checkinteger(Ls, i);
}

static int l_buttonIsPressed(lua_State* Ls)    { lua_pushboolean(Ls, gCur & buttonArg(Ls, 1)); return 1; }
static int l_buttonJustPressed(lua_State* Ls)  { uint8_t b = buttonArg(Ls, 1); lua_pushboolean(Ls, (gCur & b) && !(gPrev & b)); return 1; }
static int l_buttonJustReleased(lua_State* Ls) { uint8_t b = buttonArg(Ls, 1); lua_pushboolean(Ls, !(gCur & b) && (gPrev & b)); return 1; }

static int l_getButtonState(lua_State* Ls) {
  lua_pushinteger(Ls, gCur);
  lua_pushinteger(Ls, gCur & ~gPrev);
  lua_pushinteger(Ls, ~gCur & gPrev & 0x3F);
  return 3;
}

static float wrap180(float d) {
  while (d > 180) d -= 360;
  while (d < -180) d += 360;
  return d;
}

static int l_getCrankPosition(lua_State* Ls) { lua_pushnumber(Ls, gCrank); return 1; }
static int l_getCrankChange(lua_State* Ls) {
  float d = wrap180(gCrank - gCrankLastQuery);
  gCrankLastQuery = gCrank;
  lua_pushnumber(Ls, d);
  lua_pushnumber(Ls, d);
  return 2;
}
static int l_frameCrankChange(lua_State* Ls) { lua_pushnumber(Ls, wrap180(gCrank - gCrankPrevFrame)); return 1; }
static int l_isCrankDocked(lua_State* Ls) { lua_pushboolean(Ls, 0); return 1; }

// ---------------------------------------------------------------- time
static void civil(int64_t days, int* y, int* m, int* d) {
  // Howard Hinnant's days-to-civil, from 1970-01-01.
  days += 719468;
  int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  unsigned doe = (unsigned)(days - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  *d = (int)(doy - (153 * mp + 2) / 5 + 1);
  *m = (int)(mp < 10 ? mp + 3 : mp - 9);
  *y = (int)(yoe + era * 400 + (*m <= 2));
}

static int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

static constexpr int64_t EPOCH_2000 = 946684800;   // Playdate counts from 2000-01-01

static int64_t secondsNow() { return (int64_t)gHost.epochSeconds + ms() / 1000; }

static void pushTime(lua_State* Ls, int64_t sec2000, int msPart) {
  int64_t unix = sec2000 + EPOCH_2000;
  int64_t days = unix >= 0 ? unix / 86400 : (unix - 86399) / 86400;
  int64_t rem = unix - days * 86400;
  int y, m, d;
  civil(days, &y, &m, &d);
  lua_createtable(Ls, 0, 8);
  lua_pushinteger(Ls, y); lua_setfield(Ls, -2, "year");
  lua_pushinteger(Ls, m); lua_setfield(Ls, -2, "month");
  lua_pushinteger(Ls, d); lua_setfield(Ls, -2, "day");
  lua_pushinteger(Ls, (int)((days + 4) % 7 + 7) % 7 + 1); lua_setfield(Ls, -2, "weekday");
  lua_pushinteger(Ls, (int)(rem / 3600)); lua_setfield(Ls, -2, "hour");
  lua_pushinteger(Ls, (int)(rem / 60 % 60)); lua_setfield(Ls, -2, "minute");
  lua_pushinteger(Ls, (int)(rem % 60)); lua_setfield(Ls, -2, "second");
  lua_pushinteger(Ls, msPart); lua_setfield(Ls, -2, "millisecond");
}

static int l_getCurrentTimeMilliseconds(lua_State* Ls) { lua_pushinteger(Ls, ms()); return 1; }
static int l_getSecondsSinceEpoch(lua_State* Ls) {
  lua_pushinteger(Ls, (lua_Integer)secondsNow());
  lua_pushinteger(Ls, ms() % 1000);
  return 2;
}
static int l_getTime(lua_State* Ls) { pushTime(Ls, secondsNow(), (int)(ms() % 1000)); return 1; }
static int l_timeFromEpoch(lua_State* Ls) {
  pushTime(Ls, (int64_t)luaL_checknumber(Ls, 1), (int)luaL_optinteger(Ls, 2, 0));
  return 1;
}
static int l_epochFromTime(lua_State* Ls) {
  luaL_checktype(Ls, 1, LUA_TTABLE);
  auto get = [&](const char* k, int def) {
    lua_getfield(Ls, 1, k);
    int v = lua_isnumber(Ls, -1) ? (int)lua_tointeger(Ls, -1) : def;
    lua_pop(Ls, 1);
    return v;
  };
  int64_t days = daysFromCivil(get("year", 2000), get("month", 1), get("day", 1));
  int64_t s = days * 86400 + get("hour", 0) * 3600 + get("minute", 0) * 60 + get("second", 0) - EPOCH_2000;
  lua_pushinteger(Ls, (lua_Integer)s);
  lua_pushinteger(Ls, get("millisecond", 0));
  return 2;
}

static uint32_t gElapsedStart = 0;
static int l_resetElapsedTime(lua_State*) { gElapsedStart = ms(); return 0; }
static int l_getElapsedTime(lua_State* Ls) { lua_pushnumber(Ls, (ms() - gElapsedStart) / 1000.0); return 1; }

static int l_getFPS(lua_State* Ls) { lua_pushinteger(Ls, gFps); return 1; }
static int l_drawFPS(lua_State* Ls) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", gFps);
  int x = (int)luaL_optinteger(Ls, 1, 0), y = (int)luaL_optinteger(Ls, 2, 0);
  LFont* f = currentFont(Ls);
  pdg::Ctx saved = pdg::ctx;
  pdg::ctx.mode = pdg::MODE_COPY;
  pdg::setSolid(pdg::WHITE);
  pdg::fillRect((float)x, (float)y, 14, 12);
  if (f) pdg::drawText(f->f, buf, x + 1, y);
  pdg::ctx = saved;
  return 0;
}

static int l_false(lua_State* Ls) { lua_pushboolean(Ls, 0); return 1; }
static int l_nop(lua_State*) { return 0; }
static int l_battery(lua_State* Ls) { lua_pushnumber(Ls, 100); return 1; }

static int l_print(lua_State* Ls) {
  int n = lua_gettop(Ls);   // before buffinit, which may push a placeholder
  luaL_Buffer b;
  luaL_buffinit(Ls, &b);
  for (int i = 1; i <= n; i++) {
    if (i > 1) luaL_addchar(&b, '\t');
    luaL_tolstring(Ls, i, nullptr);
    luaL_addvalue(&b);
  }
  luaL_pushresult(&b);
  logLine(lua_tostring(Ls, -1));
  return 0;
}

// ---------------------------------------------------------------- display
static int l_setRefreshRate(lua_State* Ls) { gRefresh = (float)luaL_checknumber(Ls, 1); return 0; }
static int l_getRefreshRate(lua_State* Ls) { lua_pushnumber(Ls, gRefresh); return 1; }
static int l_getWidth(lua_State* Ls)  { lua_pushinteger(Ls, pdg::SCREEN_W / gDispScale); return 1; }
static int l_getHeight(lua_State* Ls) { lua_pushinteger(Ls, pdg::SCREEN_H / gDispScale); return 1; }
static int l_getSize(lua_State* Ls) { l_getWidth(Ls); l_getHeight(Ls); return 2; }
static int l_getRect(lua_State* Ls) {
  lua_pushinteger(Ls, 0); lua_pushinteger(Ls, 0); l_getWidth(Ls); l_getHeight(Ls);
  return 4;
}
static int l_setOffset(lua_State* Ls) {
  gDispOffX = (int16_t)luaL_checknumber(Ls, 1); gDispOffY = (int16_t)luaL_checknumber(Ls, 2);
  return 0;
}
static int l_getOffset(lua_State* Ls) { lua_pushinteger(Ls, gDispOffX); lua_pushinteger(Ls, gDispOffY); return 2; }
static int l_setInverted(lua_State* Ls) { gDispInverted = lua_toboolean(Ls, 1); return 0; }
static int l_getInverted(lua_State* Ls) { lua_pushboolean(Ls, gDispInverted); return 1; }
static int l_setScale(lua_State* Ls) {
  int s = (int)luaL_checkinteger(Ls, 1);
  gDispScale = (uint8_t)(s == 2 || s == 4 || s == 8 ? s : 1);
  return 0;
}
static int l_getScale(lua_State* Ls) { lua_pushinteger(Ls, gDispScale); return 1; }

// ---------------------------------------------------------------- files
// Writes go to the host's data directory. Reads look there first, then in the
// packed game, which is how the device treats the bundle and /Data.
struct LFile {
  FILE*          fp = nullptr;
  const uint8_t* mem = nullptr;
  uint32_t       len = 0, pos = 0;
};
constexpr const char* FILE_MT = "playdate.file.file";
enum : int { F_READ = 3, F_WRITE = 4, F_APPEND = 8 };

static void dataPath(char* out, size_t n, const char* path) {
  while (*path == '/') path++;
  snprintf(out, n, "%s/%s", gHost.dataDir, path);
}

static void mkdirs(const char* full) {
  char tmp[256];
  snprintf(tmp, sizeof(tmp), "%s", full);
  for (char* p = tmp + 1; *p; p++) {
    if (*p != '/') continue;
    *p = 0;
    mkdir(tmp, 0777);
    *p = '/';
  }
  mkdir(tmp, 0777);
}

static const PdAsset* packed(const char* path) {
  while (*path == '/') path++;
  return pdAssetFind(path);
}

static int file_open(lua_State* Ls) {
  const char* path = luaL_checkstring(Ls, 1);
  int mode = (int)luaL_optinteger(Ls, 2, F_READ);
  char full[256];
  dataPath(full, sizeof(full), path);
  LFile* f = (LFile*)lua_newuserdatauv(Ls, sizeof(LFile), 0);
  new (f) LFile();
  luaL_setmetatable(Ls, FILE_MT);
  if (mode & (F_WRITE | F_APPEND)) {
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", full);
    char* slash = strrchr(dir, '/');
    if (slash) { *slash = 0; mkdirs(dir); }
    f->fp = fopen(full, (mode & F_APPEND) ? "ab" : "wb");
  } else {
    f->fp = fopen(full, "rb");
    if (!f->fp) {
      const PdAsset* a = packed(path);
      if (a) { f->mem = a->data; f->len = a->len; }
    }
  }
  if (!f->fp && !f->mem) {
    lua_pushnil(Ls);
    lua_pushfstring(Ls, "can't open %s", path);
    return 2;
  }
  return 1;
}

static LFile* checkFile(lua_State* Ls) { return (LFile*)luaL_checkudata(Ls, 1, FILE_MT); }

static int file_close(lua_State* Ls) {
  LFile* f = checkFile(Ls);
  if (f->fp) fclose(f->fp);
  f->fp = nullptr; f->mem = nullptr;
  return 0;
}

static int file_read(lua_State* Ls) {
  LFile* f = checkFile(Ls);
  size_t want = (size_t)luaL_optinteger(Ls, 2, 0x7FFFFFFF);
  luaL_Buffer b;
  luaL_buffinit(Ls, &b);
  if (f->mem) {
    size_t n = f->len - f->pos < want ? f->len - f->pos : want;
    luaL_addlstring(&b, (const char*)f->mem + f->pos, n);
    f->pos += (uint32_t)n;
  } else if (f->fp) {
    char chunk[256];
    while (want) {
      size_t n = fread(chunk, 1, want < sizeof(chunk) ? want : sizeof(chunk), f->fp);
      if (!n) break;
      luaL_addlstring(&b, chunk, n);
      want -= n;
    }
  }
  luaL_pushresult(&b);
  size_t got;
  lua_tolstring(Ls, -1, &got);
  if (!got) { lua_pop(Ls, 1); lua_pushnil(Ls); return 1; }
  lua_pushinteger(Ls, (lua_Integer)got);
  return 2;
}

static int file_readline(lua_State* Ls) {
  LFile* f = checkFile(Ls);
  luaL_Buffer b;
  luaL_buffinit(Ls, &b);
  bool any = false;
  for (;;) {
    int c;
    if (f->mem) c = f->pos < f->len ? f->mem[f->pos++] : EOF;
    else c = f->fp ? fgetc(f->fp) : EOF;
    if (c == EOF) break;
    any = true;
    if (c == '\n') break;
    luaL_addchar(&b, (char)c);
  }
  luaL_pushresult(&b);
  if (!any) { lua_pop(Ls, 1); lua_pushnil(Ls); }
  return 1;
}

static int file_write(lua_State* Ls) {
  LFile* f = checkFile(Ls);
  size_t n;
  const char* s = luaL_checklstring(Ls, 2, &n);
  if (!f->fp) return luaL_error(Ls, "file not open for writing");
  lua_pushinteger(Ls, (lua_Integer)fwrite(s, 1, n, f->fp));
  return 1;
}

static int file_flush(lua_State* Ls) { LFile* f = checkFile(Ls); if (f->fp) fflush(f->fp); return 0; }

static int file_seek(lua_State* Ls) {
  LFile* f = checkFile(Ls);
  long off = (long)luaL_checkinteger(Ls, 2);
  if (f->mem) f->pos = off < 0 ? 0 : (uint32_t)off > f->len ? f->len : (uint32_t)off;
  else if (f->fp) fseek(f->fp, off, SEEK_SET);
  return 0;
}

static int file_tell(lua_State* Ls) {
  LFile* f = checkFile(Ls);
  lua_pushinteger(Ls, f->mem ? f->pos : f->fp ? ftell(f->fp) : 0);
  return 1;
}

static int file_exists(lua_State* Ls) {
  const char* path = luaL_checkstring(Ls, 1);
  char full[256];
  dataPath(full, sizeof(full), path);
  struct stat st;
  lua_pushboolean(Ls, stat(full, &st) == 0 || packed(path) != nullptr);
  return 1;
}

static int file_isdir(lua_State* Ls) {
  const char* path = luaL_checkstring(Ls, 1);
  char full[256];
  dataPath(full, sizeof(full), path);
  struct stat st;
  lua_pushboolean(Ls, stat(full, &st) == 0 && S_ISDIR(st.st_mode));
  return 1;
}

static int file_mkdir(lua_State* Ls) {
  char full[256];
  dataPath(full, sizeof(full), luaL_checkstring(Ls, 1));
  mkdirs(full);
  lua_pushboolean(Ls, 1);
  return 1;
}

static int file_delete(lua_State* Ls) {
  char full[256];
  dataPath(full, sizeof(full), luaL_checkstring(Ls, 1));
  lua_pushboolean(Ls, remove(full) == 0 || rmdir(full) == 0);
  return 1;
}

static int file_getSize(lua_State* Ls) {
  const char* path = luaL_checkstring(Ls, 1);
  char full[256];
  dataPath(full, sizeof(full), path);
  struct stat st;
  if (stat(full, &st) == 0) lua_pushinteger(Ls, (lua_Integer)st.st_size);
  else if (const PdAsset* a = packed(path)) lua_pushinteger(Ls, a->len);
  else lua_pushinteger(Ls, 0);
  return 1;
}

static int file_listFiles(lua_State* Ls) {
  char full[256];
  dataPath(full, sizeof(full), luaL_optstring(Ls, 1, ""));
  lua_newtable(Ls);
  DIR* d = opendir(full);
  if (!d) return 1;
  int i = 0;
  while (struct dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char sub[520];
    snprintf(sub, sizeof(sub), "%s/%s", full, e->d_name);
    struct stat st;
    bool dir = stat(sub, &st) == 0 && S_ISDIR(st.st_mode);
    lua_pushfstring(Ls, dir ? "%s/" : "%s", e->d_name);
    lua_rawseti(Ls, -2, ++i);
  }
  closedir(d);
  return 1;
}

// ---------------------------------------------------------------- metadata
static void pushMetadata(lua_State* Ls) {
  lua_newtable(Ls);
  const PdAsset* a = pdAssetFind("pdxinfo");
  if (!a) return;
  const char* p = (const char*)a->data;
  while (*p) {
    const char* eol = strchr(p, '\n');
    if (!eol) eol = p + strlen(p);
    const char* eq = (const char*)memchr(p, '=', eol - p);
    if (eq) {
      lua_pushlstring(Ls, p, eq - p);
      const char* v = eq + 1;
      size_t vn = eol - v;
      if (vn && v[vn - 1] == '\r') vn--;
      lua_pushlstring(Ls, v, vn);
      if (!strncmp(p, "name=", 5)) snprintf(gName, sizeof(gName), "%.*s", (int)vn, v);
      lua_settable(Ls, -3);
    }
    p = *eol ? eol + 1 : eol;
  }
}

// ---------------------------------------------------------------- setup
static void* luaAlloc(void*, void* ptr, size_t, size_t nsize) {
  if (nsize == 0) { gHost.release(ptr); return nullptr; }
  return gHost.realloc(ptr, nsize);
}

static void openSystem() {
  lua_newtable(L);
  lua_pushvalue(L, -1);
  lua_setglobal(L, "playdate");

  static const luaL_Reg sys[] = {
    {"buttonIsPressed", l_buttonIsPressed}, {"buttonJustPressed", l_buttonJustPressed},
    {"buttonJustReleased", l_buttonJustReleased}, {"getButtonState", l_getButtonState},
    {"getCrankPosition", l_getCrankPosition}, {"getCrankChange", l_getCrankChange},
    {"isCrankDocked", l_isCrankDocked}, {"setCrankSoundsDisabled", l_nop},
    {"getCurrentTimeMilliseconds", l_getCurrentTimeMilliseconds},
    {"getSecondsSinceEpoch", l_getSecondsSinceEpoch}, {"getTime", l_getTime},
    {"getGMTTime", l_getTime}, {"timeFromEpoch", l_timeFromEpoch}, {"GMTTimeFromEpoch", l_timeFromEpoch},
    {"epochFromTime", l_epochFromTime}, {"epochFromGMTTime", l_epochFromTime},
    {"resetElapsedTime", l_resetElapsedTime}, {"getElapsedTime", l_getElapsedTime},
    {"getFPS", l_getFPS}, {"drawFPS", l_drawFPS}, {"getReduceFlashing", l_false},
    {"getFlipped", l_false}, {"setAutoLockDisabled", l_nop}, {"getBatteryPercentage", l_battery},
    {"getBatteryVoltage", l_battery}, {"isSimulator", l_false}, {"setStatsInterval", l_nop},
    {"setCollectsGarbage", l_nop}, {"setMinimumGCTime", l_nop}, {"setGCScaling", l_nop},
    {"__setInput", l_setInput}, {"__frameCrankChange", l_frameCrankChange},
    {nullptr, nullptr},
  };
  luaL_setfuncs(L, sys, 0);
  lua_pushinteger(L, BTN_LEFT); lua_setfield(L, -2, "kButtonLeft");
  lua_pushinteger(L, BTN_RIGHT); lua_setfield(L, -2, "kButtonRight");
  lua_pushinteger(L, BTN_UP); lua_setfield(L, -2, "kButtonUp");
  lua_pushinteger(L, BTN_DOWN); lua_setfield(L, -2, "kButtonDown");
  lua_pushinteger(L, BTN_B); lua_setfield(L, -2, "kButtonB");
  lua_pushinteger(L, BTN_A); lua_setfield(L, -2, "kButtonA");
  lua_pushstring(L, "2.6.2"); lua_setfield(L, -2, "apiVersion");

  pushMetadata(L);
  lua_setfield(L, -2, "metadata");

  static const luaL_Reg disp[] = {
    {"setRefreshRate", l_setRefreshRate}, {"getRefreshRate", l_getRefreshRate},
    {"getWidth", l_getWidth}, {"getHeight", l_getHeight}, {"getSize", l_getSize}, {"getRect", l_getRect},
    {"setOffset", l_setOffset}, {"getOffset", l_getOffset}, {"setInverted", l_setInverted},
    {"getInverted", l_getInverted}, {"setScale", l_setScale}, {"getScale", l_getScale},
    {"setMosaic", l_nop}, {"setFlipped", l_nop}, {"flush", l_nop}, {nullptr, nullptr},
  };
  luaL_newlib(L, disp);
  lua_setfield(L, -2, "display");

  static const luaL_Reg fileFns[] = {
    {"open", file_open}, {"exists", file_exists}, {"isdir", file_isdir}, {"mkdir", file_mkdir},
    {"delete", file_delete}, {"getSize", file_getSize}, {"listFiles", file_listFiles}, {nullptr, nullptr},
  };
  luaL_newlib(L, fileFns);
  lua_pushinteger(L, F_READ); lua_setfield(L, -2, "kFileRead");
  lua_pushinteger(L, F_WRITE); lua_setfield(L, -2, "kFileWrite");
  lua_pushinteger(L, F_APPEND); lua_setfield(L, -2, "kFileAppend");
  lua_pushinteger(L, F_READ); lua_setfield(L, -2, "kFileReadData");
  lua_setfield(L, -2, "file");
  lua_pop(L, 1);

  static const luaL_Reg fileM[] = {
    {"close", file_close}, {"read", file_read}, {"readline", file_readline}, {"write", file_write},
    {"flush", file_flush}, {"seek", file_seek}, {"tell", file_tell}, {nullptr, nullptr},
  };
  luaL_newmetatable(L, FILE_MT);
  luaL_newlib(L, fileM);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, file_close);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  lua_register(L, "import", l_import);
  lua_register(L, "print", l_print);
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "pdrt.imported");
}

static bool runFile(const char* key) {
  lua_pushcfunction(L, l_import);
  lua_pushstring(L, key);
  return pcall(1, 0);
}

bool begin(const Host& host) {
  end();
  gHost = host;
  pdg::gHostRef = &gHost;
  gBootMs = host.millis();
  gFailed = false;
  gError[0] = 0;
  gCur = gPrev = 0;
  gCrank = gCrankPrevFrame = gCrankLastQuery = 0;
  gRefresh = 30;
  gDispOffX = gDispOffY = 0; gDispInverted = false; gDispScale = 1;
  gFps = gFpsCount = 0; gFpsWindowStart = 0;
  soundSetClock(ms);

  pdg::gFastAlloc = true;
  gOut = static_cast<uint8_t*>(pdg::alloc(OUT_BYTES));
  if (gOut) memset(gOut, 0xFF, OUT_BYTES);
  bool screens = gOut &&
                 pdg::bitmapInit(gScreen, pdg::SCREEN_W, pdg::SCREEN_H, pdg::WHITE) &&
                 pdg::bitmapInit(gLastFrame, pdg::SCREEN_W, pdg::SCREEN_H, pdg::WHITE);
  pdg::gFastAlloc = false;
  if (!screens) {
    fail("out of memory for the screen");
    return false;
  }
  L = lua_newstate(luaAlloc, nullptr);
  if (!L) { fail("out of memory for Lua"); return false; }
  // Games allocate small tables every frame (vectors, points, strings) that
  // die young; generational collection is built for exactly that.
  lua_gc(L, LUA_GCGEN, 0, 0);
  luaL_openlibs(L);
  openSystem();
  openGraphics(L);
  openSound(L);
  // The Lua half of the runtime, then the game, then any per-game glue.
  if (!runFile("pdrt/runtime")) return false;
  if (!runFile("main")) return false;
  if (pdAssetFind("pdrt/profile.lua") && !runFile("pdrt/profile")) return false;
  return true;
}

void end() {
  if (L) {
    lua_getglobal(L, "playdate");
    lua_getfield(L, -1, "gameWillTerminate");
    lua_remove(L, -2);
    if (lua_isfunction(L, -1)) pcall(0, 0);
    else lua_pop(L, 1);
    lua_close(L);
    L = nullptr;
  }
  soundStopAll();
  if (pdg::gHostRef) {
    pdg::bitmapFree(gScreen);
    pdg::bitmapFree(gLastFrame);
    if (gOut) { pdg::release(gOut); gOut = nullptr; }
  }
}

// ---------------------------------------------------------------- frames
static void drawError() {
  pdg::Ctx saved = pdg::ctx;
  pdg::ctx = pdg::Ctx();
  pdg::ctx.target = &gScreen;
  pdg::resetClip();
  pdg::clear(pdg::WHITE);
  LFont* f = L ? currentFont(L) : nullptr;
  if (f) {
    pdg::setSolid(pdg::BLACK);
    pdg::drawTextInRect(f->f, gError, 8, 8, pdg::SCREEN_W - 16, pdg::SCREEN_H - 16, pdg::ALIGN_LEFT, 0, nullptr, nullptr);
  }
  pdg::ctx = saved;
}

static void present() {
  const int stride = pdg::SCREEN_W / 8;
  const uint8_t inv = gDispInverted ? 0xFF : 0x00;
  if (!gOut) return;
  if (gDispOffX == 0 && gDispOffY == 0 && gDispScale == 1) {
    for (int i = 0; i < pdg::SCREEN_H * stride; i++) gOut[i] = gScreen.px[i] ^ inv;
  } else {
    memset(gOut, 0xFF ^ inv, OUT_BYTES);
    for (int y = 0; y < pdg::SCREEN_H; y++) {
      int sy = (y - gDispOffY) / gDispScale;
      if (sy < 0 || sy >= pdg::SCREEN_H) continue;
      for (int x = 0; x < pdg::SCREEN_W; x++) {
        int sx = (x - gDispOffX) / gDispScale;
        if (sx < 0 || sx >= pdg::SCREEN_W) continue;
        uint8_t bit = (uint8_t)(1u << (x & 7));
        if (pdg::getPx(gScreen, sx, sy) != (bool)inv) gOut[y * stride + (x >> 3)] |= bit;
        else gOut[y * stride + (x >> 3)] &= (uint8_t)~bit;
      }
    }
  }
  memcpy(gLastFrame.px, gScreen.px, (size_t)gScreen.stride * gScreen.h);
}

void frame(uint8_t buttons, float crankDeg, int8_t steps) {
  if (!L) return;
  uint32_t t = ms();
  if (t - gFpsWindowStart >= 1000) { gFps = gFpsCount; gFpsCount = 0; gFpsWindowStart = t; }
  gFpsCount++;
  if (!gFailed) {
    graphicsFrameStart();
    lua_getglobal(L, "__pdrt");
    lua_getfield(L, -1, "frame");
    lua_remove(L, -2);
    lua_pushinteger(L, buttons);
    lua_pushnumber(L, crankDeg);
    lua_pushinteger(L, steps);
    if (!pcall(3, 0)) graphicsReset();
  }
  if (gFailed) drawError();
  present();
}

const uint8_t* screen() { return gOut; }   // null while no game is running
float refreshRate() { return gRefresh; }
const char* error() { return gFailed ? gError : nullptr; }
const char* gameName() { return gName; }

static bool luaBool(const char* field) {
  if (!L) return false;
  lua_getglobal(L, "__pdrt");
  lua_getfield(L, -1, field);
  bool v = lua_toboolean(L, -1);
  lua_pop(L, 2);
  return v;
}

void openMenu() {
  if (!L || gFailed) return;
  lua_getglobal(L, "__pdrt");
  lua_getfield(L, -1, "openMenu");
  lua_remove(L, -2);
  pcall(0, 0);
}
bool menuOpen() { return luaBool("menuIsOpen"); }
bool quitRequested() { return luaBool("quit"); }

void sound(Tone* out) { soundSample(ms(), out); }

}  // namespace pdrt
