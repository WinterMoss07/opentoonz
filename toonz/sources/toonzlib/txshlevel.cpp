

#include <utility>

#include "toonz/txshlevel.h"
#include "toonz/txshleveltypes.h"

//-----------------------------------------------------------------------------

TXshLevel::TXshLevel(ClassCode code, std::wstring name)
    : TSmartObject(code)
    , m_name(std::move(name))
    , m_type(UNKNOWN_XSHLEVEL)
    , m_scene(0) {
  updateShortName();
}

//-----------------------------------------------------------------------------

TXshLevel::~TXshLevel() {}

//-----------------------------------------------------------------------------

void TXshLevel::setScene(ToonzScene *scene) { m_scene = scene; }

//-----------------------------------------------------------------------------

void TXshLevel::setName(std::wstring name) {
  m_name = std::move(name);
  updateShortName();
}

//-----------------------------------------------------------------------------

void TXshLevel::updateShortName() {
  if (m_name.size() < 5)
    m_shortName = m_name;
  else
    m_shortName = m_name.substr(0, 4) + L"~";
}
