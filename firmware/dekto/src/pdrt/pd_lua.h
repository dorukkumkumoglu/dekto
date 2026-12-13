// pd_lua.h — shared between the binding files. Not part of the host API.
#pragma once
extern "C" {
#include "../lua/lua.h"
#include "../lua/lauxlib.h"
#include "../lua/lualib.h"
}
#include "pd_gfx.h"
#include "pd_font.h"

namespace pdrt {

struct LImage { pdg::Bitmap bm; };
struct LFont  { pdg::Font f; };

constexpr const char* IMAGE_MT = "playdate.graphics.image";
constexpr const char* FONT_MT  = "playdate.graphics.font";

extern pdg::Bitmap gScreen;      // the frame being drawn
extern pdg::Bitmap gLastFrame;   // the frame last shown, for getDisplayImage

void openGraphics(lua_State* L);         // playdate.graphics, image, font
void graphicsFrameStart();               // clip resets every frame, as on the device
void graphicsReset();                    // drop the context stack (on error)

LImage* pushImage(lua_State* L);         // new, empty userdata with the image metatable
LImage* checkImage(lua_State* L, int i);
LFont*  checkFont(lua_State* L, int i);
LFont*  currentFont(lua_State* L);       // never null once a font has loaded

// Loads a packed path ("images/logo") as an image; false if absent.
bool loadImage(lua_State* L, const char* path, pdg::Bitmap& out);

}  // namespace pdrt
