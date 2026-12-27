// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "database.h"

#include <string.h>

#include <algorithm>
#include <new>

#include "hal/storage.h"

namespace map {

static constexpr int kMemory = 1024 * 1024;
static constexpr int kMaxSteps = 300000, kStepsPerCheck = 1000;  // of the SQLite machine, per query
static constexpr int kMaxReads = 600;                            // about 2 s with the card of the board
// Nested queries are compiled recursively, and loopTask has 16 KB of stack: 6 KB here, before the last level.
static constexpr int kMaxStack = 1536 * sizeof(void *);
static constexpr int kMaxViews = 5;  // their columns are looked up before that check
static const char *const kTooComplex = "This map is too complex: prepare it with make_map.py";

static std::unique_ptr<uint64_t[]> memory;
static int users = 0;
static int stepsLeft = 0, readsLeft = 0;
static const char *stackTop = nullptr;

static int checkStack(void *, int, const char *, const char *, const char *, const char *) {
  return stackTop - static_cast<const char *>(__builtin_frame_address(0)) > kMaxStack ? SQLITE_DENY : SQLITE_OK;
}

static void allowWork() {
  stepsLeft = kMaxSteps;
  readsLeft = kMaxReads;
  stackTop = static_cast<const char *>(__builtin_frame_address(0));
}

namespace {

struct SdFile {
  sqlite3_file base;  // first: SQLite only knows this part
  storage::File *file;
};

storage::File &fileOf(sqlite3_file *f) { return *reinterpret_cast<SdFile *>(f)->file; }

int closeFile(sqlite3_file *f) {
  delete &fileOf(f);
  return SQLITE_OK;
}

int readFile(sqlite3_file *f, void *out, int size, sqlite3_int64 offset) {
  storage::File &file = fileOf(f);
  auto *bytes = static_cast<uint8_t *>(out);
  if (--readsLeft < 0) return SQLITE_INTERRUPT;
  const size_t inside = offset < file.size() ? std::min<sqlite3_int64>(size, file.size() - offset) : 0;
  if (inside && (!file.seek(offset) || file.read(bytes, inside) != inside)) return SQLITE_IOERR_READ;
  // "Written with a WAL": the log was checked when opening, there is nothing left in it.
  if (offset == 0 && inside >= 20 && bytes[18] == 2 && bytes[19] == 2) bytes[18] = bytes[19] = 1;
  if (inside == static_cast<size_t>(size)) return SQLITE_OK;
  memset(bytes + inside, 0, size - inside);
  return SQLITE_IOERR_SHORT_READ;
}

int fileSize(sqlite3_file *f, sqlite3_int64 *size) {
  *size = fileOf(f).size();
  return SQLITE_OK;
}

const sqlite3_io_methods kMethods = {
    1,
    closeFile,
    readFile,
    [](sqlite3_file *, const void *, int, sqlite3_int64) { return SQLITE_READONLY; },
    [](sqlite3_file *, sqlite3_int64) { return SQLITE_READONLY; },
    [](sqlite3_file *, int) { return SQLITE_OK; },
    fileSize,
    [](sqlite3_file *, int) { return SQLITE_OK; },
    [](sqlite3_file *, int) { return SQLITE_OK; },
    [](sqlite3_file *, int *locked) {
      *locked = 0;
      return SQLITE_OK;
    },
    [](sqlite3_file *, int, void *) { return SQLITE_NOTFOUND; },
    [](sqlite3_file *) { return 512; },
    [](sqlite3_file *) { return SQLITE_IOCAP_IMMUTABLE; },  // no lock, and the cache stays valid between two queries
};

int openFile(sqlite3_vfs *, const char *path, sqlite3_file *f, int flags, int *outFlags) {
  f->pMethods = nullptr;
  if (!path || !(flags & SQLITE_OPEN_MAIN_DB)) return SQLITE_CANTOPEN;
  std::unique_ptr<storage::File> file = storage::open(path);
  if (!file) return SQLITE_CANTOPEN;
  reinterpret_cast<SdFile *>(f)->file = file.release();
  f->pMethods = &kMethods;
  if (outFlags) *outFlags = SQLITE_OPEN_READONLY | SQLITE_OPEN_MAIN_DB;
  return SQLITE_OK;
}

sqlite3_vfs sdCard = {
    1,
    sizeof(SdFile),
    255,
    nullptr,
    "sd",
    nullptr,
    openFile,
    [](sqlite3_vfs *, const char *, int) { return SQLITE_READONLY; },
    [](sqlite3_vfs *, const char *, int, int *found) {
      *found = 0;
      return SQLITE_OK;
    },
    [](sqlite3_vfs *, const char *path, int size, char *out) {
      sqlite3_snprintf(size, out, "%s", path);
      return SQLITE_OK;
    },
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    [](sqlite3_vfs *, int size, char *out) {  // only used for temporary names, and by random() in a view
      memset(out, 0, size);
      return size;
    },
    [](sqlite3_vfs *, int) { return 0; },
    [](sqlite3_vfs *, double *day) {
      *day = 2460000;
      return SQLITE_OK;
    },
    [](sqlite3_vfs *, int, char *) { return 0; },
};

}  // namespace
}  // namespace map

extern "C" int sqlite3_os_init() { return sqlite3_vfs_register(&map::sdCard, 1); }
extern "C" int sqlite3_os_end() { return SQLITE_OK; }

namespace map {

static bool begin() {
  if (users == 0) {
    // One block rather than hundreds of small ones: those would go to the internal RAM.
    memory.reset(new (std::nothrow) uint64_t[kMemory / 8]);
    if (!memory) return false;
    if (sqlite3_config(SQLITE_CONFIG_HEAP, memory.get(), kMemory, 64) != SQLITE_OK ||
        sqlite3_initialize() != SQLITE_OK) {
      sqlite3_shutdown();
      memory.reset();
      return false;
    }
  }
  users++;
  return true;
}

static void end() {
  if (--users > 0) return;
  sqlite3_shutdown();
  memory.reset();
}

static bool hasContent(const std::string &path) {
  const std::unique_ptr<storage::File> file = storage::open(path);
  return file && file->size() > 0;
}

std::unique_ptr<Database> Database::open(const std::string &path, const char **error) {
  if (hasContent(path + "-journal") || hasContent(path + "-wal")) {
    *error = "This map was copied while it was being written: finish it on the PC, then copy it again";
    return nullptr;
  }
  if (!begin()) {
    *error = kNoMemory;
    return nullptr;
  }
  std::unique_ptr<Database> database(new Database);
  sqlite3 *&db = database->db_;
  allowWork();
  if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
    sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
    sqlite3_set_authorizer(db, checkStack, nullptr);  // called for each SELECT inside another
    sqlite3_progress_handler(
        db, kStepsPerCheck, [](void *) { return (stepsLeft -= kStepsPerCheck) < 0 ? 1 : 0; }, nullptr);
    Query views(*database, "SELECT count(*) FROM sqlite_schema WHERE type = 'view'");
    views.start();
    if (views.row() && views.integer(0) <= kMaxViews) return database;
    if (!views.failed() && views.valid()) {
      *error = kTooComplex;
      return nullptr;
    }
  }
  *error = database->error();
  return nullptr;
}

Database::~Database() {
  sqlite3_close(db_);
  end();
}

const char *Database::error() const {
  switch (sqlite3_errcode(db_)) {
    case SQLITE_CANTOPEN:
    case SQLITE_IOERR:
      return "The map cannot be read: check the SD card";
    case SQLITE_NOMEM:
      return kNoMemory;
    case SQLITE_AUTH:
      return kTooComplex;
    case SQLITE_INTERRUPT:
      return "This map is too slow to read: prepare it with make_map.py";
    default:
      return "This file is damaged or is not a map";
  }
}

Query::Query(Database &db, const char *sql) {
  allowWork();
  sqlite3_prepare_v3(db.db_, sql, -1, SQLITE_PREPARE_PERSISTENT, &statement_, nullptr);
}

void Query::start(std::initializer_list<int> values) {
  allowWork();
  sqlite3_reset(statement_);
  int index = 1;
  for (int value : values) sqlite3_bind_int(statement_, index++, value);
}

bool Query::row() {
  const int result = statement_ ? sqlite3_step(statement_) : SQLITE_ERROR;
  failed_ = result != SQLITE_ROW && result != SQLITE_DONE;
  return result == SQLITE_ROW;
}

std::string Query::text(int column, size_t maxSize) const {
  const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(statement_, column));
  if (!text) return "";
  size_t size = strnlen(text, maxSize + 1);
  if (size > maxSize)
    for (size = maxSize; size > 0 && (text[size] & 0xC0) == 0x80;) size--;
  return std::string(text, size);
}

const uint8_t *Query::blob(int column, size_t *size) const {
  const auto *data = static_cast<const uint8_t *>(sqlite3_column_blob(statement_, column));
  *size = data ? sqlite3_column_bytes(statement_, column) : 0;
  return data;
}

}  // namespace map
