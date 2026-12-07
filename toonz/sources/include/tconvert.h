#pragma once

#ifndef TCONVERT_INCLUDED
#define TCONVERT_INCLUDED

#include "tcommon.h"
class TFilePath;

//
// Nota: il file tconvert.cpp esiste gia' in rop.
// l'implementazione di queste funzioni si trova in tstring.cpp
//

#undef DVAPI
#ifdef TNZCORE_EXPORTS  // TNZCORE_DLL
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif

DVAPI bool isInt(std::string s);
DVAPI bool isDouble(std::string s);

DVAPI std::string to_string(double v, int prec);
DVAPI std::string to_string(const std::wstring& s);
DVAPI std::string to_string(const TFilePath &fp);
DVAPI std::string to_string(void *p);

DVAPI bool isInt(std::wstring s);
DVAPI bool isDouble(std::wstring s);

DVAPI std::wstring to_wstring(const std::string& s);

inline bool fromStr(int& v, const std::string& s) {
  if (isInt(s)) {
    v = std::stoi(s);
    return true;
  } else
    return false;
}

inline bool fromStr(double& v, const std::string& s) {
  if (isDouble(s)) {
    v = std::stod(s);
    return true;
  } else
    return false;
}

inline bool fromStr(std::string &out, std::string s) {
  out = std::move(s);
  return true;
}

DVAPI std::string toUpper(const std::string& a);
DVAPI std::string toLower(const std::string& a);

DVAPI std::wstring toUpper(const std::wstring& a);
DVAPI std::wstring toLower(const std::wstring& a);

#ifndef TNZCORE_LIGHT
#include <QString>
#include <utility>

inline bool fromStr(int& v, const QString& s) {
  bool ret;
  v = s.toInt(&ret);
  return ret;
}

inline bool fromStr(double& v, const QString& s) {
  bool ret;
  v = s.toDouble(&ret);
  return ret;
}

#endif

#endif
