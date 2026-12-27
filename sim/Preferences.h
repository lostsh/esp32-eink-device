// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Settings kept in memory, for src/hal/gps_service.cpp.
#include <map>
#include <string>

class Preferences {
 public:
  bool begin(const char *) { return true; }
  bool getBool(const char *key, bool missing) { return get(key, missing); }
  int getUChar(const char *key, int missing) { return get(key, missing); }
  void putBool(const char *key, bool v) { values_[key] = v; }
  void putUChar(const char *key, int v) { values_[key] = v; }
  uint32_t getUInt(const char *key, uint32_t fallback) { return values_.count(key) ? values_[key] : fallback; }
  void putUInt(const char *key, uint32_t v) { values_[key] = v; }
  bool isKey(const char *key) { return texts_.count(key); }
  std::string getString(const char *key, const char *) { return texts_[key]; }
  void putString(const char *key, const char *v) { texts_[key] = v; }

 private:
  int get(const char *key, int missing) const { return values_.count(key) ? values_.at(key) : missing; }
  std::map<std::string, int> values_;
  std::map<std::string, std::string> texts_;
};
