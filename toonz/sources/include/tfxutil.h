#pragma once

#ifndef TFXUTIL_INCLUDED
#define TFXUTIL_INCLUDED

#include "tfx.h"

class TImage;

namespace TFxUtil {

DVAPI void setParam(const TFxP &fx, std::string paramName, double value);
DVAPI void setParam(const TFxP &fx, std::string paramName,
                    const TPixel32 &value);

DVAPI TFxP makeColorCard(const TPixel32 &color);

DVAPI TFxP makeCheckboard();
DVAPI TFxP makeCheckboard(const TPixel32 &c0, const TPixel32 &c1,
                          double squareSize);

/*--
 * Darken composite display of nodes connected to the Xsheet node according to
 * the Preference option
 * --*/
DVAPI TFxP makeDarken(const TFxP &dn, const TFxP &up);

DVAPI TFxP makeOver(const TFxP &dn, const TFxP &up);
DVAPI TFxP makeAffine(const TFxP &arg, const TAffine &aff);

DVAPI TFxP makeColumnColorFilter(const TFxP &arg, const TPixel32 &colorScale);

DVAPI TFxP makeRadialGradient(/*TPixel32 color*/);

enum { NO_KEYFRAMES = 0, ALL_KEYFRAMES = 1, SOME_KEYFRAMES = -1 };

DVAPI void deleteKeyframes(const TFxP &fx, int frame);

DVAPI void setKeyframe(const TFxP &dstFx, int dstFrame, const TFxP &srcFx,
                       int srcFrame, bool changedOnly = false);
}  // namespace TFxUtil

#endif
