#pragma once
#include <stddef.h>

namespace feeds {

// Flux d'octets lu une seule fois : réponse HTTP sur la carte, fichier dans le simulateur.
// Les deux méthodes sont celles qu'attend ArduinoJson.
class ByteSource {
 public:
  virtual ~ByteSource() = default;
  virtual int read() = 0;  // -1 à la fin
  size_t readBytes(char *buffer, size_t length) {
    size_t n = 0;
    for (int c; n < length && (c = read()) >= 0; n++) buffer[n] = static_cast<char>(c);
    return n;
  }
};

}  // namespace feeds
