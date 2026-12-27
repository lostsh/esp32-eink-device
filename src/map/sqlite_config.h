// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Included by sqlite3.c only (scripts/sqlite_options.py): SQLite reduced to what database.cpp needs, reading a file
// of the SD card with a fixed amount of memory.
#pragma once

// The assert() of the ESP-IDF still evaluates its argument when it is disabled, and those of SQLite do not compile
// without SQLITE_DEBUG. The header is only read once.
#include <assert.h>
#ifdef ESP_PLATFORM
#undef assert
#define assert(condition) ((void)0)
#endif

// No system: database.cpp reads the card.
#define SQLITE_OS_OTHER 1
#define SQLITE_THREADSAFE 0

// All the memory comes from the block given by database.cpp.
#define SQLITE_ZERO_MALLOC 1
#define SQLITE_ENABLE_MEMSYS5 1
#define SQLITE_TEMP_STORE 3
#define SQLITE_MAX_MMAP_SIZE 0
#define SQLITE_DEFAULT_LOOKASIDE 0, 0
#define SQLITE_DEFAULT_MEMSTATUS 0
#define SQLITE_SMALL_STACK 1
#define SQLITE_DEFAULT_CACHE_SIZE -256
#define SQLITE_TRUSTED_SCHEMA 0
#define SQLITE_DQS 0
#define SQLITE_UNTESTABLE 1
#define SQLITE_ENABLE_OVERSIZE_CELL_CHECK 1

// The files are not trusted: their views and indexes contain SQL.
#define SQLITE_MAX_LENGTH 262144
#define SQLITE_MAX_SQL_LENGTH 8192
#define SQLITE_MAX_COLUMN 64
#define SQLITE_MAX_EXPR_DEPTH 30
#define SQLITE_MAX_PARSER_DEPTH 100
#define SQLITE_MAX_COMPOUND_SELECT 8
#define SQLITE_MAX_VDBE_OP 10000
#define SQLITE_MAX_FUNCTION_ARG 8
#define SQLITE_MAX_LIKE_PATTERN_LENGTH 64
#define SQLITE_MAX_VARIABLE_NUMBER 8
#define SQLITE_MAX_TRIGGER_DEPTH 1
#define SQLITE_MAX_SCHEMA 100
#define SQLITE_MAX_CTES 8
#define SQLITE_MAX_ATTACHED 0
#define SQLITE_MAX_WORKER_THREADS 0

// Only the omissions that do not need another grammar than that of the published sqlite3.c.
#define SQLITE_OMIT_AUTOINIT 1
#define SQLITE_OMIT_AUTOVACUUM 1
#define SQLITE_OMIT_COMPILEOPTION_DIAGS 1
#define SQLITE_OMIT_COMPLETE 1
#define SQLITE_OMIT_DATETIME_FUNCS 1
#define SQLITE_OMIT_DECLTYPE 1
#define SQLITE_OMIT_DEPRECATED 1
#define SQLITE_OMIT_DESERIALIZE 1
#define SQLITE_OMIT_GET_TABLE 1
#define SQLITE_OMIT_INCRBLOB 1
#define SQLITE_OMIT_INTEGRITY_CHECK 1
#define SQLITE_OMIT_JSON 1
#define SQLITE_OMIT_LOAD_EXTENSION 1
#define SQLITE_OMIT_SHARED_CACHE 1
#define SQLITE_OMIT_TCL_VARIABLE 1
#define SQLITE_OMIT_TRACE 1
#define SQLITE_OMIT_UTF16 1
#define SQLITE_OMIT_WAL 1
