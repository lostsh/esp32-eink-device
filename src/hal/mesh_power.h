#pragma once
#include <stdint.h>

// Millisecondes avant que la messagerie ait besoin du processeur : 0 si elle travaille,
// UINT32_MAX si seul un paquet radio peut la réveiller. À relire juste avant de s'endormir :
// un paquet déjà arrivé relance aussi la tâche mesh, dont l'interruption a pu être perdue
// pendant la veille. L'attente peut finir par une écriture : appeler messaging::update().
uint32_t meshIdleMs();
