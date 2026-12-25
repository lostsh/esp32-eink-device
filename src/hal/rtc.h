#pragma once
// Heure de l'appareil : la PCF8563 garde l'heure UTC carte éteinte (pile de secours),
// l'heure système en est déduite. Fuseau : Europe/Paris.
#include <time.h>

namespace rtc {

constexpr char kTimezone[] = "CET-1CEST,M3.5.0,M10.5.0/3";

// Règle l'heure système si la puce donne une heure crédible.
void begin();
// Heure locale. Faux tant qu'aucune source fiable n'a donné l'heure.
bool now(tm *local);
// Réglage à la main, en heure locale. Faux si la date est refusée.
bool set(tm local);
// Après une synchro NTP : l'heure système est juste, on la recopie dans la puce.
void save();
// L'oscillateur interne dérive en veille : à appeler de temps en temps pour se recaler sur le quartz.
void resync();

}  // namespace rtc
