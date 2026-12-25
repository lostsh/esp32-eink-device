#pragma once

// Le GPS partage l'alimentation de la radio et n'est pas utilisé. Le MIA-M10Q s'endort par sa liaison
// série ; le L76K ne le peut pas, seule la coupure de la radio l'éteint (spi_bus.h).
namespace gps {

// Tâche de quelques secondes ; le résultat est dans le journal.
void sleepAsync();

}  // namespace gps
