#pragma once

#ifndef igs_bloom_blur_h
#define igs_bloom_blur_h

#include <vector>

namespace igs {
namespace bloom_blur {

class image {
public:
  int width = 0, height = 0;
  std::vector<float> data;

  image() {}
  image(int w, int h) : width(w), height(h), data((size_t)w * h * 3, 0.f) {}

  float *row(int y) { return &data[(size_t)y * width * 3]; }
  const float *row(int y) const { return &data[(size_t)y * width * 3]; }
};

void resize_area(const image &src, image &dst);
void resize_linear(const image &src, image &dst);
void gaussian_blur(const image &src, image &dst, int radius, double sigma);
void blur_by_rotate(image &img);
void bloom(image &img, double size, int blurRadius, double sdRatio);

}  // namespace bloom_blur
}  // namespace igs

#endif
