

#include "toonzqt/dvmimedata.h"

#include <QStringList>

//=============================================================================
// DvMimedata
//-----------------------------------------------------------------------------

DvMimeData::DvMimeData() {}

//-----------------------------------------------------------------------------

DvMimeData::~DvMimeData() {}

//=============================================================================
// cloneData
//-----------------------------------------------------------------------------

QMimeData *cloneData(const QMimeData *data) {
  // The clipboard may hold no data at all (mimeData() returns null).
  if (!data) return new QMimeData();

  const DvMimeData *dvData = dynamic_cast<const DvMimeData *>(data);
  if (dvData) return dvData->clone();

  // Keep every format: copying only the first one lost, e.g., the plain text
  // or URL part of external clipboard contents.
  QMimeData *newData = new QMimeData();
  for (const QString &format : data->formats()) {
    if (format.isEmpty()) continue;
    QByteArray byteArray = data->data(format);
    if (!byteArray.isEmpty()) newData->setData(format, byteArray);
  }
  return newData;
}
