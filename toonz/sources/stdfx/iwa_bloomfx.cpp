#include "iwa_bloomfx.h"

#include "tparamuiconcept.h"

namespace {
// convert sRGB color space to power space
template <typename T = double>
inline T to_linear_color_space(T nonlinear_color, T exposure, T gamma) {
  if (nonlinear_color <= T(0)) return T(0);
  return std::pow(nonlinear_color, gamma) / exposure;
}
// convert power space to sRGB color space
template <typename T = double>
inline T to_nonlinear_color_space(T linear_color, T exposure, T gamma) {
  if (linear_color <= T(0)) return T(0);
  return std::pow(linear_color * exposure, T(1) / gamma);
}
template <class T = double>
const T &clamp(const T &v, const T &lo, const T &hi) {
  assert(!(hi < lo));
  return (v < lo) ? lo : (hi < v) ? hi : v;
}
}  // namespace

//--------------------------------------------
// Iwa_BloomFx
//--------------------------------------------
Iwa_BloomFx::Iwa_BloomFx()
    : m_gamma(2.2)
    , m_gammaAdjust(0.)
    , m_auto_gain(false)
    , m_gain_adjust(0.0)
    , m_gain(2.0)
    , m_decay(1)
    , m_size(100.0)
    , m_alpha_rendering(false)
    , m_alpha_mode(new TIntEnumParam(NoAlpha, "No Alpha")) {
  addInputPort("Source", m_source);
  bindParam(this, "gamma", m_gamma);
  bindParam(this, "gammaAdjust", m_gammaAdjust);
  bindParam(this, "auto_gain", m_auto_gain);
  bindParam(this, "gain_adjust", m_gain_adjust);
  bindParam(this, "gain", m_gain);
  bindParam(this, "decay", m_decay);
  bindParam(this, "size", m_size);
  bindParam(this, "alpha_mode", m_alpha_mode);
  bindParam(this, "alpha_rendering", m_alpha_rendering, false,
            true);  // obsolete

  m_alpha_mode->addItem(Light, "Light");
  m_alpha_mode->addItem(LightAndSource, "Light and Source");

  m_gamma->setValueRange(0.1, 5.0);
  m_gammaAdjust->setValueRange(-5., 5.);
  m_gain_adjust->setValueRange(-1.0, 1.0);
  m_gain->setValueRange(0.1, 10.0);
  m_decay->setValueRange(0, 4);
  m_size->setValueRange(0.1, 1024.0);

  m_size->setMeasureName("fxLength");

  enableComputeInFloat(true);

  // Version 1 : gaussian filter applied with standard deviation 0
  // Version 2 : standard deviation = blurRadius * 0.3
  // Version 3: Gamma is computed by rs.m_colorSpaceGamma + gammaAdjust
  setFxVersion(3);
}
//------------------------------------------------

double Iwa_BloomFx::getSizePixelAmount(const double val, const TAffine affine) {
  /*--- Convert to vector --- */
  TPointD vect;
  vect.x = val;
  vect.y = 0.0;
  /*--- Apply geometrical transformation ---*/
  // For the following lines I referred to lines 586-592 of
  // sources/stdfx/motionblurfx.cpp
  TAffine aff(affine);
  aff.a13 = aff.a23 = 0; /* ignore translation */
  vect              = aff * vect;
  /*--- return the length of the vector ---*/
  return sqrt(vect.x * vect.x + vect.y * vect.y);
}
//------------------------------------------------

template <typename RASTER, typename PIXEL>
void Iwa_BloomFx::setSourceTileToMat(const RASTER ras, BloomImage &imgMat,
                                     const double gamma) {
  double maxi = static_cast<double>(PIXEL::maxChannelValue);  // 255or65535or1.0
  for (int j = 0; j < ras->getLy(); j++) {
    const PIXEL *pix = ras->pixels(j);
    float *mat_p = imgMat.row(j);
    for (int i = 0; i < ras->getLx(); i++, pix++, mat_p += 3) {
      double pix_a = static_cast<double>(pix->m) / maxi;
      if (pix_a <= 0.0) {
        mat_p[0] = mat_p[1] = mat_p[2] = 0.f;
        continue;
      }
      double bgra[3];
      if (areAlmostEqual(gamma, 1.0)) {
        bgra[0] = static_cast<double>(pix->b) / maxi;
        bgra[1] = static_cast<double>(pix->g) / maxi;
        bgra[2] = static_cast<double>(pix->r) / maxi;
      } else {
        bgra[0] = static_cast<double>(pix->b) / maxi;
        bgra[1] = static_cast<double>(pix->g) / maxi;
        bgra[2] = static_cast<double>(pix->r) / maxi;
        for (int c = 0; c < 3; c++) {
          // assuming that the source image is premultiplied
          bgra[c] = to_linear_color_space(bgra[c] / pix_a, 1.0, gamma) * pix_a;
        }
      }
      for (int c = 0; c < 3; c++) mat_p[c] = (float)bgra[c];
    }
  }
}
//------------------------------------------------
template <typename RASTER, typename PIXEL>
void Iwa_BloomFx::setMatToOutput(const RASTER ras, const RASTER srcRas,
                                 const BloomImage &imgMat, const double gamma,
                                 const double gain, const AlphaMode alphaMode,
                                 const int margin) {
  double maxi = static_cast<double>(PIXEL::maxChannelValue);  // 255or65535
  for (int j = 0; j < ras->getLy(); j++) {
    const float *mat_p = imgMat.row(j + margin) + margin * 3;
    PIXEL *pix             = ras->pixels(j);
    PIXEL *srcPix          = srcRas->pixels(j + margin) + margin;

    for (int i = 0; i < ras->getLx(); i++, pix++, srcPix++, mat_p += 3) {
      double nonlinear_b, nonlinear_g, nonlinear_r;
      if (areAlmostEqual(gamma, 1.)) {
        nonlinear_b = (double)mat_p[0] * gain;
        nonlinear_g = (double)mat_p[1] * gain;
        nonlinear_r = (double)mat_p[2] * gain;
      } else {
        nonlinear_b =
            to_nonlinear_color_space((double)mat_p[0] * gain, 1.0, gamma);
        nonlinear_g =
            to_nonlinear_color_space((double)mat_p[1] * gain, 1.0, gamma);
        nonlinear_r =
            to_nonlinear_color_space((double)mat_p[2] * gain, 1.0, gamma);
      }

      nonlinear_b = clamp(nonlinear_b, 0.0, 1.0);
      nonlinear_g = clamp(nonlinear_g, 0.0, 1.0);
      nonlinear_r = clamp(nonlinear_r, 0.0, 1.0);

      pix->r = (typename PIXEL::Channel)(nonlinear_r * (maxi + 0.999999));
      pix->g = (typename PIXEL::Channel)(nonlinear_g * (maxi + 0.999999));
      pix->b = (typename PIXEL::Channel)(nonlinear_b * (maxi + 0.999999));
      if (alphaMode == NoAlpha)
        pix->m = (typename PIXEL::Channel)(PIXEL::maxChannelValue);
      else {
        double chan_a =
            std::max(std::max(nonlinear_b, nonlinear_g), nonlinear_r);
        if (alphaMode == Light)
          pix->m = (typename PIXEL::Channel)(chan_a * (maxi + 0.999999));
        else  // alphaMode == LightAndSource
          pix->m = std::max(
              (typename PIXEL::Channel)(chan_a * (maxi + 0.999999)), srcPix->m);
      }
    }
  }
}

template <>
void Iwa_BloomFx::setMatToOutput<TRasterFP, TPixelF>(
    const TRasterFP ras, const TRasterFP srcRas, const BloomImage &imgMat,
    const double gamma, const double gain, const AlphaMode alphaMode,
    const int margin) {
  for (int j = 0; j < ras->getLy(); j++) {
    const float *mat_p = imgMat.row(j + margin) + margin * 3;
    TPixelF *pix           = ras->pixels(j);
    TPixelF *srcPix        = srcRas->pixels(j + margin) + margin;

    for (int i = 0; i < ras->getLx(); i++, pix++, srcPix++, mat_p += 3) {
      if (areAlmostEqual(gamma, 1.)) {
        pix->b = mat_p[0] * (float)gain;
        pix->g = mat_p[1] * (float)gain;
        pix->r = mat_p[2] * (float)gain;
      } else {
        pix->b = to_nonlinear_color_space(mat_p[0] * (float)gain, 1.f,
                                          (float)gamma);
        pix->g = to_nonlinear_color_space(mat_p[1] * (float)gain, 1.f,
                                          (float)gamma);
        pix->r = to_nonlinear_color_space(mat_p[2] * (float)gain, 1.f,
                                          (float)gamma);
      }

      if (alphaMode == NoAlpha)
        pix->m = 1.f;
      else {
        float chan_a = std::max(std::max(pix->b, pix->g), pix->r);
        if (alphaMode == Light)
          pix->m = chan_a;
        else  // alphaMode == LightAndSource
          pix->m = std::max(chan_a, srcPix->m);
      }
    }
  }
}

//------------------------------------------------

double Iwa_BloomFx::computeAutoGain(const BloomImage &imgMat, const int margin,
                                    const int lx, const int ly) {
  double maxChanelValue = 0.0;
  for (int j = 0; j < ly; j++) {
    const float *mat_p = imgMat.row(j + margin) + margin * 3;
    for (int i = 0; i < lx * 3; i++)
      maxChanelValue = std::max(maxChanelValue, (double)mat_p[i]);
  }

  if (maxChanelValue == 0.0) return 1.0;

  return 1.0 / maxChanelValue;
}

//------------------------------------------------

void Iwa_BloomFx::doCompute(TTile &tile, double frame,
                            const TRenderSettings &settings) {
  // If the source is not connected, then do nothing
  if (!m_source.isConnected()) {
    tile.getRaster()->clear();
    return;
  }
  // obtain parameters
  double gamma;
  if (getFxVersion() <= 2)
    gamma = m_gamma->getValue(frame);
  else
    gamma = std::max(
        1., settings.m_colorSpaceGamma + m_gammaAdjust->getValue(frame));
  double adjustGamma = gamma;
  if (tile.getRaster()->isLinear()) gamma /= settings.m_colorSpaceGamma;

  bool autoGain = m_auto_gain->getValue();
  double gainAdjust =
      (autoGain) ? std::pow(10.0, m_gain_adjust->getValue(frame)) : 1.0;
  double gain    = (autoGain) ? 1.0 : m_gain->getValue(frame);
  int blurRadius = (int)std::round(m_decay->getValue(frame));
  double size = getSizePixelAmount(m_size->getValue(frame), settings.m_affine);
  AlphaMode alphaMode = (AlphaMode)m_alpha_mode->getValue();

  int margin = static_cast<int>(std::ceil(size));
  TRectD _rect(tile.m_pos, TDimensionD(tile.getRaster()->getLx(),
                                       tile.getRaster()->getLy()));
  _rect = _rect.enlarge(static_cast<double>(margin));
  TDimensionI dimSrc(static_cast<int>(_rect.getLx() + 0.5),
                     static_cast<int>(_rect.getLy() + 0.5));

  // obtain the source tile
  TTile sourceTile;
  m_source->allocateAndCompute(sourceTile, _rect.getP00(), dimSrc,
                               tile.getRaster(), frame, settings);

  // set the source image to the bloom buffer, converting to linear color space
  BloomImage imgMat(dimSrc.lx, dimSrc.ly);
  TRaster32P ras32 = tile.getRaster();
  TRaster64P ras64 = tile.getRaster();
  TRasterFP rasF   = tile.getRaster();
  if (ras32)
    setSourceTileToMat<TRaster32P, TPixel32>(sourceTile.getRaster(), imgMat,
                                             gamma);
  else if (ras64)
    setSourceTileToMat<TRaster64P, TPixel64>(sourceTile.getRaster(), imgMat,
                                             gamma);
  else if (rasF)
    setSourceTileToMat<TRasterFP, TPixelF>(sourceTile.getRaster(), imgMat,
                                           gamma);

  double sdRatio = (getFxVersion() == 1) ? 0.0 : 0.3;
  igs::bloom_blur::bloom(imgMat, size, blurRadius, sdRatio);

  if (autoGain) {
    gain = to_linear_color_space(gainAdjust, 1.0, adjustGamma) *
           computeAutoGain(imgMat, margin, tile.getRaster()->getLx(),
                           tile.getRaster()->getLy());
  }

  // set the result to the tile, converting to rgb channel values
  if (ras32)
    setMatToOutput<TRaster32P, TPixel32>(tile.getRaster(),
                                         sourceTile.getRaster(), imgMat, gamma,
                                         gain, alphaMode, margin);
  else if (ras64)
    setMatToOutput<TRaster64P, TPixel64>(tile.getRaster(),
                                         sourceTile.getRaster(), imgMat, gamma,
                                         gain, alphaMode, margin);
  else if (rasF)
    setMatToOutput<TRasterFP, TPixelF>(tile.getRaster(), sourceTile.getRaster(),
                                       imgMat, gamma, gain, alphaMode, margin);
}
//------------------------------------------------

bool Iwa_BloomFx::doGetBBox(double frame, TRectD &bBox,
                            const TRenderSettings &info) {
  if (!m_source.isConnected()) {
    bBox = TRectD();
    return false;
  }
  bool ret   = m_source->doGetBBox(frame, bBox, info);
  int margin = static_cast<int>(
      std::ceil(getSizePixelAmount(m_size->getValue(frame), info.m_affine)));
  if (margin > 0) {
    bBox = bBox.enlarge(static_cast<double>(margin));
  }
  return ret;
}
//------------------------------------------------

bool Iwa_BloomFx::canHandle(const TRenderSettings &info, double frame) {
  return false;
}
//------------------------------------------------

void Iwa_BloomFx::getParamUIs(TParamUIConcept *&concepts, int &length) {
  concepts = new TParamUIConcept[length = 1];

  concepts[0].m_type  = TParamUIConcept::RADIUS;
  concepts[0].m_label = "Size";
  concepts[0].m_params.push_back(m_size);
}
//------------------------------------------------
// This will be called in TFx::loadData when obsolete "alpha rendering" value is
// loaded
void Iwa_BloomFx::onObsoleteParamLoaded(const std::string &paramName) {
  if (paramName != "alpha_rendering") return;

  // this condition is to prevent overwriting the alpha mode parameter
  // when both "alpha rendering" and "alpha mode" are saved in the scene
  // due to the previous bug
  if (m_alpha_mode->getValue() != NoAlpha) return;

  if (m_alpha_rendering->getValue())
    m_alpha_mode->setValue(LightAndSource);
  else
    m_alpha_mode->setValue(NoAlpha);
}
//------------------------------------------------

void Iwa_BloomFx::onFxVersionSet() {
  bool useGamma = getFxVersion() <= 2;
  if (getFxVersion() == 2) {
    // Automatically update version
    if (m_gamma->getKeyframeCount() == 0 &&
        areAlmostEqual(m_gamma->getDefaultValue(), 2.2)) {
      useGamma = false;
      setFxVersion(3);
    }
  }
  getParams()->getParamVar("gamma")->setIsHidden(!useGamma);
  getParams()->getParamVar("gammaAdjust")->setIsHidden(useGamma);
}

//------------------------------------------------

bool Iwa_BloomFx::toBeComputedInLinearColorSpace(bool settingsIsLinear,
                                                 bool tileIsLinear) const {
  // made this effect to compute always in nonlinear
  return false;
  // return tileIsLinear;
}

//------------------------------------------------
FX_PLUGIN_IDENTIFIER(Iwa_BloomFx, "iwa_BloomFx")