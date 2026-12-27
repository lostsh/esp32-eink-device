// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// SQLite file of the SD card, read-only. The file is not trusted: every query has a limit of work, and all the
// memory of SQLite is one block, allocated while at least one database is open.
#include <sqlite3.h>
#include <stdint.h>

#include <initializer_list>
#include <memory>
#include <string>

namespace map {

constexpr const char *kNoMemory = "Not enough memory to open the map";

class Database {
 public:
  // nullptr if the file cannot be used: `error` then says why.
  static std::unique_ptr<Database> open(const std::string &path, const char **error);
  ~Database();
  Database(const Database &) = delete;
  Database &operator=(const Database &) = delete;

  // Words for the user about the last failure.
  const char *error() const;

 private:
  friend class Query;
  Database() = default;
  sqlite3 *db_ = nullptr;
};

class Query {
 public:
  Query(Database &db, const char *sql);
  ~Query() { sqlite3_finalize(statement_); }
  Query(const Query &) = delete;
  Query &operator=(const Query &) = delete;

  bool valid() const { return statement_ != nullptr; }  // false: no such table, for instance
  void start(std::initializer_list<int> values = {});   // from the beginning, with these values for ?1, ?2…
  bool row();                                           // next one; false at the end or on error
  bool failed() const { return failed_; }
  void stop() { sqlite3_reset(statement_); }  // the values are no longer valid

  int integer(int column) const { return sqlite3_column_int(statement_, column); }
  double number(int column) const { return sqlite3_column_double(statement_, column); }
  std::string text(int column, size_t maxSize) const;  // cut between two characters
  const uint8_t *blob(int column, size_t *size) const;

 private:
  sqlite3_stmt *statement_ = nullptr;
  bool failed_ = false;
};

}  // namespace map
