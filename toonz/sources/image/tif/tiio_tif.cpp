#if defined(_MSC_VER) && (_MSC_VER >= 1400)
#define _CRT_SECURE_NO_DEPRECATE 1
#endif
#define IS_TIFF_MAIN

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <memory>

#include "tiio.h"
#include "tpixel.h"
#include "tsystem.h"
#include "tconvert.h"
#include "tpixelutils.h"
#include "traster.h"

extern "C" {
#include "tiffio.h"
}

#include "tiio_tif.h"

#ifdef _MSC_VER
#pragma warning(disable : 4996)
#endif

#ifdef _WIN32
#include "windows.h"
#endif

namespace {

//! Opens a TIFF on the file of a stdio stream, which stays open. On Windows,
//! libtiff reads and writes through a Win32 HANDLE, not a C runtime file
//! descriptor: it gets a duplicate of the file's handle, closed by TIFFClose.
TIFF *openTiff(FILE *file, const char *mode) {
  int fd = fileno(file);
#ifdef _WIN32
  HANDLE handle = (HANDLE)_get_osfhandle(fd), dupHandle = 0;
  if (handle == INVALID_HANDLE_VALUE ||
      !DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(),
                       &dupHandle, 0, FALSE, DUPLICATE_SAME_ACCESS))
    return nullptr;
  TIFF *tiff = TIFFFdOpen((int)(intptr_t)dupHandle, "", mode);
  if (!tiff) CloseHandle(dupHandle);
  return tiff;
#else
  int dupFd = dup(fd);
  if (dupFd < 0) return nullptr;
  TIFF *tiff = TIFFFdOpen(dupFd, "", mode);
  if (!tiff) close(dupFd);
  return tiff;
#endif
}

}  // namespace

//**************************************************************************
//    16-bit decoding
//**************************************************************************

// tif16 begin
namespace {

//! Layout of a 16-bit grey or RGB tif. These files are decoded here: libtiff's
//! RGBA interface only produces 8-bit pixels.
struct Tif16Layout {
  enum Kind { UInt16, Half, Float };
  Kind kind = UInt16;
  int lx = 0, ly = 0, spp = 0, rowsPerBlock = 0, blockWidth = 0;
  bool grey = false, minIsWhite = false, alpha = false, unassociated = false;
  bool separate = false, tiled = false;
  bool linear = true;  // linear light samples (vs. display encoded)
  int bytesPerSample() const { return kind == Float ? 4 : 2; }
};

//! Half float (IEEE 754 binary16) to float
float halfToFloat(uint16_t h) {
  uint32_t sign = (uint32_t)(h & 0x8000) << 16;
  uint32_t exp  = (h >> 10) & 0x1f;
  uint32_t mant = h & 0x3ff;
  uint32_t bits;
  if (exp == 0) {
    if (mant == 0)
      bits = sign;
    else {  // subnormal: normalize
      exp = 127 - 15 + 1;
      while (!(mant & 0x400)) {
        mant <<= 1;
        --exp;
      }
      bits = sign | (exp << 23) | ((mant & 0x3ff) << 13);
    }
  } else if (exp == 31)
    bits = sign | 0x7f800000 | (mant << 13);
  else
    bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
  float f;
  memcpy(&f, &bits, 4);
  return f;
}

//! Whether the embedded ICC profile has a linear tone curve. Krita writes
//! its float images, and integer ones in a linear color space, with a linear
//! (g10) profile. Without a profile, returns noProfile.
bool iccIsLinear(TIFF *tif, bool noProfile) {
  uint32_t size = 0;
  void *data    = 0;
  if (!TIFFGetField(tif, TIFFTAG_ICCPROFILE, &size, &data) || !data ||
      size < 132)
    return noProfile;
  const unsigned char *p = (const unsigned char *)data;
  auto be32 = [p](uint32_t o) {
    return (uint32_t)p[o] << 24 | (uint32_t)p[o + 1] << 16 |
           (uint32_t)p[o + 2] << 8 | p[o + 3];
  };
  uint32_t count = be32(128);
  for (uint32_t i = 0; i < count && 132 + 12 * (i + 1) <= size; ++i) {
    uint32_t o = 132 + 12 * i;
    if (memcmp(p + o, "rTRC", 4) && memcmp(p + o, "kTRC", 4)) continue;
    uint32_t off = be32(o + 4), len = be32(o + 8);
    if (off + 12 > size || len < 12 || off + len > size) return true;
    if (!memcmp(p + off, "curv", 4)) {
      uint32_t n = be32(off + 8);
      if (n == 0) return true;  // identity
      if (n == 1 && off + 14 <= size) {
        double g = (p[off + 12] << 8 | p[off + 13]) / 256.0;
        return std::abs(g - 1.0) < 0.05;
      }
      return false;  // sampled curve: sRGB-like
    }
    if (!memcmp(p + off, "para", 4) && off + 16 <= size) {
      double g = (double)(int32_t)be32(off + 12) / 65536.0;
      uint16_t fn = (uint16_t)(p[off + 8] << 8 | p[off + 9]);
      return fn == 0 && std::abs(g - 1.0) < 0.05;
    }
    return true;
  }
  return true;
}

bool getTif16Layout(TIFF *tif, Tif16Layout &l) {
  uint32_t w = 0, h = 0;
  uint16_t bps = 0, spp = 0, photometric = 0, planar = 0, format = 0;
  if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &w) ||
      !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &h) ||
      !TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric))
    return false;
  TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bps);
  TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &spp);
  TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planar);
  TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &format);
  if (bps == 16 && format == SAMPLEFORMAT_UINT)
    l.kind = Tif16Layout::UInt16;
  else if (bps == 16 && format == SAMPLEFORMAT_IEEEFP)
    l.kind = Tif16Layout::Half;
  else if (bps == 32 && format == SAMPLEFORMAT_IEEEFP)
    l.kind = Tif16Layout::Float;
  else
    return false;
  if (w == 0 || h == 0 || w > 0x7fffffff / 16 || h > 0x7fffffff) return false;

  if (photometric == PHOTOMETRIC_RGB)
    l.grey = false;
  else if (photometric == PHOTOMETRIC_MINISBLACK ||
           photometric == PHOTOMETRIC_MINISWHITE)
    l.grey = true;
  else
    return false;
  int colorSamples = l.grey ? 1 : 3;
  if (spp < colorSamples) return false;

  // Same alpha rules as libtiff's RGBA interface
  uint16_t extraCount = 0, *extraTypes = 0;
  if (TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extraCount, &extraTypes) &&
      extraCount > 0) {
    l.alpha        = extraTypes[0] != EXTRASAMPLE_UNSPECIFIED;
    l.unassociated = extraTypes[0] == EXTRASAMPLE_UNASSALPHA;
  } else
    l.alpha = !l.grey && spp == 4;
  if (l.alpha && spp <= colorSamples) return false;

  l.lx         = w;
  l.ly         = h;
  l.spp        = spp;
  l.minIsWhite = photometric == PHOTOMETRIC_MINISWHITE;
  l.separate   = planar == PLANARCONFIG_SEPARATE;
  l.tiled      = TIFFIsTiled(tif);
  if (l.tiled) {
    uint32_t tw = 0, th = 0;
    if (!TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tw) ||
        !TIFFGetField(tif, TIFFTAG_TILELENGTH, &th) || tw == 0 || th == 0)
      return false;
    l.blockWidth   = std::min<uint32_t>(tw, 0x7fffffff);
    l.rowsPerBlock = std::min(th, h);
  } else {
    uint32_t rps = 0;
    TIFFGetFieldDefaulted(tif, TIFFTAG_ROWSPERSTRIP, &rps);
    l.blockWidth   = w;
    l.rowsPerBlock = (rps == 0) ? h : std::min(rps, h);
  }
  // Float files without a profile are linear, as EXR files are; integer
  // ones are display encoded
  l.linear = iccIsLinear(tif, l.kind != Tif16Layout::UInt16);
  return (long long)l.lx * l.rowsPerBlock <= 0x7fffffff / 16;
}

//! Decodes the rows of a strip, or of a row of tiles, into RGBM 16-bit
//! premultiplied pixels (r, g, b, m order), in the file's row order. Rows the
//! file doesn't provide are left white.
bool readTif16Block(TIFF *tif, const Tif16Layout &l, int block,
                    std::vector<uint16_t> &out) {
  int y0 = block * l.rowsPerBlock;
  if (block < 0 || y0 >= l.ly) return false;
  int rows = std::min(l.rowsPerBlock, l.ly - y0);
  out.assign((size_t)l.lx * rows * 4, 0xffff);

  int used     = (l.grey ? 1 : 3) + (l.alpha ? 1 : 0);
  int planes   = l.separate ? used : 1;
  int chunkSpp = l.separate ? 1 : l.spp;
  tmsize_t chunkSize = l.tiled ? TIFFTileSize(tif) : TIFFStripSize(tif);
  if (chunkSize <= 0) return false;
  std::vector<uint16_t> chunk((chunkSize + 1) / 2);
  size_t rowSamples = (size_t)l.blockWidth * chunkSpp;

  auto put = [&l](int sample, uint16_t v, uint16_t *d) {
    if (l.grey) {
      if (sample == 0)
        d[0] = d[1] = d[2] = l.minIsWhite ? 0xffff - v : v;
      else
        d[3] = v;
    } else
      d[sample] = v;
  };

  bool ok = true;
  for (int plane = 0; plane < planes; ++plane)
    for (int x0 = 0; x0 < l.lx; x0 += l.blockWidth) {
      tmsize_t n =
          l.tiled ? TIFFReadEncodedTile(
                        tif, TIFFComputeTile(tif, x0, y0, 0, plane),
                        chunk.data(), chunkSize)
                  : TIFFReadEncodedStrip(tif, TIFFComputeStrip(tif, y0, plane),
                                         chunk.data(), chunkSize);
      if (n < 0) {
        ok = false;
        continue;
      }
      int cols     = std::min(l.blockWidth, l.lx - x0);
      int rowsRead = (int)std::min<size_t>(rows, n / 2 / rowSamples);
      for (int y = 0; y < rowsRead; ++y) {
        const uint16_t *s = chunk.data() + y * rowSamples;
        uint16_t *d       = out.data() + ((size_t)y * l.lx + x0) * 4;
        for (int x = 0; x < cols; ++x, d += 4) {
          if (l.separate)
            put(plane, s[x], d);
          else
            for (int k = 0; k < used; ++k) put(k, s[x * l.spp + k], d);
        }
      }
    }

  if (l.alpha && l.unassociated)
    for (size_t i = 0; i < out.size(); i += 4) {
      uint32_t m = out[i + 3];
      for (int c = 0; c < 3; ++c)
        out[i + c] = (uint16_t)((out[i + c] * m + 32767) / 65535);
    }
  return ok;
}

//! Same as readTif16Block for half and float samples: RGBM floats,
//! premultiplied, alpha clamped to [0, 1], color as stored.
bool readTifFloatBlock(TIFF *tif, const Tif16Layout &l, int block,
                       std::vector<float> &out) {
  int y0 = block * l.rowsPerBlock;
  if (block < 0 || y0 >= l.ly) return false;
  int rows = std::min(l.rowsPerBlock, l.ly - y0);
  out.assign((size_t)l.lx * rows * 4, 1.0f);

  int used      = (l.grey ? 1 : 3) + (l.alpha ? 1 : 0);
  int planes    = l.separate ? used : 1;
  int chunkSpp  = l.separate ? 1 : l.spp;
  int bytes     = l.bytesPerSample();
  tmsize_t chunkSize = l.tiled ? TIFFTileSize(tif) : TIFFStripSize(tif);
  if (chunkSize <= 0) return false;
  std::vector<unsigned char> chunk(chunkSize);
  size_t rowBytes = (size_t)l.blockWidth * chunkSpp * bytes;

  auto sample = [&l](const unsigned char *src, size_t i) {
    if (l.kind == Tif16Layout::Float) {
      float f;
      memcpy(&f, src + 4 * i, 4);
      return f;
    }
    uint16_t h;
    memcpy(&h, src + 2 * i, 2);
    return halfToFloat(h);
  };
  auto put = [&l](int k, float v, float *d) {
    if (!(v == v)) v = 0.0f;  // NaN
    if (l.grey) {
      if (k == 0)
        d[0] = d[1] = d[2] = l.minIsWhite ? 1.0f - v : v;
      else
        d[3] = v;
    } else
      d[k] = v;
  };

  bool ok = true;
  for (int plane = 0; plane < planes; ++plane)
    for (int x0 = 0; x0 < l.lx; x0 += l.blockWidth) {
      tmsize_t n =
          l.tiled ? TIFFReadEncodedTile(
                        tif, TIFFComputeTile(tif, x0, y0, 0, plane),
                        chunk.data(), chunkSize)
                  : TIFFReadEncodedStrip(tif, TIFFComputeStrip(tif, y0, plane),
                                         chunk.data(), chunkSize);
      if (n < 0) {
        ok = false;
        continue;
      }
      int cols     = std::min(l.blockWidth, l.lx - x0);
      int rowsRead = (int)std::min<size_t>(rows, (size_t)n / rowBytes);
      for (int y = 0; y < rowsRead; ++y) {
        const unsigned char *src = chunk.data() + y * rowBytes;
        float *d = out.data() + ((size_t)y * l.lx + x0) * 4;
        for (int x = 0; x < cols; ++x, d += 4) {
          if (l.separate)
            put(plane, sample(src, x), d);
          else
            for (int k = 0; k < used; ++k)
              put(k, sample(src, (size_t)x * l.spp + k), d);
        }
      }
    }

  for (size_t i = 0; i < out.size(); i += 4) {
    float &m = out[i + 3];
    m        = std::min(std::max(m, 0.0f), 1.0f);
    if (l.alpha && l.unassociated)
      for (int c = 0; c < 3; ++c) out[i + c] *= m;
  }
  return ok;
}

}  // namespace
// tif16 end

//**************************************************************************
//    TifReader  implementation
//**************************************************************************

class TifReader final : public Tiio::Reader {
  TIFF *m_tiff;
  int m_row;
  bool m_tiled, m_stripped;
  int m_rowsPerStrip;
  int m_stripIndex;
  int m_rowLength;
  UCHAR *m_stripBuffer;
  double m_xdpi, m_ydpi;
  Tiio::RowOrder m_rowOrder;
  bool is16bitEnabled;
  TRasterGR8P m_tmpRas;
  bool m_native16, m_mirror16;
  Tif16Layout m_layout16;
  std::vector<uint16_t> m_block16;
  std::vector<float> m_blockF;  // half and float files
  std::vector<uint16_t> m_encodeLut;
  float m_colorSpaceGamma;

  bool isFloat() const {
    return m_native16 && m_layout16.kind != Tif16Layout::UInt16;
  }
  const float *floatRow();
  float encode(float c, float m) const;
  void encodeBlock16();

public:
  TifReader();
  ~TifReader();

  void open(FILE *file) override;

  Tiio::RowOrder getRowOrder() const override { return m_rowOrder; }

  bool read16BitIsEnabled() const override { return false; }

  void enable16BitRead(bool enabled) override { is16bitEnabled = enabled; }

  int skipLines(int lineCount) override;
  void readLine(char *buffer, int x0, int x1, int shrink) override;
  void readLine(short *buffer, int x0, int x1, int shrink) override;
  void readLine(float *buffer, int x0, int x1, int shrink) override;

  void setColorSpaceGamma(const double gamma) override {
    if (gamma > 0 && (float)gamma != m_colorSpaceGamma) {
      m_colorSpaceGamma = (float)gamma;
      m_encodeLut.clear();
    }
  }
};

//------------------------------------------------------------

TifReader::TifReader()
    : m_tiff(0)
    , m_row(0)
    , m_rowsPerStrip(0)
    , m_stripIndex(-1)
    //, m_stripBuffer(0)
    , m_rowLength(0)
    , m_xdpi(0)
    , m_ydpi(0)
    , m_rowOrder(Tiio::TOP2BOTTOM)
    , is16bitEnabled(true)
    , m_tmpRas(0)
    , m_native16(false)
    , m_mirror16(false)
    , m_colorSpaceGamma(2.2f) {
  TIFFSetWarningHandler(0);
}

//------------------------------------------------------------

TifReader::~TifReader() {
  if (m_tiff) TIFFClose(m_tiff);

  if (m_tmpRas) m_tmpRas->unlock();

  delete m_info.m_properties;
}

//------------------------------------------------------------

void TifReader::open(FILE *file) {
  m_tiff = openTiff(file, "rb");
  if (!m_tiff) {
    std::string str("Tiff file closed");
    throw(str);
  }

  uint32_t w = 0, h = 0, rps = 0;
  uint16_t bps = 0, spp = 0;
  uint32_t tileWidth = 0, tileLength = 0;

  // TIFFSetDirectory(m_tiff,1);
  // TIFFGetField(m_tiff, TIFFTAG_PAGENUMBER, &pn);
  // int pn = TIFFNumberOfDirectories(m_tiff);
  // TIFFSetDirectory(m_tiff,1);
  TIFFGetField(m_tiff, TIFFTAG_IMAGEWIDTH, &w);
  TIFFGetField(m_tiff, TIFFTAG_IMAGELENGTH, &h);
  TIFFGetField(m_tiff, TIFFTAG_BITSPERSAMPLE, &bps);
  TIFFGetField(m_tiff, TIFFTAG_SAMPLESPERPIXEL, &spp);
  TIFFGetField(m_tiff, TIFFTAG_ROWSPERSTRIP, &rps);
  // int stripCount = TIFFNumberOfStrips(m_tiff);
  // int tileCount = TIFFNumberOfTiles(m_tiff);
  TIFFGetField(m_tiff, TIFFTAG_TILEWIDTH, &tileWidth);
  TIFFGetField(m_tiff, TIFFTAG_TILELENGTH, &tileLength);
  Tiio::TifWriterProperties *prop = new Tiio::TifWriterProperties();
  m_info.m_properties             = prop;
  uint16_t orient                   = Tiio::TOP2BOTTOM;
  if (TIFFGetField(m_tiff, TIFFTAG_ORIENTATION, &orient)) {
    switch (orient) {
    case ORIENTATION_TOPLEFT: /* row 0 top, col 0 lhs */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_TOPLEFT);
      m_rowOrder = Tiio::TOP2BOTTOM;
      break;
    case ORIENTATION_TOPRIGHT: /* row 0 top, col 0 rhs */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_TOPRIGHT);
      m_rowOrder = Tiio::TOP2BOTTOM;
      break;
    case ORIENTATION_LEFTTOP: /* row 0 lhs, col 0 top */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_LEFTTOP);
      m_rowOrder = Tiio::TOP2BOTTOM;
      break;
    case ORIENTATION_RIGHTTOP: /* row 0 rhs, col 0 top */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_RIGHTTOP);
      m_rowOrder = Tiio::TOP2BOTTOM;
      break;

    case ORIENTATION_BOTRIGHT: /* row 0 bottom, col 0 rhs */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_BOTRIGHT);
      m_rowOrder = Tiio::BOTTOM2TOP;
      break;
    case ORIENTATION_BOTLEFT: /* row 0 bottom, col 0 lhs */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_BOTLEFT);
      m_rowOrder = Tiio::BOTTOM2TOP;
      break;
    case ORIENTATION_RIGHTBOT: /* row 0 rhs, col 0 bottom */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_RIGHTBOT);
      m_rowOrder = Tiio::BOTTOM2TOP;
      break;
    case ORIENTATION_LEFTBOT: /* row 0 lhs, col 0 bottom */
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_LEFTBOT);
      m_rowOrder = Tiio::BOTTOM2TOP;
      break;
    default:
      prop->m_orientation.setValue(TNZ_INFO_ORIENT_NONE);
      m_rowOrder = Tiio::TOP2BOTTOM;
      break;
    }
  }

  USHORT compression;
  TIFFGetField(m_tiff, TIFFTAG_COMPRESSION, &compression);
  switch (compression) {
  case COMPRESSION_LZW:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_LZW);
    break;
  case COMPRESSION_PACKBITS:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_PACKBITS);
    break;
  case COMPRESSION_THUNDERSCAN:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_THUNDERSCAN);
    break;
  case COMPRESSION_CCITTFAX3:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_CCITTFAX3);
    break;
  case COMPRESSION_CCITTFAX4:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_CCITTFAX4);
    break;
  case COMPRESSION_CCITTRLE:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_CCITTRLE);
    break;
  case COMPRESSION_JPEG:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_JPEG);
    break;
  case COMPRESSION_OJPEG:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_OJPEG);
    break;
  case COMPRESSION_NONE:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_NONE);
    break;
  case COMPRESSION_SGILOG:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_SGILOG);
    break;
  case COMPRESSION_SGILOG24:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_SGILOG24);
    break;
  case COMPRESSION_ADOBE_DEFLATE:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_ADOBE_DEFLATE);
    break;
  case COMPRESSION_DEFLATE:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_DEFLATE);
    break;
  case COMPRESSION_ZSTD:
    prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_ZSTD);
    break;
  /*default :
prop->m_compressionType.setValue(TNZ_INFO_COMPRESS_UNKNOWN);
break;*/
  default:
    assert(0);
  }

  float xdpi = 0, ydpi = 0;
  TIFFGetField(m_tiff, TIFFTAG_XRESOLUTION, &xdpi);
  TIFFGetField(m_tiff, TIFFTAG_YRESOLUTION, &ydpi);

  bool swapxy = false;  // orient == ORIENTATION_RIGHTTOP;

  if (swapxy) {
    std::swap(w, h);
    std::swap(xdpi, ydpi);
  }

  m_xdpi        = xdpi;
  m_ydpi        = ydpi;
  m_info.m_lx   = w;
  m_info.m_ly   = h;
  m_info.m_dpix = xdpi;
  m_info.m_dpiy = ydpi;

  m_info.m_samplePerPixel = spp;

  if (bps == 64 && spp == 3) bps = 16;  // immagine con bpp = 192

  uint16_t photometric;  // codice di controllo
  TIFFGetField(m_tiff, TIFFTAG_PHOTOMETRIC, &photometric);
  if (photometric == 3 &&
      (bps == 2 || bps == 4))  // immagini con PHOTOMATRIC_PALETTE
    bps = 8;

  if (photometric == 1 && (bps == 12 || bps == 24)) bps = 16;

  if (bps == 6) bps = 4;  // immagini con bps = 6

  if (bps == 10 || bps == 12 ||
      bps == 14)  // immagini con bps = 10 , 12 , 14 , 24 , 32
    bps = 8;
  if (bps == 24 || bps == 32) bps = 16;

  m_info.m_bitsPerSample = bps;

  if (bps == 8) switch (spp) {
    case 1: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L" 8(GREYTONES)");
      break;
    case 3: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"24(RGB)");
      break;
    case 4: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    }
  else if (bps == 16)
    switch (spp) {
    case 1: /* row 0 top, col 0 lhs */
      // prop->m_bitsPerPixel.setValue(L"16(GREYTONES)");
      break;
    case 3: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"48(RGB)");
      break;
    case 4: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"64(RGBM)");
      break;
    }

  else if (bps == 2)
    switch (spp) {
    case 1: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    case 3: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    case 4: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    }

  else if (bps == 1)
    switch (spp) {
    case 1: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L" 1(BW)");
      break;
    case 3: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    case 4: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    }

  else if (bps == 4)
    switch (spp) {
    case 1: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L" 8(GREYTONES)");
      break;
    case 3: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    case 4: /* row 0 top, col 0 lhs */
      prop->m_bitsPerPixel.setValue(L"32(RGBM)");
      break;
    }

  else if (bps == 64 && spp == 3)
    prop->m_bitsPerPixel.setValue(L"64(RGBM)");

  else
    assert(false);

  // 16-bit grey and RGB files are decoded by readTif16Block; any other file
  // labelled 16-bit above is read through libtiff's 8-bit RGBA interface.
  m_native16 = getTif16Layout(m_tiff, m_layout16);
  if (m_native16) {
    // Half and float files report 32 bits so that they load as float
    // rasters where the level allows it, like EXR files.
    m_info.m_bitsPerSample = isFloat() ? 32 : 16;
    if (isFloat())
      prop->m_bitsPerPixel.setValue(m_info.m_samplePerPixel >= 4
                                        ? L"64(RGBM)"
                                        : L"48(RGB)");
    m_rowsPerStrip         = m_layout16.rowsPerBlock;
    m_rowLength            = m_info.m_lx;
    // libtiff's RGBA interface mirrored these orientations: keep doing so
    m_mirror16 = orient == ORIENTATION_TOPRIGHT ||
                 orient == ORIENTATION_RIGHTTOP ||
                 orient == ORIENTATION_BOTRIGHT ||
                 orient == ORIENTATION_RIGHTBOT;
  } else if (m_info.m_bitsPerSample == 16) {
    m_info.m_bitsPerSample = 8;
    bps                    = 8;
  }

  if (m_native16) {
    // decoded block by block into m_block16, no strip buffer
  } else if (TIFFIsTiled(m_tiff)) {
    m_rowsPerStrip = tileLength;
    m_rowLength    = m_info.m_lx;
    int pixelSize = bps == 16 ? 8 : 4;
    int stripSize = m_rowsPerStrip * m_rowLength * pixelSize;

    m_tmpRas = TRasterGR8P(stripSize, 1);
    m_tmpRas->lock();

    m_stripBuffer = m_tmpRas->getRawData();
  } else {
    m_rowsPerStrip = rps;
    // if(m_rowsPerStrip<=0) m_rowsPerStrip = 1;			//potrei
    // mettere
    // qualsiasi
    // valore
    // purchè sia lo stesso in tif_getimage.c linea 2512
    // if(m_rowsPerStrip==-1) assert(0);

    if (m_rowsPerStrip <= 0) m_rowsPerStrip = m_info.m_ly;

    int stripSize = m_rowsPerStrip * w * 4;  // + 4096;  TIFFStripSize(m_tiff);

    if (bps == 16) stripSize *= 2;

    m_tmpRas = TRasterGR8P(stripSize, 1);
    m_tmpRas->lock();

    m_stripBuffer = m_tmpRas->getRawData();

    m_rowLength = m_info.m_lx;  // w;
  }

  /*
int TIFFTileRowSize(m_tiff);

m_rowsPerStrip = 0;
if(TIFFGetField(m_tiff, TIFFTAG_ROWSPERSTRIP, &rps) )
{
int stripSize = TIFFStripSize(m_tiff);
if(stripSize>0)
 {
 }
}
*/
  m_info.m_x0 = m_info.m_y0 = 0;
  m_info.m_x1               = m_info.m_x0 + m_info.m_lx - 1;
  m_info.m_y1               = m_info.m_y0 + m_info.m_ly - 1;
}

//------------------------------------------------------------

int TifReader::skipLines(int lineCount) {
  m_row += lineCount;
  return lineCount;
}

//------------------------------------------------------------

#include "timage_io.h"

void TifReader::readLine(short *buffer, int x0, int x1, int shrink) {
  assert(shrink > 0);
  TPixel64 *pix = (TPixel64 *)buffer;
  int width =
      (x1 < x0) ? (m_info.m_lx - 1) / shrink + 1 : (x1 - x0) / shrink + 1;

  if (!m_native16) {  // 8-bit file read into a 64-bit raster
    std::vector<TPixel32> line(m_info.m_lx);
    readLine((char *)line.data(), x0, x1, shrink);
    for (int i = 0, x = x0; i < width && x < m_info.m_lx; ++i, x += shrink)
      pix[x] = PixelConverter<TPixel64>::from(line[x]);
    return;
  }

  if (m_row < m_info.m_y0 || m_row > m_info.m_y1) {
    memset(buffer, 0, (x1 - x0 + 1) * sizeof(TPixel64));
    m_row++;
    return;
  }

  if (isFloat()) {  // half or float file read into a 64-bit raster
    const float *v = floatRow();
    for (int i = 0, x = x0; i < width && x < m_info.m_lx; ++i, x += shrink) {
      const float *s = v + 4 * (m_mirror16 ? m_info.m_lx - 1 - x : x);
      auto us = [](float f) {
        return (USHORT)(std::min(std::max(f, 0.0f), 1.0f) * 65535.0f + 0.5f);
      };
      float m   = s[3];
      pix[x].r  = us(encode(s[0], m));
      pix[x].g  = us(encode(s[1], m));
      pix[x].b  = us(encode(s[2], m));
      pix[x].m  = us(m);
    }
    m_row++;
    return;
  }

  int block = m_row / m_rowsPerStrip;
  if (m_stripIndex != block) {
    m_stripIndex = block;
    if (!readTif16Block(m_tiff, m_layout16, block, m_block16))
      m_block16.assign((size_t)m_info.m_lx * m_rowsPerStrip * 4, 0);
    else if (m_layout16.linear)
      encodeBlock16();
  }

  const uint16_t *v =
      m_block16.data() + (size_t)(m_row % m_rowsPerStrip) * m_info.m_lx * 4;
  for (int i = 0, x = x0; i < width && x < m_info.m_lx; ++i, x += shrink) {
    const uint16_t *s = v + 4 * (m_mirror16 ? m_info.m_lx - 1 - x : x);
    pix[x].r        = s[0];
    pix[x].g        = s[1];
    pix[x].b        = s[2];
    pix[x].m        = s[3];
  }

  m_row++;
}

//------------------------------------------------------------

const float *TifReader::floatRow() {
  int block = m_row / m_rowsPerStrip;
  if (m_stripIndex != block) {
    m_stripIndex = block;
    if (!readTifFloatBlock(m_tiff, m_layout16, block, m_blockF))
      m_blockF.assign((size_t)m_info.m_lx * m_rowsPerStrip * 4, 0.0f);
  }
  return m_blockF.data() + (size_t)(m_row % m_rowsPerStrip) * m_info.m_lx * 4;
}

//------------------------------------------------------------
// Premultiplied color component as OpenToonz loads it: display encoded. Linear
// files are encoded with the color space gamma, as EXR files are.

void TifReader::encodeBlock16() {
  // Opaque pixels, the usual case, go through a table
  if (m_encodeLut.empty()) {
    m_encodeLut.resize(65536);
    for (int i = 0; i < 65536; ++i)
      m_encodeLut[i] = (uint16_t)(
          std::pow(i / 65535.0f, 1.0f / m_colorSpaceGamma) * 65535.0f + 0.5f);
  }
  for (size_t i = 0; i + 3 < m_block16.size(); i += 4) {
    uint16_t *p = &m_block16[i];
    if (p[3] == 65535) {
      for (int k = 0; k < 3; ++k) p[k] = m_encodeLut[p[k]];
      continue;
    }
    float m = p[3] / 65535.0f;
    for (int k = 0; k < 3; ++k)
      p[k] = (uint16_t)(std::min(std::max(encode(p[k] / 65535.0f, m), 0.0f),
                                 1.0f) *
                            65535.0f +
                        0.5f);
  }
}

//------------------------------------------------------------

float TifReader::encode(float c, float m) const {
  if (!m_layout16.linear) return c;
  if (m <= 0.0f) return 0.0f;
  float v = c / m;
  if (v > 0.0f) v = std::pow(v, 1.0f / m_colorSpaceGamma);
  return v * m;
}

//------------------------------------------------------------

void TifReader::readLine(float *buffer, int x0, int x1, int shrink) {
  assert(shrink > 0);
  TPixelF *pix = (TPixelF *)buffer;
  int width =
      (x1 < x0) ? (m_info.m_lx - 1) / shrink + 1 : (x1 - x0) / shrink + 1;

  if (!isFloat()) {  // integer file read into a float raster
    std::vector<TPixel64> line(m_info.m_lx);
    readLine((short *)line.data(), x0, x1, shrink);
    for (int i = 0, x = x0; i < width && x < m_info.m_lx; ++i, x += shrink)
      pix[x] = PixelConverter<TPixelF>::from(line[x]);
    return;
  }

  if (m_row < m_info.m_y0 || m_row > m_info.m_y1) {
    memset(buffer, 0, (x1 - x0 + 1) * sizeof(TPixelF));
    m_row++;
    return;
  }

  const float *v = floatRow();
  for (int i = 0, x = x0; i < width && x < m_info.m_lx; ++i, x += shrink) {
    const float *s = v + 4 * (m_mirror16 ? m_info.m_lx - 1 - x : x);
    float m        = s[3];
    pix[x].r       = encode(s[0], m);
    pix[x].g       = encode(s[1], m);
    pix[x].b       = encode(s[2], m);
    pix[x].m       = m;
  }
  m_row++;
}

//===============================================================

void TifReader::readLine(char *buffer, int x0, int x1, int shrink) {
  if (m_native16) {
    std::vector<TPixel64> line(m_info.m_lx);
    readLine((short *)line.data(), x0, x1, shrink);
    TPixel32 *pix = (TPixel32 *)buffer;
    for (int x = x0; x <= x1 && x < m_info.m_lx; ++x)
      pix[x] = PixelConverter<TPixel32>::from(line[x]);
    return;
  }

  assert(shrink > 0);

  const int pixelSize = 4;
  int stripRowSize    = m_rowLength * pixelSize;

  if (m_row < m_info.m_y0 || m_row > m_info.m_y1) {
    memset(buffer, 0, (x1 - x0 + 1) * pixelSize);
    m_row++;
    return;
  }

  int stripIndex = m_row / m_rowsPerStrip;
  if (m_stripIndex != stripIndex) {
    m_stripIndex = stripIndex;

    if (TIFFIsTiled(m_tiff)) {
      uint32_t tileWidth = 0, tileHeight = 0;
      TIFFGetField(m_tiff, TIFFTAG_TILEWIDTH, &tileWidth);
      TIFFGetField(m_tiff, TIFFTAG_TILELENGTH, &tileHeight);
      assert(tileWidth > 0 && tileHeight > 0);

      int tileSize = tileWidth * tileHeight;
      std::unique_ptr<uint32_t[]> tile(new uint32_t[tileSize]);

      int x = 0;
      int y = tileHeight * m_stripIndex;

      int lastTy = std::min((int)tileHeight, m_info.m_ly - y);

      while (x < m_info.m_lx) {
        int ret = TIFFReadRGBATile(m_tiff, x, y, tile.get());
        assert(ret);

        int tileRowSize =
            std::min((int)tileWidth, (int)(m_info.m_lx - x)) * pixelSize;

        for (int ty = 0; ty < lastTy; ++ty) {
          memcpy(m_stripBuffer + (ty * m_rowLength + x) * pixelSize,
                 (UCHAR *)tile.get() + ty * tileWidth * pixelSize, tileRowSize);
        }

        x += tileWidth;
      }
    } else {
      int y  = m_rowsPerStrip * m_stripIndex;
      int ok = TIFFReadRGBAStrip(m_tiff, y, (uint32_t *)m_stripBuffer);
      assert(ok);
    }
  }

  uint16_t orient = ORIENTATION_TOPLEFT;
  TIFFGetField(m_tiff, TIFFTAG_ORIENTATION, &orient);

  int r = m_rowsPerStrip - 1 - (m_row % m_rowsPerStrip);
  switch (orient)  // Pretty weak check for top/bottom orientation
  {
  case ORIENTATION_TOPLEFT:
  case ORIENTATION_TOPRIGHT:
  case ORIENTATION_LEFTTOP:
  case ORIENTATION_RIGHTTOP:
    // We have to invert the fixed BOTTOM-UP returned by TIFF functions - since
    // this function is
    // supposed to ignore orientation issues (which are managed outside).

    // The last tiles row will actually start at the END OF THE IMAGE (not
    // necessarily at
    // m_rowsPerStrip multiples). So, we must adjust for that.

    r = std::min(m_rowsPerStrip, m_info.m_ly - m_rowsPerStrip * m_stripIndex) -
        1 - (m_row % m_rowsPerStrip);
    break;

  case ORIENTATION_BOTRIGHT:
  case ORIENTATION_BOTLEFT:
  case ORIENTATION_RIGHTBOT:
  case ORIENTATION_LEFTBOT:
    r = m_row % m_rowsPerStrip;
    break;
  }

  TPixel32 *pix = (TPixel32 *)buffer;
  uint32_t *v     = (uint32_t *)(m_stripBuffer + r * stripRowSize);

  pix += x0;
  v += x0;

  int width =
      (x1 < x0) ? (m_info.m_lx - 1) / shrink + 1 : (x1 - x0) / shrink + 1;

  for (int i = 0; i < width; i++) {
    uint32_t c = *v;
    pix->r   = (UCHAR)TIFFGetR(c);
    pix->g   = (UCHAR)TIFFGetG(c);
    pix->b   = (UCHAR)TIFFGetB(c);
    pix->m   = (UCHAR)TIFFGetA(c);

    v += shrink;
    pix += shrink;
  }

  m_row++;
}

//============================================================

Tiio::TifWriterProperties::TifWriterProperties()
    : m_byteOrdering("Byte Ordering")
    , m_compressionType("Compression Type")
    , m_bitsPerPixel("Bits Per Pixel")
    , m_orientation("Orientation") {
  m_byteOrdering.addValue(L"IBM PC");
  m_byteOrdering.addValue(L"Mac");
#ifdef _WIN32
  m_byteOrdering.setValue(L"IBM PC");
#else
  m_byteOrdering.setValue(L"Mac");
#endif
  m_compressionType.addValue(TNZ_INFO_COMPRESS_ZSTD);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_LZW);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_NONE);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_PACKBITS);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_THUNDERSCAN);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_CCITTFAX3);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_CCITTFAX4);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_CCITTRLE);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_JPEG);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_OJPEG);

  m_compressionType.addValue(TNZ_INFO_COMPRESS_SGILOG);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_SGILOG24);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_ADOBE_DEFLATE);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_DEFLATE);
  m_compressionType.addValue(TNZ_INFO_COMPRESS_UNKNOWN);

  // Zstandard writes 10-20 times faster than LZW, reads faster and gives files
  // about half as big, but some applications cannot read it (Photoshop,
  // After Effects)
  m_compressionType.setValue(TNZ_INFO_COMPRESS_ZSTD);

  m_bitsPerPixel.addValue(L"24(RGB)");
  m_bitsPerPixel.addValue(L"48(RGB)");
  m_bitsPerPixel.addValue(
      L" 1(BW)");  // WATCH OUT! If you reorder this remember to look for
  m_bitsPerPixel.addValue(L" 8(GREYTONES)");  // TRasterImage::isScanBW() usage
                                              // that bpp choice index
  // m_bitsPerPixel.addValue(L"16(GREYTONES)");                  // is HARDCODED
  // nearby...                   -.-'
  m_bitsPerPixel.addValue(L"32(RGBM)");
  m_bitsPerPixel.addValue(L"64(RGBM)");

  m_bitsPerPixel.setValue(L"32(RGBM)");

  m_orientation.addValue(TNZ_INFO_ORIENT_TOPLEFT);
  m_orientation.addValue(TNZ_INFO_ORIENT_TOPRIGHT);
  m_orientation.addValue(TNZ_INFO_ORIENT_BOTRIGHT);
  m_orientation.addValue(TNZ_INFO_ORIENT_BOTLEFT);
  m_orientation.addValue(TNZ_INFO_ORIENT_LEFTTOP);
  m_orientation.addValue(TNZ_INFO_ORIENT_RIGHTTOP);
  m_orientation.addValue(TNZ_INFO_ORIENT_RIGHTBOT);
  m_orientation.addValue(TNZ_INFO_ORIENT_LEFTBOT);

  // m_orientation.setValue(TNZ_INFO_ORIENT_TOPLEFT);

  bind(m_byteOrdering);
  bind(m_compressionType);
  bind(m_bitsPerPixel);
  bind(m_orientation);
}

void Tiio::TifWriterProperties::updateTranslation() {
  m_byteOrdering.setQStringName(tr("Byte Ordering"));
  m_compressionType.setQStringName(tr("Compression Type"));
  m_compressionType.setItemUIName(TNZ_INFO_COMPRESS_ZSTD,
                                  tr("Zstandard (fast, small files)"));
  m_bitsPerPixel.setQStringName(tr("Bits Per Pixel"));
  m_bitsPerPixel.setItemUIName(L"24(RGB)", tr("24(RGB)"));
  m_bitsPerPixel.setItemUIName(L"48(RGB)", tr("48(RGB)"));
  m_bitsPerPixel.setItemUIName(L" 1(BW)", tr(" 1(BW)"));
  m_bitsPerPixel.setItemUIName(L" 8(GREYTONES)", tr(" 8(GREYTONES)"));
  m_bitsPerPixel.setItemUIName(L"32(RGBM)", tr("32(RGBA)"));
  m_bitsPerPixel.setItemUIName(L"64(RGBM)", tr("64(RGBA)"));
  m_orientation.setQStringName(tr("Orientation"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_TOPLEFT, tr("Top Left"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_TOPRIGHT, tr("Top Right"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_BOTRIGHT, tr("Bottom Right"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_BOTLEFT, tr("Bottom Left"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_LEFTTOP, tr("Left Top"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_RIGHTTOP, tr("Left Bottom"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_RIGHTBOT, tr("Right Top"));
  m_orientation.setItemUIName(TNZ_INFO_ORIENT_LEFTBOT, tr("Right Bottom"));
}

//============================================================

class TifWriter final : public Tiio::Writer {
  TIFF *m_tiff;
  int m_row;
  // Tiio::TifWriterProperties m_properties;
  unsigned char *m_lineBuffer;
  Tiio::RowOrder m_rowOrder;
  int m_bpp;
  int m_RightToLeft;
  void fillBits(UCHAR *bufout, UCHAR *bufin, int lx, int incr);

public:
  TifWriter();
  ~TifWriter();

  void open(FILE *file, const TImageInfo &info) override;
  void writeLine(char *buffer) override;
  void writeLine(short *buffer) override;

  void flush() override;

  Tiio::RowOrder getRowOrder() const override { return m_rowOrder; }

  // m_bpp is set to "Bits Per Pixel" property value in the function open()
  bool writeAlphaSupported() const override {
    return (m_bpp == 32 || m_bpp == 64);
  }
};

//------------------------------------------------------------

TifWriter::TifWriter()
    : m_tiff(0), m_row(-1), m_lineBuffer(0), m_RightToLeft(false) {
  TIFFSetWarningHandler(0);
}

//------------------------------------------------------------

TifWriter::~TifWriter() {
  if (m_tiff) TIFFClose(m_tiff);

  delete[] m_lineBuffer;
  delete m_properties;
}

//------------------------------------------------------------

void TifWriter::open(FILE *file, const TImageInfo &info) {
  m_info           = info;
  std::string mode = "w";

  if (!m_properties) m_properties = new Tiio::TifWriterProperties();

  std::wstring byteOrdering =
      ((TEnumProperty *)(m_properties->getProperty("Byte Ordering")))
          ->getValue();
  if (byteOrdering == L"IBM PC")
    mode += "l";
  else
    mode += "b";

  TEnumProperty *p =
      (TEnumProperty *)(m_properties->getProperty("Bits Per Pixel"));
  assert(p);
  std::string str = ::to_string(p->getValue());
  m_bpp           = atoi(str.c_str());
  assert(m_bpp == 1 || m_bpp == 8 || m_bpp == 16 || m_bpp == 24 ||
         m_bpp == 32 || m_bpp == 48 || m_bpp == 64);

  m_tiff = openTiff(file, mode.c_str());
  if (!m_tiff) return;

  std::wstring worientation =
      ((TEnumProperty *)(m_properties->getProperty("Orientation")))->getValue();

  int orientation;
  if (worientation == TNZ_INFO_ORIENT_TOPLEFT)
    orientation = ORIENTATION_TOPLEFT;
  else if (worientation == TNZ_INFO_ORIENT_TOPRIGHT)
    orientation = ORIENTATION_TOPRIGHT;
  else if (worientation == TNZ_INFO_ORIENT_BOTRIGHT)
    orientation = ORIENTATION_BOTRIGHT;
  else if (worientation == TNZ_INFO_ORIENT_BOTLEFT)
    orientation = ORIENTATION_BOTLEFT;
  else if (worientation == TNZ_INFO_ORIENT_LEFTTOP)
    orientation = ORIENTATION_LEFTTOP;
  else if (worientation == TNZ_INFO_ORIENT_RIGHTTOP)
    orientation = ORIENTATION_RIGHTTOP;
  else if (worientation == TNZ_INFO_ORIENT_RIGHTBOT)
    orientation = ORIENTATION_RIGHTBOT;
  else if (worientation == TNZ_INFO_ORIENT_LEFTBOT)
    orientation = ORIENTATION_LEFTBOT;
  else
    assert(0);

  switch (orientation) {
  case ORIENTATION_TOPLEFT: /* row 0 top, col 0 lhs */
    m_rowOrder = Tiio::TOP2BOTTOM;
    break;
  case ORIENTATION_TOPRIGHT: /* row 0 top, col 0 rhs */
    m_rowOrder = Tiio::TOP2BOTTOM;
    break;
  case ORIENTATION_LEFTTOP: /* row 0 lhs, col 0 top */
    m_rowOrder = Tiio::TOP2BOTTOM;
    break;
  case ORIENTATION_RIGHTTOP: /* row 0 rhs, col 0 top */
    m_rowOrder = Tiio::TOP2BOTTOM;
    break;

  case ORIENTATION_BOTRIGHT: /* row 0 bottom, col 0 rhs */
    m_rowOrder = Tiio::BOTTOM2TOP;
    break;
  case ORIENTATION_BOTLEFT: /* row 0 bottom, col 0 lhs */
    m_rowOrder = Tiio::BOTTOM2TOP;
    break;
  case ORIENTATION_RIGHTBOT: /* row 0 rhs, col 0 bottom */
    m_rowOrder = Tiio::BOTTOM2TOP;
    break;
  case ORIENTATION_LEFTBOT: /* row 0 lhs, col 0 bottom */
    m_rowOrder = Tiio::BOTTOM2TOP;
    break;
  default:
    m_rowOrder = Tiio::TOP2BOTTOM;
    break;
  }
  m_RightToLeft = false;
  if (orientation == ORIENTATION_TOPRIGHT ||
      orientation == ORIENTATION_BOTRIGHT ||
      orientation == ORIENTATION_RIGHTTOP ||
      orientation == ORIENTATION_RIGHTBOT)
    m_RightToLeft = true;

  int bitsPerSample =
      (m_bpp == 1) ? 1 : ((m_bpp == 8 || m_bpp == 24 || m_bpp == 32) ? 8 : 16);

  TIFFSetField(m_tiff, TIFFTAG_IMAGEWIDTH, m_info.m_lx);
  TIFFSetField(m_tiff, TIFFTAG_IMAGELENGTH, m_info.m_ly);
  TIFFSetField(m_tiff, TIFFTAG_BITSPERSAMPLE, bitsPerSample);
  TIFFSetField(m_tiff, TIFFTAG_SAMPLESPERPIXEL, m_bpp / bitsPerSample);
  TIFFSetField(m_tiff, TIFFTAG_ORIENTATION, orientation);

  bool zstd = false;
  if (m_bpp == 1)
    TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_CCITTFAX4);
  else {
    std::wstring compressionType =
        ((TEnumProperty *)(m_properties->getProperty("Compression Type")))
            ->getValue();
    if (compressionType == TNZ_INFO_COMPRESS_ZSTD) {
      zstd = TIFFIsCODECConfigured(COMPRESSION_ZSTD);
      if (zstd) {
        // Level 1: as small as the higher levels on painted images, several
        // times faster to write; reading speed does not depend on the level
        TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_ZSTD);
        TIFFSetField(m_tiff, TIFFTAG_ZSTD_LEVEL, 1);
        TIFFSetField(m_tiff, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
      } else
        TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
    } else if (compressionType == TNZ_INFO_COMPRESS_LZW ||
               compressionType == TNZ_INFO_COMPRESS_LZW_LEG)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
    else if (compressionType == TNZ_INFO_COMPRESS_PACKBITS)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_PACKBITS);
    else if (compressionType == TNZ_INFO_COMPRESS_CCITTFAX3)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_CCITTFAX3);
    else if (compressionType == TNZ_INFO_COMPRESS_CCITTFAX4)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_CCITTFAX4);
    else if (compressionType == TNZ_INFO_COMPRESS_CCITTRLE)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_CCITTRLE);
    else if (compressionType == TNZ_INFO_COMPRESS_JPEG)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_JPEG);
    else if (compressionType == TNZ_INFO_COMPRESS_OJPEG)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_OJPEG);
    else if (compressionType == TNZ_INFO_COMPRESS_NONE)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
    else if (compressionType == TNZ_INFO_COMPRESS_THUNDERSCAN)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_THUNDERSCAN);
    else if (compressionType == TNZ_INFO_COMPRESS_ADOBE_DEFLATE)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_ADOBE_DEFLATE);
    else if (compressionType == TNZ_INFO_COMPRESS_DEFLATE)
      TIFFSetField(m_tiff, TIFFTAG_COMPRESSION, COMPRESSION_DEFLATE);
    else
      assert(false);
  }
  TIFFSetField(m_tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(
      m_tiff, TIFFTAG_PHOTOMETRIC,
      (m_bpp == 8 || m_bpp == 1) ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(m_tiff, TIFFTAG_XRESOLUTION, m_info.m_dpix);
  TIFFSetField(m_tiff, TIFFTAG_YRESOLUTION, m_info.m_dpiy);
  TIFFSetField(m_tiff, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
  // Zstandard compresses better with strips of about 1 MB than with the
  // default 8 KB
  uint32_t rowsPerStrip = TIFFDefaultStripSize(m_tiff, 0);
  if (zstd) {
    tmsize_t rowSize = TIFFScanlineSize(m_tiff);
    if (rowSize > 0)
      rowsPerStrip =
          (uint32_t)std::max<tmsize_t>(1, ((tmsize_t)1 << 20) / rowSize);
  }
  TIFFSetField(m_tiff, TIFFTAG_ROWSPERSTRIP, rowsPerStrip);

  m_row = 0;
  if (m_bpp == 1)
    m_lineBuffer = new unsigned char[m_info.m_lx / 8 + 1];
  else
    m_lineBuffer =
        new unsigned char[(m_bpp == 1 ? 1 : m_bpp / 8) * m_info.m_lx];
}

//------------------------------------------------------------

void TifWriter::flush() { TIFFFlush(m_tiff); }

//------------------------------------------------------------

void TifWriter::writeLine(short *buffer) {
  int delta = 1;
  int start = 0;
  if (m_RightToLeft) {
    delta = -1;
    start = m_info.m_lx - 1;
  }
  if (m_bpp == 16) {
    unsigned short *pix = ((unsigned short *)buffer) + start;
    for (int i = 0; i < m_info.m_lx; i++) {
      unsigned short *b = (unsigned short *)m_lineBuffer + i * 2;
      b[0]              = pix[0];
      b[1]              = pix[1];
      pix               = pix + delta;
    }
  } else {
    assert(m_bpp == 48 || m_bpp == 64);
    TPixel64 *pix = ((TPixel64 *)buffer) + start;

    if (m_bpp == 64)
      for (int i = 0; i < m_info.m_lx; i++) {
        unsigned short *b = (unsigned short *)m_lineBuffer + i * 4;
        b[0]              = pix->r;
        b[1]              = pix->g;
        b[2]              = pix->b;
        b[3]              = pix->m;
        pix               = pix + delta;
      }
    else if (m_bpp == 48)
      for (int i = 0; i < m_info.m_lx; i++) {
        unsigned short *b = (unsigned short *)m_lineBuffer + i * 3;
        b[0]              = pix->r;
        b[1]              = pix->g;
        b[2]              = pix->b;
        pix               = pix + delta;
      }
  }
  TIFFWriteScanline(m_tiff, m_lineBuffer, m_row++, 0);
}

//------------------------------------------------------------

void TifWriter::fillBits(UCHAR *bufout, UCHAR *bufin, int lx, int incr) {
  int lx1 = lx / 8 + ((lx % 8) ? 1 : 0);

  for (int i = 0; i < lx1; i++, bufout++) {
    UCHAR pix = 0xff;
    for (int j = 0; j < 8; j++, bufin += incr)
      if (*bufin < m_bwThreshold) pix &= ~(0x1 << (7 - j));
    *bufout = pix;
  }
}

//------------------------------------------------------

void TifWriter::writeLine(char *buffer) {
  int delta = 1;
  int start = 0;
  if (m_RightToLeft) {
    delta = -1;
    start = m_info.m_lx - 1;
  }
  if (m_bpp == 1)
    fillBits(m_lineBuffer, ((unsigned char *)buffer) + start, m_info.m_lx,
             delta);
  else if (m_bpp == 8) {
    unsigned char *pix = ((unsigned char *)buffer) + start;
    for (int i = 0; i < m_info.m_lx; i++) {
      unsigned char *b = m_lineBuffer + i;
      b[0]             = pix[0];
      pix              = pix + delta;
    }
  } else {
    assert(m_bpp == 24 || m_bpp == 32);
    TPixel32 *pix = ((TPixel32 *)buffer) + start;

    if (m_bpp == 32)
      for (int i = 0; i < m_info.m_lx; i++) {
        unsigned char *b = m_lineBuffer + i * 4;
        b[0]             = pix->r;
        b[1]             = pix->g;
        b[2]             = pix->b;
        b[3]             = pix->m;
        pix              = pix + delta;
      }
    else if (m_bpp == 24)
      for (int i = 0; i < m_info.m_lx; i++) {
        unsigned char *b = m_lineBuffer + i * 3;
        b[0]             = pix->r;
        b[1]             = pix->g;
        b[2]             = pix->b;
        pix              = pix + delta;
      }
  }
  TIFFWriteScanline(m_tiff, m_lineBuffer, m_row++, 0);
}

//============================================================
#ifdef _DEBUG
/* Error & Warning Handler per debug */

extern "C" {
static void MyWarningHandler(const char *module, const char *fmt, va_list ap) {
  std::string outMsg;
  char msg[2048];
  msg[0] = 0;
  if (module != NULL) outMsg = std::string(module);
  outMsg += "Warning, ";

  _vsnprintf(msg, 2048, fmt, ap);
  strcat(msg, ".\n");

  outMsg += msg;
  TSystem::outputDebug(outMsg);
}

static void MyErrorHandler(const char *module, const char *fmt, va_list ap) {
  std::string outMsg;
  char msg[2048];
  msg[0] = 0;
  if (module != NULL) outMsg = std::string(module);
  // outMsg += "Warning, ";

  _vsnprintf(msg, 2048, fmt, ap);
  strcat(msg, ".\n");

  outMsg += msg;
  TSystem::outputDebug(outMsg);
}
}

#endif

Tiio::Reader *Tiio::makeTifReader() {
#ifdef _DEBUG
  TIFFSetErrorHandler(MyErrorHandler);
  TIFFSetWarningHandler(MyWarningHandler);
#endif
  return new TifReader();
}

//------------------------------------------------------------

Tiio::Writer *Tiio::makeTifWriter() {
#ifdef _DEBUG
  TIFFSetErrorHandler(MyErrorHandler);
  TIFFSetWarningHandler(MyWarningHandler);
#endif

  return new TifWriter();
}
