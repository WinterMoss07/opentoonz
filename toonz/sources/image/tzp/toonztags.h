#pragma once

#ifndef TOONZTAGS_H
#define TOONZTAGS_H
/*
              TOONZ 4
*/

#define TIFFTAG_TOONZPALETTE 34750
#define TIFFTAG_TOONZCOLORNAMES 34751
#define TIFFTAG_TOONZWINDOW 34752
#define TIFFTAG_TOONZHISTORY 34753

/*
#define FIELD_TOONZPALETTE		60
#define FIELD_TOONZCOLORNAMES		61
#define FIELD_TOONZWINDOW		62
#define FIELD_TOONZHISTORY		63
*/

#define FIELD_TOONZPALETTE FIELD_CUSTOM
#define FIELD_TOONZCOLORNAMES FIELD_CUSTOM
#define FIELD_TOONZWINDOW FIELD_CUSTOM
#define FIELD_TOONZHISTORY FIELD_CUSTOM

#define TOONZPALETTE_COUNT 16 /* Numero dei campi (stiamo larghi) */
#define TOONZWINDOW_COUNT 16  /* Numero dei campi (stiamo larghi) */

#include "tiffio.h"
#include <cstring>
#include <string>

// Readers of the Toonz 4 tags. The counts come from the file, so short
// arrays are rejected; libtiff reports the counts of these tags as uint32.

// x0, y0, lx, ly of the image window, or null
inline unsigned short *toonzTiffWindow(TIFF *tiff) {
  uint32 count = 0;
  unsigned short *window = 0;
  if (!TIFFGetField(tiff, TIFFTAG_TOONZWINDOW, &count, &window)) return 0;
  return window && count >= 4 ? window : 0;
}

// The palette header (12 values used), or null
inline unsigned short *toonzTiffPalette(TIFF *tiff) {
  uint32 count = 0;
  unsigned short *palette = 0;
  if (!TIFFGetField(tiff, TIFFTAG_TOONZPALETTE, &count, &palette)) return 0;
  return palette && count >= 12 ? palette : 0;
}

// A string tag, which may not be null-terminated
inline std::string toonzTiffString(TIFF *tiff, uint32 tag) {
  uint32 count = 0;
  char *data   = 0;
  if (!TIFFGetField(tiff, tag, &count, &data) || !data) return std::string();
  return std::string(data, strnlen(data, count));
}

#endif
