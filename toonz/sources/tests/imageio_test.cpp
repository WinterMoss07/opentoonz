// Image file round trips through OpenToonz's readers and writers, run by the
// Windows workflow on generated test images (tests/make_test_images.py).
// Usage: imageio_test <output folder> <reference 8-bit tif> <tif>...
// Exit code: number of failed checks.

#include "tnzimage.h"
#include "timage_io.h"
#include "trasterimage.h"
#include "traster.h"
#include "tfilepath.h"
#include "tproperty.h"
#include "tiio.h"
#include "tconvert.h"

#include "tiffio.h"

#include <QCoreApplication>
#include <QDir>

#include <cmath>
#include <cwchar>
#include <map>
#include <cstdio>
#include <functional>
#include <string>

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
  std::fflush(stdout);
  if (!ok) ++failures;
}

enum Depth { D8, D16, DFloat };

TRasterP load(const TFilePath &fp, Depth depth) {
  try {
    TImageReaderP reader(fp);
    reader->enable16BitRead(depth != D8);
    reader->enableFloatRead(depth == DFloat);
    TRasterImageP ri = reader->load();
    return ri.getPointer() ? ri->getRaster() : TRasterP();
  } catch (...) {
    return TRasterP();
  }
}

// Pixel as 4 floats in [0, 1] (r, g, b, m)
void pixel(const TRasterP &ras, int x, int y, float out[4]) {
  if (TRaster32P r = ras) {
    TPixel32 p = r->pixels(y)[x];
    out[0] = p.r / 255.f, out[1] = p.g / 255.f, out[2] = p.b / 255.f,
    out[3] = p.m / 255.f;
  } else if (TRaster64P r = ras) {
    TPixel64 p = r->pixels(y)[x];
    out[0] = p.r / 65535.f, out[1] = p.g / 65535.f, out[2] = p.b / 65535.f,
    out[3] = p.m / 65535.f;
  } else if (TRasterFP r = ras) {
    TPixelF p = r->pixels(y)[x];
    out[0] = p.r, out[1] = p.g, out[2] = p.b, out[3] = p.m;
  } else if (TRasterGR8P r = ras) {
    float v = r->pixels(y)[x].value / 255.f;
    out[0] = out[1] = out[2] = v, out[3] = 1.f;
  } else
    out[0] = out[1] = out[2] = out[3] = -1.f;
}

const char *depthName(const TRasterP &ras) {
  if (TRaster32P(ras)) return "8-bit";
  if (TRaster64P(ras)) return "16-bit";
  if (TRasterFP(ras)) return "float";
  if (TRasterGR8P(ras)) return "grey 8-bit";
  return "other";
}

// Largest and mean difference between a and f(b), color and matte
void compare(const TRasterP &a, const TRasterP &b, double &maxDiff,
             double &meanDiff,
             const std::function<float(float)> &f = [](float v) {
               return v;
             }) {
  maxDiff = 1e9, meanDiff = 1e9;
  if (!a.getPointer() || !b.getPointer() || a->getLx() != b->getLx() || a->getLy() != b->getLy())
    return;
  double sum = 0, mx = 0;
  float pa[4], pb[4];
  for (int y = 0; y < a->getLy(); ++y)
    for (int x = 0; x < a->getLx(); ++x) {
      pixel(a, x, y, pa);
      pixel(b, x, y, pb);
      for (int c = 0; c < 4; ++c) {
        double d = std::abs(pa[c] - (c < 3 ? f(pb[c]) : pb[c]));
        sum += d, mx = std::max(mx, d);
      }
    }
  maxDiff  = mx;
  meanDiff = sum / (4.0 * a->getLx() * a->getLy());
}

std::string fmt(const char *f, double a, double b) {
  char buf[256];
  std::snprintf(buf, sizeof buf, f, a, b);
  return buf;
}

int tiffCompression(const TFilePath &fp) {
  TIFF *tif = TIFFOpen(fp.getQString().toLocal8Bit().constData(), "r");
  if (!tif) return -1;
  uint16_t c = 0;
  TIFFGetField(tif, TIFFTAG_COMPRESSION, &c);
  TIFFClose(tif);
  return c;
}

// Writes ras with the given writer properties, reads it back
TRasterP roundTrip(const TRasterP &ras, const TFilePath &out,
                   const std::map<std::string, std::wstring> &props,
                   Depth depth) {
  try {
    TPropertyGroup *pg = Tiio::makeWriterProperties(out.getType());
    for (auto &p : props)
      if (TEnumProperty *e =
              dynamic_cast<TEnumProperty *>(pg->getProperty(p.first)))
        e->setValue(p.second);
    TImageWriterP writer(out);
    writer->setProperties(pg);
    delete pg;
    writer->save(TRasterImageP(new TRasterImage(ras)));
  } catch (...) {
    return TRasterP();
  }
  return load(out, depth);
}

}  // namespace

int main(int argc, char *argv[]) {
  QCoreApplication app(argc, argv);
  if (argc < 4) {
    std::printf("usage: imageio_test <out dir> <ref 8-bit tif> <tif>...\n");
    return 1;
  }
  initImageIo();
  QDir().mkpath(argv[1]);
  TFilePath outDir(QString::fromLocal8Bit(argv[1]));
  TFilePath refPath(QString::fromLocal8Bit(argv[2]));

  // 1. Reading: every file looks like the 8-bit reference
  TRasterP ref = load(refPath, D8);
  check(ref.getPointer() != 0, "read " + refPath.getName());
  if (!ref.getPointer()) return failures;
  for (int i = 3; i < argc; ++i) {
    TFilePath fp(QString::fromLocal8Bit(argv[i]));
    TRasterP ras = load(fp, DFloat);
    check(ras.getPointer() != 0, "read " + fp.getName() + " (" +
                                     (ras.getPointer() ? depthName(ras)
                                                       : "nothing") +
                                     ")");
    if (!ras.getPointer()) continue;
    double mx, mean;
    compare(ras, ref, mx, mean);
    // sRGB vs gamma 2.2 encoding, and 8-bit rounding
    check(mx < 0.05 && mean < 0.01,
          fp.getName() + " matches the 8-bit file" +
              fmt(" (max %.4f, mean %.5f)", mx, mean));
  }

  // 2. TIFF and PNG round trips must be exact
  struct Case {
    const char *ext, *name;
    std::map<std::string, std::wstring> props;
    Depth depth;
    int compression;
  };
  TRasterP ras16 = load(TFilePath(QString::fromLocal8Bit(argv[3])), D16);
  const Case cases[] = {
      {"tif", "zstd8", {{"Bits Per Pixel", L"32(RGBM)"}}, D8, 50000},
      {"tif", "zstd16", {{"Bits Per Pixel", L"64(RGBM)"}}, D16, 50000},
      {"tif",
       "lzw8",
       {{"Bits Per Pixel", L"32(RGBM)"},
        {"Compression Type", L"Lempel-Ziv and Welch encoding"}},
       D8,
       COMPRESSION_LZW},
      {"tif",
       "none16",
       {{"Bits Per Pixel", L"64(RGBM)"}, {"Compression Type", L"None"}},
       D16,
       COMPRESSION_NONE},
      {"png", "png8", {}, D8, 0},
  };
  for (const Case &c : cases) {
    TRasterP src = c.depth == D8 ? ref : ras16;
    if (!src.getPointer()) continue;
    TFilePath out = outDir + TFilePath(std::string(c.name) + "." + c.ext);
    TRasterP back = roundTrip(src, out, c.props, c.depth);
    double mx, mean;
    compare(back, src, mx, mean);
    check(mx == 0, std::string("round trip ") + c.name + "." + c.ext +
                       fmt(" (max %.6f, mean %.6f)", mx, mean));
    if (c.compression)
      check(tiffCompression(out) == c.compression,
            std::string(c.name) + ".tif compression " +
                std::to_string(tiffCompression(out)));
  }

  // 3. EXR round trips: written linear, read back display encoded (2.2)
  TRasterP rasF = load(TFilePath(QString::fromLocal8Bit(argv[argc - 1])), DFloat);
  if (TRasterFP(rasF)) {
    for (const wchar_t *bpp : {L"128(RGBA)_HF", L"128(RGBA)_F"})
      for (const wchar_t *comp : {L"None", L"ZIP", L"PIZ", L"RLE"})
        for (const wchar_t *storage :
             {L"Store Image as Scanlines", L"Store Image as Tiles"}) {
          std::string name = "exr_" + ::to_string(std::wstring(bpp)) + "_" +
                             ::to_string(std::wstring(comp)) +
                             (std::wcsstr(storage, L"Tiles") ? "_tiles" : "");
          for (char &ch : name)
            if (ch == '(' || ch == ')') ch = '_';
          TFilePath out = outDir + TFilePath(name + ".exr");
          TRasterP back = roundTrip(rasF, out,
                                    {{"Bits Per Pixel", bpp},
                                     {"Compression Type", comp},
                                     {"Storage Type", storage}},
                                    DFloat);
          double mx, mean;
          compare(back, rasF, mx, mean,
                  [](float v) { return v < 0 ? v : std::pow(v, 1 / 2.2f); });
          bool half = std::wcsstr(bpp, L"_HF") != nullptr;
          check(mx < (half ? 2e-3 : 1e-5),
                "round trip " + name + fmt(" (max %.6f, mean %.7f)", mx, mean));
        }
  } else
    check(false, "last file is read as float");

  std::printf("%d failure(s)\n", failures);
  return failures;
}
