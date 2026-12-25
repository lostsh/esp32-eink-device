#pragma once
// Messagerie MeshCore vue par les apps. Sur la carte : src/hal/mesh_service.cpp ; sur PC :
// sim/mesh_sim.cpp. Les deux s'appuient sur Node (node.h), qui contient tout le protocole.
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace messaging {

constexpr size_t kNameSize = 32;   // zéro final compris, limite du protocole
constexpr size_t kTextSize = 161;  // idem

using Id = uint64_t;  // conversation : un canal ou un contact

enum class Consent : uint8_t { Unasked, Refused, Granted };  // droit d'émettre
enum class State : uint8_t { Received, Pending, Sent, Delivered, Failed };
enum class Result : uint8_t { Ok, NoRadio, Forbidden, AirtimeSpent, TooSoon, TooLong, Unknown, Full };

struct Conversation {
  Id id;
  bool channel;
  char key[5];          // début de la clé publique, distingue deux homonymes ; vide pour un canal
  uint16_t unread;
  uint32_t at;          // heure du dernier message, 0 si inconnue ou s'il n'y en a pas
  char name[kNameSize];
  char preview[72];     // début du dernier message, vide s'il n'y en a pas
};

struct Message {
  uint32_t id;
  State state;
  uint32_t at;             // 0 si l'heure était inconnue
  char author[kNameSize];  // canaux seulement ; annoncé par l'expéditeur, invérifiable
  char text[kTextSize];
};

struct Status {
  bool radio;
  Consent consent;
  int powerDbm;
  uint32_t airtimeMs;       // émis depuis une heure
  uint32_t airtimeLimitMs;  // maximum légal sur une heure
  int contacts;
  char name[kNameSize];
  char key[17];             // début de la clé publique, en hexadécimal
};

void begin();
// À appeler dans loop() : c'est là que les fichiers sont écrits. Une écriture en flash fige les
// deux cœurs, elle gâcherait un rafraîchissement e-ink mené au même moment par une autre tâche.
void update();
void flush();  // écrit tout de suite ce qui attend, avant une extinction

uint32_t revision();  // change dès qu'un message, un contact, un canal ou un réglage change
int unread();         // total des non-lus ; très léger

Status status();
std::vector<Conversation> conversations();  // canaux et contacts, activité récente d'abord
std::vector<Message> messages(Id conversation);  // du plus ancien au plus récent
void markRead(Id conversation);

size_t maxText(Id conversation);  // en octets UTF-8
Result send(Id conversation, const char *text);
Result retry(uint32_t message);  // un message en échec
Result announce();
Result joinChannel(const char *name);  // canal ouvert « #nom »
void forget(Id conversation);          // supprime le contact ou le canal, et ses messages

bool setName(const char *name);  // faux si vide
void setTransmit(bool allowed);
void setPower(int dbm);

const char *describe(Result result);

}  // namespace messaging
