// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "seal.h"

#include <Utils.h>
#include <string.h>

namespace messaging {

static constexpr size_t kSealSize = 8;

std::string seal(uint32_t kind, const std::string &body) {
  std::string out(reinterpret_cast<const char *>(&kind), sizeof kind);
  out += body;
  uint8_t digest[kSealSize];
  mesh::Utils::sha256(digest, sizeof digest, reinterpret_cast<const uint8_t *>(out.data()), out.size());
  out.append(reinterpret_cast<const char *>(digest), sizeof digest);
  return out;
}

bool unseal(uint32_t kind, const std::string &data, const char **body, size_t *size) {
  if (data.size() < sizeof kind + kSealSize || memcmp(data.data(), &kind, sizeof kind) != 0) return false;
  const size_t signedSize = data.size() - kSealSize;
  uint8_t digest[kSealSize];
  mesh::Utils::sha256(digest, sizeof digest, reinterpret_cast<const uint8_t *>(data.data()), signedSize);
  if (memcmp(digest, data.data() + signedSize, sizeof digest) != 0) return false;
  *body = data.data() + sizeof kind;
  *size = signedSize - sizeof kind;
  return true;
}

}  // namespace messaging
