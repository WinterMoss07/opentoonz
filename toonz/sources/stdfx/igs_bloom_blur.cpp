#include "igs_bloom_blur.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

struct Tap {
  int index;
  double weight;
};

void areaTaps(int srcSize, int dstSize, std::vector<std::vector<Tap>> &taps) {
  double scale = (double)srcSize / dstSize;
  taps.assign(dstSize, std::vector<Tap>());
  for (int d = 0; d < dstSize; d++) {
    double fs1       = d * scale;
    double fs2       = fs1 + scale;
    double cellWidth = std::min(scale, srcSize - fs1);
    int s1           = (int)std::ceil(fs1);
    int s2           = (int)std::floor(fs2);
    s2               = std::min(s2, srcSize - 1);
    s1               = std::min(s1, s2);
    if (s1 - fs1 > 1e-3)
      taps[d].push_back({s1 - 1, (s1 - fs1) / cellWidth});
    for (int s = s1; s < s2; s++) taps[d].push_back({s, 1.0 / cellWidth});
    if (fs2 - s2 > 1e-3)
      taps[d].push_back(
          {s2, std::min(std::min(fs2 - s2, 1.0), cellWidth) / cellWidth});
  }
}

void linearTaps(int srcSize, int dstSize, std::vector<int> &index,
                std::vector<double> &frac) {
  double scale = (double)srcSize / dstSize;
  index.resize(dstSize);
  frac.resize(dstSize);
  for (int d = 0; d < dstSize; d++) {
    double f = (d + 0.5) * scale - 0.5;
    int s    = (int)std::floor(f);
    f -= s;
    if (s < 0) f = 0, s = 0;
    if (s >= srcSize - 1) f = 0, s = srcSize - 1;
    index[d] = s;
    frac[d]  = f;
  }
}

int reflect101(int p, int len) {
  if (len == 1) return 0;
  while (p < 0 || p >= len) p = (p < 0) ? -p : 2 * len - p - 2;
  return p;
}

void gaussianKernel(int n, double sigma, std::vector<double> &kernel) {
  static const double smallKernels[5][9] = {
      {1.0},
      {0.25, 0.5, 0.25},
      {0.0625, 0.25, 0.375, 0.25, 0.0625},
      {0.03125, 0.109375, 0.21875, 0.28125, 0.21875, 0.109375, 0.03125},
      {0.015625, 0.05078125, 0.1171875, 0.19921875, 0.234375, 0.19921875,
       0.1171875, 0.05078125, 0.015625}};
  bool fixed = n % 2 == 1 && n <= 9 && sigma <= 0;
  if (sigma <= 0) sigma = ((n - 1) * 0.5 - 1) * 0.3 + 0.8;
  double scale2 = -0.5 / (sigma * sigma);
  kernel.resize(n);
  double sum = 0.0;
  for (int i = 0; i < n; i++) {
    double x  = i - (n - 1) * 0.5;
    kernel[i] = fixed ? smallKernels[n >> 1][i] : std::exp(scale2 * x * x);
    sum += kernel[i];
  }
  for (double &k : kernel) k /= sum;
}

const int INTER_BITS = 5, INTER_TAB_SIZE = 1 << INTER_BITS;
const int AB_BITS = 10, AB_SCALE = 1 << AB_BITS;

int roundToInt(double v) { return (int)std::lrint(v); }

void warpAffine(const igs::bloom_blur::image &src, igs::bloom_blur::image &dst,
                const double m[6]) {
  double det = m[0] * m[4] - m[1] * m[3];
  det        = det != 0.0 ? 1.0 / det : 0.0;
  double i0 = m[4] * det, i1 = -m[1] * det, i3 = -m[3] * det, i4 = m[0] * det;
  double i2 = -i0 * m[2] - i1 * m[5];
  double i5 = -i3 * m[2] - i4 * m[5];

  std::vector<int> adelta(dst.width), bdelta(dst.width);
  for (int x = 0; x < dst.width; x++) {
    adelta[x] = roundToInt(i0 * x * AB_SCALE);
    bdelta[x] = roundToInt(i3 * x * AB_SCALE);
  }
  const int roundDelta = AB_SCALE / INTER_TAB_SIZE / 2;

  for (int y = 0; y < dst.height; y++) {
    int x0     = roundToInt((i1 * y + i2) * AB_SCALE) + roundDelta;
    int y0     = roundToInt((i4 * y + i5) * AB_SCALE) + roundDelta;
    float *out = dst.row(y);
    for (int x = 0; x < dst.width; x++, out += 3) {
      int X = (x0 + adelta[x]) >> (AB_BITS - INTER_BITS);
      int Y = (y0 + bdelta[x]) >> (AB_BITS - INTER_BITS);
      int sx = X >> INTER_BITS, sy = Y >> INTER_BITS;
      float fx = (float)(X & (INTER_TAB_SIZE - 1)) / INTER_TAB_SIZE;
      float fy = (float)(Y & (INTER_TAB_SIZE - 1)) / INTER_TAB_SIZE;
      float w[4] = {(1.f - fy) * (1.f - fx), (1.f - fy) * fx, fy * (1.f - fx),
                    fy * fx};
      float acc[3] = {0.f, 0.f, 0.f};
      for (int k = 0; k < 4; k++) {
        int px = sx + (k & 1), py = sy + (k >> 1);
        if (px < 0 || px >= src.width || py < 0 || py >= src.height) continue;
        const float *p = src.row(py) + px * 3;
        for (int c = 0; c < 3; c++) acc[c] += p[c] * w[k];
      }
      for (int c = 0; c < 3; c++) out[c] = acc[c];
    }
  }
}

void rotationMatrix(float cx, float cy, double angle, double m[6]) {
  angle *= 3.14159265358979323846 / 180.0;
  double alpha = std::cos(angle), beta = std::sin(angle);
  m[0] = alpha;
  m[1] = beta;
  m[2] = (1 - alpha) * cx - beta * cy;
  m[3] = -beta;
  m[4] = alpha;
  m[5] = beta * cx + (1 - alpha) * cy;
}

}  // namespace

namespace igs {
namespace bloom_blur {

void resize_area(const image &src, image &dst) {
  if (src.width == dst.width && src.height == dst.height) {
    dst.data = src.data;
    return;
  }
  std::vector<std::vector<Tap>> xTaps, yTaps;
  areaTaps(src.width, dst.width, xTaps);
  areaTaps(src.height, dst.height, yTaps);
  std::vector<double> rowSum((size_t)dst.width * 3);
  for (int dy = 0; dy < dst.height; dy++) {
    std::fill(rowSum.begin(), rowSum.end(), 0.0);
    for (const Tap &ty : yTaps[dy]) {
      const float *s = src.row(ty.index);
      double *r      = rowSum.data();
      for (int dx = 0; dx < dst.width; dx++, r += 3)
        for (const Tap &tx : xTaps[dx]) {
          double w       = ty.weight * tx.weight;
          const float *p = s + tx.index * 3;
          r[0] += w * p[0];
          r[1] += w * p[1];
          r[2] += w * p[2];
        }
    }
    float *d = dst.row(dy);
    for (size_t i = 0; i < rowSum.size(); i++) d[i] = (float)rowSum[i];
  }
}

void resize_linear(const image &src, image &dst) {
  if (src.width == dst.width && src.height == dst.height) {
    dst.data = src.data;
    return;
  }
  std::vector<int> xi, yi;
  std::vector<double> xf, yf;
  linearTaps(src.width, dst.width, xi, xf);
  linearTaps(src.height, dst.height, yi, yf);
  for (int dy = 0; dy < dst.height; dy++) {
    int y0 = yi[dy], y1 = std::min(y0 + 1, src.height - 1);
    double fy = yf[dy];
    const float *r0 = src.row(y0), *r1 = src.row(y1);
    float *d        = dst.row(dy);
    for (int dx = 0; dx < dst.width; dx++, d += 3) {
      int x0 = xi[dx] * 3, x1 = std::min(xi[dx] + 1, src.width - 1) * 3;
      double fx = xf[dx];
      for (int c = 0; c < 3; c++) {
        double a = (1.0 - fx) * r0[x0 + c] + fx * r0[x1 + c];
        double b = (1.0 - fx) * r1[x0 + c] + fx * r1[x1 + c];
        d[c]     = (float)((1.0 - fy) * a + fy * b);
      }
    }
  }
}

void gaussian_blur(const image &src, image &dst, int radius, double sigma) {
  dst = image(src.width, src.height);
  if (radius <= 0) {
    dst.data = src.data;
    return;
  }
  std::vector<double> kernel;
  gaussianKernel(2 * radius + 1, sigma, kernel);

  image tmp(src.width, src.height);
  std::vector<int> xIndex(src.width + 2 * radius);
  for (int i = 0; i < (int)xIndex.size(); i++)
    xIndex[i] = reflect101(i - radius, src.width) * 3;
  for (int y = 0; y < src.height; y++) {
    const float *s = src.row(y);
    float *t       = tmp.row(y);
    for (int x = 0; x < src.width; x++, t += 3) {
      double acc[3] = {0.0, 0.0, 0.0};
      for (int k = 0; k <= 2 * radius; k++) {
        const float *p = s + xIndex[x + k];
        acc[0] += kernel[k] * p[0];
        acc[1] += kernel[k] * p[1];
        acc[2] += kernel[k] * p[2];
      }
      for (int c = 0; c < 3; c++) t[c] = (float)acc[c];
    }
  }

  std::vector<double> acc((size_t)src.width * 3);
  for (int y = 0; y < src.height; y++) {
    std::fill(acc.begin(), acc.end(), 0.0);
    for (int k = 0; k <= 2 * radius; k++) {
      const float *t = tmp.row(reflect101(y + k - radius, src.height));
      for (size_t i = 0; i < acc.size(); i++) acc[i] += kernel[k] * t[i];
    }
    float *d = dst.row(y);
    for (size_t i = 0; i < acc.size(); i++) d[i] = (float)acc[i];
  }
}

void blur_by_rotate(image &img) {
  int size = (int)std::ceil(
      std::sqrt((double)(img.width * img.width + img.height * img.height)));
  int width  = ((size - img.width) % 2 == 0) ? size : size + 1;
  int height = ((size - img.height) % 2 == 0) ? size : size + 1;

  double m[6];
  rotationMatrix((float)((img.width - 1) / 2.0), (float)((img.height - 1) / 2.0),
                 45.0, m);
  m[2] += (width - img.width) / 2.0;
  m[5] += (height - img.height) / 2.0;
  image tmp(width, height);
  warpAffine(img, tmp, m);

  rotationMatrix((float)((width - 1) / 2.0), (float)((height - 1) / 2.0), -45.0,
                 m);
  m[2] += (img.width - width) / 2.0;
  m[5] += (img.height - height) / 2.0;
  warpAffine(tmp, img, m);
}

void bloom(image &img, double size, int blurRadius, double sdRatio) {
  double blurScale  = 1.0 + (double)blurRadius;
  double noBlurSize = size / (blurScale * 1.5);
  int level         = 1;
  double powerOf2   = 1.0;
  while (powerOf2 < noBlurSize) {
    level++;
    powerOf2 *= 2;
  }

  std::vector<std::pair<int, int>> sizes;
  double filterSize = noBlurSize;
  for (int lvl = 0; lvl < level - 1; lvl++) {
    sizes.insert(sizes.begin(),
                 std::make_pair((int)std::ceil(img.width / filterSize),
                                (int)std::ceil(img.height / filterSize)));
    filterSize *= 0.5;
  }
  sizes.insert(sizes.begin(), std::make_pair(img.width, img.height));

  double ratio          = powerOf2 / noBlurSize;
  double intensityAll   = powerOf2 / (powerOf2 * 2.0 - 1.0);
  double intensityFront = 1.0 - (1.0 - intensityAll) * ratio;
  double sigma          = blurRadius * sdRatio;

  std::vector<image> dst(level);
  int i;
  for (i = 0; i < level;) {
    if (i) {
      image tmp(sizes[i].first, sizes[i].second);
      resize_area(img, tmp);
      img = std::move(tmp);
    }
    gaussian_blur(img, dst[i], blurRadius, sigma);
    ++i;
  }
  for (--i; i > 0; --i) {
    image tmp(dst[i - 1].width, dst[i - 1].height);
    resize_linear(dst[i], tmp);
    blur_by_rotate(tmp);
    if (i > 1) {
      std::vector<float> &d = dst[i - 1].data;
      for (size_t k = 0; k < d.size(); k++) d[k] += tmp.data[k];
    } else {
      img = image(dst[0].width, dst[0].height);
      for (size_t k = 0; k < img.data.size(); k++)
        img.data[k] = (float)(dst[0].data[k] * intensityFront +
                              tmp.data[k] * intensityAll);
    }
  }
}

}  // namespace bloom_blur
}  // namespace igs
