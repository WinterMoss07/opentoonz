#include "exr.h"

#include "tiio_exr.h"
#include "tpixel.h"

#include <QMap>
#include <QString>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
inline unsigned char ftouc(float f, float gamma = 2.2f) {
  int i = static_cast<int>(255.0f * powf(f, 1.0f / gamma));
  if (i > 255) i = 255;
  if (i < 0) i = 0;

  return static_cast<unsigned char>(i);
}
inline float uctof(unsigned char uc, float gamma = 2.2f) {
  return powf(static_cast<float>(uc) / 255.0f, gamma);
}

inline unsigned short ftous(float f, float gamma = 2.2f) {
  int i = static_cast<int>(65535.0f * powf(f, 1.0f / gamma));
  if (i > 65535) i = 65535;
  if (i < 0) i = 0;

  return static_cast<unsigned short>(i);
}
inline float ustof(unsigned short us, float gamma = 2.2f) {
  return powf(static_cast<float>(us) / 65535.0f, gamma);
}

inline float toNonlinear(float f, float gamma = 2.2f) {
  if (f < 0.f) return f;
  return std::pow(f, 1.f / gamma);
}

const QMap<int, std::wstring> ExrCompTypeStr = {
    {EXR_COMPRESSION_NONE, L"None"},  {EXR_COMPRESSION_RLE, L"RLE"},
    {EXR_COMPRESSION_ZIPS, L"ZIPS"},  {EXR_COMPRESSION_ZIP, L"ZIP"},
    {EXR_COMPRESSION_PIZ, L"PIZ"}};

const std::wstring EXR_STORAGETYPE_SCANLINE = L"Store Image as Scanlines";
const std::wstring EXR_STORAGETYPE_TILE     = L"Store Image as Tiles";

[[noreturn]] void throwExrError(exr_result r, const char* what) {
  throw std::string(what) + ": " + exr_result_string(r);
}

// Converts one planar channel of a decoded part to floats
void planeToFloat(const exr_part& part, int c, std::vector<float>& out) {
  size_t n = (size_t)part.width * part.height;
  out.resize(n);
  const void* src = part.images[c];
  switch (part.header.channels[c].pixel_type) {
  case EXR_PIXEL_HALF:
    exr_half_to_float((const uint16_t*)src, out.data(), n);
    break;
  case EXR_PIXEL_FLOAT:
    memcpy(out.data(), src, n * sizeof(float));
    break;
  default:
    for (size_t i = 0; i < n; ++i) out[i] = (float)((const uint32_t*)src)[i];
    break;
  }
}
}  // namespace

//**************************************************************************
//    ExrReader  implementation
//**************************************************************************

class ExrReader final : public Tiio::Reader {
  std::vector<unsigned char> m_data;  // file content, until the image loads
  exr_reader* m_reader;
  std::vector<float> m_rgba;  // interleaved RGBA, once loaded
  int m_row;
  float m_colorSpaceGamma;

public:
  ExrReader() : m_reader(nullptr), m_row(0), m_colorSpaceGamma(2.2f) {}
  ~ExrReader() {
    if (m_reader) exr_reader_close(m_reader);
  }

  void open(FILE* file) override;
  Tiio::RowOrder getRowOrder() const override { return Tiio::TOP2BOTTOM; }
  bool read16BitIsEnabled() const override { return true; }
  int skipLines(int lineCount) override {
    m_row += lineCount;
    return lineCount;
  }
  void readLine(char* buffer, int x0, int x1, int shrink) override;
  void readLine(short* buffer, int x0, int x1, int shrink) override;
  void readLine(float* buffer, int x0, int x1, int shrink) override;
  void setColorSpaceGamma(const double gamma) override {
    assert(gamma > 0);
    m_colorSpaceGamma = static_cast<float>(gamma);
  }

private:
  void loadImage();
  const float* row() {
    if (m_rgba.empty()) loadImage();
    return m_rgba.data() + (size_t)m_row * m_info.m_lx * 4;
  }
};

void ExrReader::open(FILE* file) {
  // tinyexr reads from memory: the whole file is loaded once
  if (fseek(file, 0, SEEK_END) != 0) throw std::string("Cannot read the file");
  long size = ftell(file);
  if (size <= 0 || fseek(file, 0, SEEK_SET) != 0)
    throw std::string("Cannot read the file");
  m_data.resize(size);
  if (fread(m_data.data(), 1, size, file) != (size_t)size)
    throw std::string("Cannot read the file");

  exr_result res =
      exr_reader_open_memory(m_data.data(), m_data.size(), nullptr, &m_reader);
  if (!EXR_OK(res)) {
    m_reader = nullptr;
    throwExrError(res, "Not an EXR file");
  }
  res = exr_reader_parse_header(m_reader);
  if (!EXR_OK(res)) throwExrError(res, "Cannot read the EXR header");
  if (exr_reader_num_parts(m_reader) < 1) throw std::string("Empty EXR file");

  // Multipart files: the first part is shown
  const exr_header* h = exr_reader_part_header(m_reader, 0);
  if (!h) throw std::string("Invalid EXR header");
  if (h->part_type == EXR_PART_DEEP_SCANLINE ||
      h->part_type == EXR_PART_DEEP_TILED)
    throw std::string("Deep EXR files are not supported");
  if (h->compression == EXR_COMPRESSION_DWAA ||
      h->compression == EXR_COMPRESSION_DWAB ||
      h->compression == EXR_COMPRESSION_HTJ2K256 ||
      h->compression == EXR_COMPRESSION_HTJ2K32)
    throw std::string(
        "DWAA, DWAB and HTJ2K compressed EXR files are not supported");
  const exr_box2i& dw = h->data_window;
  if (h->num_channels < 1 || dw.max_x < dw.min_x || dw.max_y < dw.min_y)
    throw std::string("Invalid EXR header");

  m_info.m_lx             = dw.max_x - dw.min_x + 1;
  m_info.m_ly             = dw.max_y - dw.min_y + 1;
  m_info.m_samplePerPixel = std::min(h->num_channels, 4);
  // 32 bits for every pixel type, in order to return float rasters
  m_info.m_bitsPerSample = 32;
}

void ExrReader::loadImage() {
  exr_part part;
  memset(&part, 0, sizeof(part));
  exr_result res = exr_reader_read_part(m_reader, 0, &part);
  exr_reader_close(m_reader);
  m_reader = nullptr;
  std::vector<unsigned char>().swap(m_data);
  if (!EXR_OK(res)) throwExrError(res, "Cannot read the EXR image");

  struct PartGuard {
    exr_part* p;
    ~PartGuard() { exr_part_free(nullptr, p); }
  } guard{&part};
  if (part.width != m_info.m_lx || part.height != m_info.m_ly || !part.images)
    throw std::string("Invalid EXR image size");

  size_t n = (size_t)part.width * part.height;

  if (exr_part_is_luminance_chroma(&part)) {
    float* rgba = nullptr;
    int w = 0, h = 0;
    res = exr_part_yc_to_rgba_float(nullptr, &part, &rgba, &w, &h);
    if (!EXR_OK(res)) throwExrError(res, "Cannot read the EXR image");
    m_rgba.assign(rgba, rgba + n * 4);
    free(rgba);
    return;
  }

  // Look up R, G, B, A; a single Y (or unnamed) channel is grey
  int idx[4] = {-1, -1, -1, -1}, grey = -1;
  const exr_header& hd = part.header;
  for (int c = 0; c < hd.num_channels; ++c) {
    const exr_channel& ch = hd.channels[c];
    if (ch.x_sampling != 1 || ch.y_sampling != 1) continue;
    if (!strcmp(ch.name, "R"))
      idx[0] = c;
    else if (!strcmp(ch.name, "G"))
      idx[1] = c;
    else if (!strcmp(ch.name, "B"))
      idx[2] = c;
    else if (!strcmp(ch.name, "A"))
      idx[3] = c;
    else if (!strcmp(ch.name, "Y") || grey < 0)
      grey = c;
  }
  if (idx[0] < 0 && idx[1] < 0 && idx[2] < 0 && grey >= 0)
    idx[0] = idx[1] = idx[2] = grey;

  m_rgba.assign(n * 4, 0.0f);
  std::vector<float> plane;
  for (int k = 0; k < 4; ++k) {
    if (idx[k] < 0) {
      if (k == 3)  // no alpha: opaque
        for (size_t i = 0; i < n; ++i) m_rgba[4 * i + 3] = 1.0f;
      continue;
    }
    planeToFloat(part, idx[k], plane);
    for (size_t i = 0; i < n; ++i) m_rgba[4 * i + k] = plane[i];
  }
}

void ExrReader::readLine(char* buffer, int x0, int x1, int shrink) {
  if (m_row < 0 || m_row >= m_info.m_ly) {
    memset(buffer, 0, (x1 - x0 + 1) * 4);
    m_row++;
    return;
  }
  TPixel32* pix  = (TPixel32*)buffer + x0;
  const float* v = row() + x0 * 4;
  int width =
      (x1 < x0) ? (m_info.m_lx - 1) / shrink + 1 : (x1 - x0) / shrink + 1;
  for (int i = 0; i < width; i++, v += shrink * 4, pix += shrink) {
    pix->r = ftouc(v[0], m_colorSpaceGamma);
    pix->g = ftouc(v[1], m_colorSpaceGamma);
    pix->b = ftouc(v[2], m_colorSpaceGamma);
    pix->m = ftouc(v[3], 1.0f);
  }
  m_row++;
}

void ExrReader::readLine(short* buffer, int x0, int x1, int shrink) {
  if (m_row < 0 || m_row >= m_info.m_ly) {
    memset(buffer, 0, (x1 - x0 + 1) * 8);
    m_row++;
    return;
  }
  TPixel64* pix  = (TPixel64*)buffer + x0;
  const float* v = row() + x0 * 4;
  int width =
      (x1 < x0) ? (m_info.m_lx - 1) / shrink + 1 : (x1 - x0) / shrink + 1;
  for (int i = 0; i < width; i++, v += shrink * 4, pix += shrink) {
    pix->r = ftous(v[0], m_colorSpaceGamma);
    pix->g = ftous(v[1], m_colorSpaceGamma);
    pix->b = ftous(v[2], m_colorSpaceGamma);
    pix->m = ftous(v[3], 1.0f);
  }
  m_row++;
}

void ExrReader::readLine(float* buffer, int x0, int x1, int shrink) {
  if (m_row < 0 || m_row >= m_info.m_ly) {
    memset(buffer, 0, (x1 - x0 + 1) * 16);
    m_row++;
    return;
  }
  TPixelF* pix   = (TPixelF*)buffer + x0;
  const float* v = row() + x0 * 4;
  int width =
      (x1 < x0) ? (m_info.m_lx - 1) / shrink + 1 : (x1 - x0) / shrink + 1;
  // Read as nonlinear; linear computing converts it back later
  for (int i = 0; i < width; i++, v += shrink * 4, pix += shrink) {
    pix->r = toNonlinear(v[0], m_colorSpaceGamma);
    pix->g = toNonlinear(v[1], m_colorSpaceGamma);
    pix->b = toNonlinear(v[2], m_colorSpaceGamma);
    pix->m = toNonlinear(v[3], 1.0f);
  }
  m_row++;
}

//============================================================

Tiio::ExrWriterProperties::ExrWriterProperties()
    : m_compressionType("Compression Type")
    , m_storageType("Storage Type")
    , m_bitsPerPixel("Bits Per Pixel")
    , m_colorSpaceGamma("Color Space Gamma", 0.1, 10.0, 2.2) {
  // internally handles float raster
  m_bitsPerPixel.addValue(L"96(RGB)_HF");
  m_bitsPerPixel.addValue(L"128(RGBA)_HF");
  m_bitsPerPixel.addValue(L"96(RGB)_F");
  m_bitsPerPixel.addValue(L"128(RGBA)_F");
  m_bitsPerPixel.setValue(L"128(RGBA)_HF");

  for (int type : {EXR_COMPRESSION_NONE, EXR_COMPRESSION_RLE,
                   EXR_COMPRESSION_ZIPS, EXR_COMPRESSION_ZIP,
                   EXR_COMPRESSION_PIZ})
    m_compressionType.addValue(ExrCompTypeStr.value(type));
  m_compressionType.setValue(ExrCompTypeStr.value(EXR_COMPRESSION_NONE));

  m_storageType.addValue(EXR_STORAGETYPE_SCANLINE);
  m_storageType.addValue(EXR_STORAGETYPE_TILE);
  m_storageType.setValue(EXR_STORAGETYPE_SCANLINE);

  bind(m_bitsPerPixel);
  bind(m_compressionType);
  bind(m_storageType);
  bind(m_colorSpaceGamma);
}

void Tiio::ExrWriterProperties::updateTranslation() {
  m_bitsPerPixel.setQStringName(tr("Bits Per Pixel"));
  // internally handles float raster
  m_bitsPerPixel.setItemUIName(L"96(RGB)_HF", tr("48(RGB Half Float)"));
  m_bitsPerPixel.setItemUIName(L"128(RGBA)_HF", tr("64(RGBA Half Float)"));
  m_bitsPerPixel.setItemUIName(L"96(RGB)_F", tr("96(RGB Float)"));
  m_bitsPerPixel.setItemUIName(L"128(RGBA)_F", tr("128(RGBA Float)"));

  m_compressionType.setQStringName(tr("Compression Type"));
  m_compressionType.setItemUIName(ExrCompTypeStr.value(EXR_COMPRESSION_NONE),
                                  tr("No compression"));
  m_compressionType.setItemUIName(ExrCompTypeStr.value(EXR_COMPRESSION_RLE),
                                  tr("Run Length Encoding (RLE)"));
  m_compressionType.setItemUIName(ExrCompTypeStr.value(EXR_COMPRESSION_ZIPS),
                                  tr("ZIP compression per Scanline (ZIPS)"));
  m_compressionType.setItemUIName(
      ExrCompTypeStr.value(EXR_COMPRESSION_ZIP),
      tr("ZIP compression per scanline band (ZIP)"));
  m_compressionType.setItemUIName(ExrCompTypeStr.value(EXR_COMPRESSION_PIZ),
                                  tr("PIZ-based wavelet compression (PIZ)"));

  m_storageType.setQStringName(tr("Storage Type"));
  m_storageType.setItemUIName(EXR_STORAGETYPE_SCANLINE, tr("Scan-line based"));
  m_storageType.setItemUIName(EXR_STORAGETYPE_TILE, tr("Tile based"));

  m_colorSpaceGamma.setQStringName(tr("Color Space Gamma"));
}

//============================================================

class ExrWriter final : public Tiio::Writer {
  std::vector<float> m_planes[4];  // R, G, B, A
  int m_row;
  FILE* m_fp;
  int m_bpp;
  bool m_half, m_tiled;
  exr_compression m_compression;

public:
  ExrWriter()
      : m_row(0)
      , m_fp(nullptr)
      , m_bpp(128)
      , m_half(true)
      , m_tiled(false)
      , m_compression(EXR_COMPRESSION_NONE) {}

  void open(FILE* file, const TImageInfo& info) override;
  void writeLine(char* buffer) override;
  void writeLine(short* buffer) override;
  void writeLine(float* buffer) override;

  void flush() override;

  Tiio::RowOrder getRowOrder() const override { return Tiio::TOP2BOTTOM; }

  // m_bpp is set to "Bits Per Pixel" property value in the function open()
  bool writeAlphaSupported() const override { return m_bpp == 128; }
  bool writeInLinearColorSpace() const override { return true; }

private:
  template <class Pix, class Conv>
  void storeLine(const Pix* pix, Conv conv) {
    if (m_row >= m_info.m_ly) return;
    size_t off = (size_t)m_row * m_info.m_lx;
    bool alpha = m_bpp == 128;
    for (int x = 0; x < m_info.m_lx; ++x, ++pix) {
      m_planes[0][off + x] = conv(pix->r, false);
      m_planes[1][off + x] = conv(pix->g, false);
      m_planes[2][off + x] = conv(pix->b, false);
      if (alpha) m_planes[3][off + x] = conv(pix->m, true);
    }
    m_row++;
  }
};

void ExrWriter::open(FILE* file, const TImageInfo& info) {
  m_fp   = file;
  m_info = info;

  if (!m_properties) m_properties = new Tiio::ExrWriterProperties();

  TEnumProperty* bitsPerPixel =
      (TEnumProperty*)(m_properties->getProperty("Bits Per Pixel"));
  std::wstring bpp = bitsPerPixel ? bitsPerPixel->getValue() : L"128(RGBA)_HF";
  m_bpp            = std::stoi(bpp);
  assert(m_bpp == 96 || m_bpp == 128);
  m_half = QString::fromStdWString(bpp).endsWith("_HF");

  TEnumProperty* compression =
      (TEnumProperty*)(m_properties->getProperty("Compression Type"));
  m_compression =
      compression ? (exr_compression)ExrCompTypeStr.key(compression->getValue(),
                                                        EXR_COMPRESSION_NONE)
                  : EXR_COMPRESSION_NONE;

  TEnumProperty* storage =
      (TEnumProperty*)(m_properties->getProperty("Storage Type"));
  m_tiled = storage && storage->getValue() == EXR_STORAGETYPE_TILE;

  size_t n = (size_t)m_info.m_lx * m_info.m_ly;
  for (int c = 0; c < (m_bpp == 128 ? 4 : 3); c++) m_planes[c].assign(n, 0.0f);
}

// unused
void ExrWriter::writeLine(char* buffer) {
  storeLine((const TPixel32*)buffer, [](unsigned char v, bool alpha) {
    return uctof(v, alpha ? 1.0f : 2.2f);
  });
}

// unused
void ExrWriter::writeLine(short* buffer) {
  storeLine((const TPixel64*)buffer, [](unsigned short v, bool alpha) {
    return ustof(v, alpha ? 1.0f : 2.2f);
  });
}

void ExrWriter::writeLine(float* buffer) {
  // the raster is already linearized (see MovieRenderer::Imp::
  // postProcessImage() in movierenderer.cpp)
  storeLine((const TPixelF*)buffer, [](float v, bool) { return v; });
}

void ExrWriter::flush() {
  size_t n = (size_t)m_info.m_lx * m_info.m_ly;

  // Channels in name order (A, B, G, R), as the format stores them
  static const char* names[4] = {"A", "B", "G", "R"};
  static const int planes[4]  = {3, 2, 1, 0};
  int first = (m_bpp == 128) ? 0 : 1, count = 4 - first;

  exr_channel channels[4];
  void* images[4];
  std::vector<uint16_t> half[4];
  memset(channels, 0, sizeof(channels));
  for (int i = 0; i < count; ++i) {
    int k = first + i;
    strcpy(channels[i].name, names[k]);
    channels[i].pixel_type = m_half ? EXR_PIXEL_HALF : EXR_PIXEL_FLOAT;
    channels[i].x_sampling = channels[i].y_sampling = 1;
    float* src = m_planes[planes[k]].data();
    if (m_half) {
      half[i].resize(n);
      exr_float_to_half(src, half[i].data(), n);
      images[i] = half[i].data();
    } else
      images[i] = src;
  }

  exr_part part;
  memset(&part, 0, sizeof(part));
  exr_header& h         = part.header;
  h.part_type           = m_tiled ? EXR_PART_TILED : EXR_PART_SCANLINE;
  h.compression         = m_compression;
  h.line_order          = EXR_LINEORDER_INCREASING_Y;
  h.data_window         = {0, 0, m_info.m_lx - 1, m_info.m_ly - 1};
  h.display_window      = h.data_window;
  h.pixel_aspect_ratio  = 1.0f;
  h.screen_window_width = 1.0f;
  h.num_channels        = count;
  h.channels            = channels;
  if (m_tiled) {
    h.tiled         = 1;
    h.tile_x_size   = 128;
    h.tile_y_size   = 128;
    h.level_mode    = EXR_TILE_ONE_LEVEL;
    h.rounding_mode = EXR_TILE_ROUND_DOWN;
  }
  part.width  = m_info.m_lx;
  part.height = m_info.m_ly;
  part.images = images;

  exr_image img;
  memset(&img, 0, sizeof(img));
  img.num_parts = 1;
  img.parts     = &part;

  void* mem   = nullptr;
  size_t size = 0;
  exr_result res =
      exr_save_to_memory(&mem, &size, nullptr, &img, m_compression);
  if (!EXR_OK(res)) throwExrError(res, "Cannot encode the EXR image");
  bool written = fwrite(mem, 1, size, m_fp) == size;
  free(mem);
  if (!written) throw std::string("Cannot write the EXR file");
}

//============================================================

Tiio::Reader* Tiio::makeExrReader() { return new ExrReader(); }

//------------------------------------------------------------

Tiio::Writer* Tiio::makeExrWriter() { return new ExrWriter(); }
