#pragma once
#include <stddef.h>
#include <stdint.h>

// MeshCore ne s'en sert que pour des fonctions jamais appelées ici.
class Stream {
 public:
  virtual ~Stream() = default;
  virtual size_t readBytes(uint8_t *, size_t) { return 0; }
  virtual size_t write(const uint8_t *, size_t) { return 0; }
  virtual size_t print(const char *) { return 0; }
  virtual size_t print(char) { return 0; }
  virtual size_t println() { return 0; }
};
