

#include "trandom.h"
#include "tfxparam.h"
#include "stdfx.h"

class NoiseFx final : public TStandardRasterFx {
  FX_PLUGIN_DECLARATION(NoiseFx)

  TRasterFxPort m_input;
  TDoubleParamP m_value;
  TBoolParamP m_Red;
  TBoolParamP m_Green;
  TBoolParamP m_Blue;
  TBoolParamP m_BW;
  TBoolParamP m_Animate;

public:
  NoiseFx()
      : m_value(100.0)
      , m_Red(1.0)
      , m_Green(1.0)
      , m_Blue(1.0)
      , m_BW(0.0)
      , m_Animate(0.0) {
    bindParam(this, "Intensity", m_value);
    bindParam(this, "Red", m_Red);
    bindParam(this, "Green", m_Green);
    bindParam(this, "Blue", m_Blue);
    bindParam(this, "Black_White", m_BW);
    bindParam(this, "Animate", m_Animate);
    addInputPort("Source", m_input);
    m_value->setValueRange(0, (std::numeric_limits<double>::max)());
  }

  ~NoiseFx(){};

  bool doGetBBox(double frame, TRectD &bBox,
                 const TRenderSettings &info) override {
    if (m_input.isConnected())
      return m_input->doGetBBox(frame, bBox, info);
    else {
      bBox = TRectD();
      return false;
    }
  }

  void doCompute(TTile &tile, double frame, const TRenderSettings &ri) override;
  std::string getAlias(double frame,
                       const TRenderSettings &info) const override;

  // Computed without the placement's translation and rotation, then moved
  // into place: the grain follows the source like on Vector and Toonz Raster
  // levels, and does not depend on where the tile starts (#5407).
  bool canHandle(const TRenderSettings &info, double frame) override {
    return false;
  }
};

//------------------------------------------------------------------------------

namespace {
template <class PIXEL>
class RayleighNoise {
  std::vector<double> noise_buf;

public:
  RayleighNoise(double sigma, int seed = 0) {
    noise_buf.resize(PIXEL::maxChannelValue + 1);
    TRandom random(seed);
    sigma = log(sigma * 0.07 + 1);
    if (PIXEL::maxChannelValue == 255)
      sigma = 2.0 * sigma * sigma * sigma * sigma;
    else
      sigma = 257.0 * 2.0 * sigma * sigma * sigma * sigma;
    for (int i = 0; i < PIXEL::maxChannelValue + 1; i++) {
      noise_buf[i] = sigma * sqrt(-log(1.0 - random.getFloat())) *
                     cos(M_PI * (2.0 * random.getFloat() - 1.0));
    }
  }
  double get_value(int index) {
    tcrop(index, 0, PIXEL::maxChannelValue);
    return noise_buf[index];
  }
};
}

namespace {
// Value in [0, 1) depending only on the pixel position, the seed and the
// channel: unlike a random stream scanned over the tile, it does not change
// when the tile origin or size does.
inline float pixelRandom(int x, int y, unsigned int seed, unsigned int chan) {
  unsigned long long h = (unsigned long long)(unsigned int)x;
  h = h * 0x9E3779B97F4A7C15ULL ^ (unsigned int)y;
  h = h * 0xBF58476D1CE4E5B9ULL ^ seed;
  h = h * 0x94D049BB133111EBULL ^ chan;
  h ^= h >> 31;
  h *= 0xBF58476D1CE4E5B9ULL;
  h ^= h >> 29;
  return (float)(h >> 40) / (float)(1ULL << 24);
}
}  // namespace

template <typename PIXEL, typename PIXELGRAY, typename CHANNEL_TYPE>
void doNoise(TRasterPT<PIXEL> &ras, const TPoint &origin, double sigma,
             bool bw, bool red, bool green, bool blue, bool animate,
             double frame) {
  RayleighNoise<PIXEL> noise(sigma);

  unsigned int seed = animate ? (unsigned int)tfloor(frame) : 0;
  int j;
  ras->lock();
  for (j = 0; j < ras->getLy(); j++) {
    PIXEL *pix    = ras->pixels(j);
    PIXEL *endPix = pix + ras->getLx();
    int y         = origin.y + j;
    for (int x = origin.x; pix < endPix; ++x) {
      if (bw) {
        double index;
        double value;
        index = pixelRandom(x, y, seed, 0) * pix->m;
        value = noise.get_value(tfloor(index));

        // value =
        // (value<pix->m)?((value>0)?(int)value:0):PIXEL::maxChannelValue;
        // if(value)
        //{
        int reference;
        reference = PIXELGRAY::from(*pix).value;
        pix->r    = tcrop<int>(value + reference, 0, pix->m);
        pix->g    = tcrop<int>(value + reference, 0, pix->m);
        pix->b    = tcrop<int>(value + reference, 0, pix->m);
        //}
      } else {
        double r, g, b, index;
        if (red) {
          index  = pixelRandom(x, y, seed, 1) * pix->m;
          r      = noise.get_value(tfloor(index)) + pix->r;
          pix->r = tcrop<int>(r, 0, pix->m);
        }
        if (green) {
          index  = pixelRandom(x, y, seed, 2) * pix->m;
          g      = noise.get_value(tfloor(index)) + pix->g;
          pix->g = tcrop<int>(g, 0, pix->m);
        }
        if (blue) {
          index  = pixelRandom(x, y, seed, 3) * pix->m;
          b      = noise.get_value(tfloor(index)) + pix->b;
          pix->b = tcrop<int>(b, 0, pix->m);
        }
      }
      pix++;
    }
  }

  ras->unlock();
}

//-------------------------------------------------------------------

void NoiseFx::doCompute(TTile &tile, double frame, const TRenderSettings &ri) {
  if (!m_input.isConnected()) return;

  m_input->compute(tile, frame, ri);

  double sigma = m_value->getValue(frame);
  bool bw      = m_BW->getValue();
  bool red     = m_Red->getValue();
  bool green   = m_Green->getValue();
  bool blue    = m_Blue->getValue();
  bool animate = m_Animate->getValue();
  if (sigma == 0.0) return;

  TPoint origin(tround(tile.m_pos.x), tround(tile.m_pos.y));
  TRaster32P raster32 = tile.getRaster();
  if (raster32)
    doNoise<TPixel32, TPixelGR8, UCHAR>(raster32, origin, sigma, bw, red,
                                        green, blue, animate, frame);
  else {
    TRaster64P raster64 = tile.getRaster();
    if (raster64)
      doNoise<TPixel64, TPixelGR16, USHORT>(raster64, origin, sigma, bw, red,
                                            green, blue, animate, frame);
    else
      throw TException("Noise: unsupported Pixel Type");
  }
}
//------------------------------------------------------------------

std::string NoiseFx::getAlias(double frame, const TRenderSettings &info) const {
  std::string alias = getFxType();
  alias += "[";

  // alias degli effetti connessi alle porte di input separati da virgole
  // una porta non connessa da luogo a un alias vuoto (stringa vuota)
  int i = 0;

  for (i = 0; i < getInputPortCount(); i++) {
    TFxPort *port = getInputPort(i);
    if (port->isConnected()) {
      TRasterFxP ifx = port->getFx();
      assert(ifx);
      alias += ifx->getAlias(frame, info);
    }
    alias += ",";
  }

  bool addframe = 0;
  std::string paramalias("");
  for (i = 0; i < getParams()->getParamCount(); i++) {
    TParam *param = getParams()->getParam(i);
    paramalias += param->getName() + "=" + param->getValueAlias(frame, 3);
    if (param->getName() == "Animate" && param->getValueAlias(frame, 0) == "1")
      addframe = true;
  }

  if (addframe) alias += std::to_string(frame) + ",";
  alias += paramalias + "]";

  return alias;
}

//------------------------------------------------------------------

FX_PLUGIN_IDENTIFIER(NoiseFx, "noiseFx")
