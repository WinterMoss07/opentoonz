

// TnzLib includes
#include "toonz/stage.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/imagemanager.h"
#include "imagebuilders.h"

#include "toonz/stageplayer.h"
#include "toonz/tstageobjecttree.h"

#include "tpalette.h"

#include <QMutex>
#include <map>

using namespace Stage;

//*****************************************************************************************
//    Stage::Player  implementation
//*****************************************************************************************

double Player::m_onionSkinFrontSize   = 0;
double Player::m_onionSkinBackSize    = 0;
double Player::m_firstFrontOnionSkin  = 0;
double Player::m_firstBackOnionSkin   = 0;
double Player::m_lastBackVisibleSkin  = 0;
bool Player::m_isShiftAndTraceEnabled = false;

//-----------------------------------------------------------------------------

Stage::Player::Player()
    : m_placement()
    , m_dpiAff()
    , m_z(0)
    , m_onionSkinDistance(c_noOnionSkin)
    , m_ancestorColumnIndex(-1)
    , m_isCurrentColumn(false)
    , m_isCurrentXsheetLevel(false)
    , m_isEditingLevel(false)
    , m_isVisibleinOSM(false)
    , m_sl()
    , m_xsh()
    , m_column(-1)
    , m_frame(0)
    , m_isPlaying(false)
    , m_opacity(255)
    , m_bingoOrder(0) {}

//-----------------------------------------------------------------------------

TImageP Stage::Player::image() const {
  if (!m_sl) return TImageP();

  std::string id = m_sl->getImageId(m_fid);
  int slType     = m_sl->getType();
  ImageLoader::BuildExtData extData(m_sl, m_fid);

  bool rasterized = false;
  if (slType == PLI_XSHLEVEL && TXshSimpleLevel::m_rasterizePli) {
    if (!(m_isCurrentColumn && m_isCurrentXsheetLevel)) {
      id         = id + "_rasterized";
      rasterized = true;
    }
    if (m_xsh)
      extData.m_cameraDPI =
          m_xsh->getStageObjectTree()->getCurrentCamera()->getDpi();
  }  // use cameraDpi to rasterize vector

  if (TXshSimpleLevel::m_fillFullColorRaster &&
      (slType == OVL_XSHLEVEL || slType == TZI_XSHLEVEL))
    id = id + "_filled";

  // A rasterized vector image bakes the palette colors in. With an animated
  // palette the cached raster only matches the frame it was built at, so
  // rebuild it, at the player's frame, when that frame changes.
  TPalette *palette = rasterized ? m_sl->getPalette() : nullptr;
  if (palette && palette->isAnimated()) {
    static QMutex mutex;
    static std::map<std::string, int> builtFrames;
    QMutexLocker locker(&mutex);

    auto it      = builtFrames.find(id);
    bool rebuild = (it == builtFrames.end() || it->second != m_frame);
    builtFrames[id] = m_frame;

    int oldFrame = palette->getFrame();
    palette->setFrame(m_frame);
    TImageP img  = ImageManager::instance()->getImage(
        id, rebuild ? ImageManager::forceRebuild : ImageManager::none,
        &extData);
    palette->setFrame(oldFrame);
    return img;
  }

  return ImageManager::instance()->getImage(id, ImageManager::none, &extData);
}

//-----------------------------------------------------------------------------

