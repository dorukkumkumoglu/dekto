// pd_assets.h — the packed game: Lua, fonts, sound files and 1-bit images,
// generated into game_data.cpp by tools/pdpack.py. Read-only and in flash.
#pragma once
#include <stdint.h>

struct PdAsset {
  const char*    path;   // "main.lua", "images/logo.pdi", "fonts/x.fnt"
  const uint8_t* data;   // NUL-terminated past `len`, so text is a C string
  uint32_t       len;
};

extern const PdAsset  kPdAssets[];
extern const uint16_t kPdAssetCount;

const PdAsset* pdAssetFind(const char* path);
// First asset whose path starts with `prefix`, for "<name>-table-*" lookups.
const PdAsset* pdAssetFindPrefix(const char* prefix);
