#pragma once
#include <stdint.h>

#include <string>
#include <vector>

namespace feeds {

// Dates au format AAAAMMJJ ; 0 si inconnue.
struct Item {
  std::string title;
  std::string meta;
  std::string url;
  int date = 0;
};

struct Section {
  std::vector<Item> items;
  bool stale = false;  // la dernière synchro a échoué, contenu d'une synchro précédente
};

struct Hour {
  float temperature = 0;
  float rainMm = 0;
  int rainChance = 0;
};

struct Weather {
  std::string query;  // ville demandée, à laquelle correspondent les coordonnées
  std::string city;   // nom officiel
  float latitude = 0, longitude = 0;
  int date = 0;
  int code = -1;  // code météo OMM, -1 si pas de données
  float low = 0, high = 0, wind = 0;
  std::string sunrise, sunset;
  Hour hours[24];
  bool stale = false;
};

struct Dashboard {
  Weather weather;
  Section alerts;     // CERT-FR
  Section exploited;  // CIRCL Vulnerability-Lookup
  Section lobsters;
  Section linuxfr;
  std::string syncedAt;
};

}  // namespace feeds
