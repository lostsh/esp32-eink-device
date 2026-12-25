#pragma once
#include "model.h"

// Synchronisation en tâche de fond : Wi-Fi allumé, sources lues, cache écrit, Wi-Fi coupé.
namespace feeds {

enum class SyncState : uint8_t { Idle, Running, Failed };

struct Snapshot {
  Dashboard data;
  SyncState state = SyncState::Idle;
  std::string message;  // cause de l'échec, vide sinon
};

void begin();  // recharge le cache
void sync();   // sans effet si une synchro est déjà en cours
bool syncDue();
uint32_t revision();  // change dès que snapshot() change
Snapshot snapshot();

}  // namespace feeds
