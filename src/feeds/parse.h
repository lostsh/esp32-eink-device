#pragma once
#include "byte_source.h"
#include "model.h"

// Analyse au fil de l'eau : aucune réponse n'est chargée en entier. Chaque fonction
// renvoie faux, sans modifier sa sortie, si la réponse est illisible ou vide.
namespace feeds {

bool parsePlace(ByteSource &in, Weather &out);    // géocodage Open-Meteo : nom et coordonnées
bool parseWeather(ByteSource &in, Weather &out);  // garde la ville et les coordonnées
bool parseCertFr(ByteSource &in, Section &out);
bool parseExploited(ByteSource &in, Section &out);
bool parseLobsters(ByteSource &in, Section &out);
bool parseLinuxFr(ByteSource &in, Section &out);

// Cache local.
std::string serialize(const Dashboard &d);
bool deserialize(ByteSource &in, Dashboard &out);

// « Pluie probable de 15 h à 18 h », ou « Pas de pluie prévue ».
std::string rainSummary(const Weather &w);

}  // namespace feeds
