#pragma once

// Le GPS partage l'alimentation de la radio et n'est pas utilisé : on l'endort par sa liaison série.
namespace gps {

// Tâche de quelques secondes ; le résultat est dans le journal.
void sleepAsync();
// À appeler de temps en temps : le L76K ne dort que 18 h au plus par commande.
void keepAsleep();

}  // namespace gps
