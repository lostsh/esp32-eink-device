#pragma once
#include <SPI.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// Bus partagé par la SD et le SX1262. SPIClass sérialise déjà chaque transaction ;
// ce verrou protège les séquences (une commande radio complète, un accès fichier).
// Règle : le tenir le temps d'un bloc, jamais d'un fichier entier, sinon la radio
// rate des paquets.
namespace spi_bus {

void begin();

class Lock {
 public:
  Lock();
  ~Lock();
  Lock(const Lock &) = delete;
  Lock &operator=(const Lock &) = delete;
};

// Sans attente : vrai si le bus était libre. Il le reste jusqu'à la destruction.
class TryLock {
 public:
  TryLock();
  ~TryLock();
  TryLock(const TryLock &) = delete;
  TryLock &operator=(const TryLock &) = delete;
  explicit operator bool() const { return held_; }

 private:
  const bool held_;
};

}  // namespace spi_bus
