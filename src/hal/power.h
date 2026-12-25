#pragma once
#include <atomic>

namespace power {

inline std::atomic<int> holds{0};

// Tant qu'un Hold existe, le processeur ne s'endort pas. Pour les tâches de fond
// (synchro, écriture SD, émission radio). Une app utilise plutôt App::busy().
class Hold {
 public:
  Hold() { holds++; }
  ~Hold() { holds--; }
  Hold(const Hold &) = delete;
  Hold &operator=(const Hold &) = delete;
};

}  // namespace power
