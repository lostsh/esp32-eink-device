#pragma once
// Le nœud MeshCore de l'appareil : protocole, contacts, historique, limites d'émission.
// Aucun matériel ici, ce qui permet de relier deux nœuds dans un test sur PC. Rien n'est
// protégé contre les accès simultanés : c'est le rôle du service.
#include <helpers/BaseChatMesh.h>
#include <helpers/SimpleMeshTables.h>

#include <string>

#include "radio_plan.h"
#include "service.h"

namespace messaging {

// Temps d'émission sur l'heure écoulée, minute par minute.
class Airtime {
 public:
  void add(uint32_t now, uint32_t ms);
  uint32_t used(uint32_t now);

 private:
  void advance(uint32_t now);
  uint32_t minutes_[61] = {};  // la minute en cours et les 60 précédentes
  uint32_t start_ = 0;         // début de la minute en cours
  int index_ = 0;
};

// Seul chemin vers l'émetteur. Refuse d'émettre sans accord ou au-delà du temps légal.
class Gate : public mesh::Radio {
 public:
  Gate(mesh::Radio &radio, mesh::MillisecondClock &clock) : radio_(radio), clock_(clock) {}

  bool allowed = false;
  bool sending() const { return sending_; }
  uint32_t used() { return airtime_.used(clock_.getMillis()); }
  void charge(uint32_t ms) { airtime_.add(clock_.getMillis(), ms); }

  void begin() override { radio_.begin(); }
  int recvRaw(uint8_t *bytes, int size) override { return radio_.recvRaw(bytes, size); }
  uint32_t getEstAirtimeFor(int length) override { return airtimeMs(length); }
  float packetScore(float, int) override { return 1; }
  bool startSendRaw(const uint8_t *bytes, int length) override;
  bool isSendComplete() override { return radio_.isSendComplete(); }
  void onSendFinished() override;
  bool isInRecvMode() const override { return !sending_; }
  bool isReceiving() override { return radio_.isReceiving(); }
  float getLastRSSI() const override { return radio_.getLastRSSI(); }
  float getLastSNR() const override { return radio_.getLastSNR(); }

 private:
  mesh::Radio &radio_;
  mesh::MillisecondClock &clock_;
  Airtime airtime_;
  bool sending_ = false;
};

// Réserve fixe de paquets, et files d'attente.
class PacketPool : public mesh::PacketManager {
 public:
  explicit PacketPool(Gate &gate) : gate_(gate) {}
  uint32_t nextDue(uint32_t now) const;  // ms avant le prochain paquet à traiter, UINT32_MAX si aucun
  void dropOutbound();

  mesh::Packet *allocNew() override;
  void free(mesh::Packet *packet) override;
  void queueOutbound(mesh::Packet *packet, uint8_t priority, uint32_t due) override;
  mesh::Packet *getNextOutbound(uint32_t now) override { return take(Out, now); }
  int getOutboundCount(uint32_t now) const override;
  int getOutboundTotal() const override { return count(Out); }
  int getFreeCount() const override { return count(Free); }
  mesh::Packet *getOutboundByIdx(int) override { return nullptr; }  // jamais appelées par le cœur
  mesh::Packet *removeOutboundByIdx(int) override { return nullptr; }
  void queueInbound(mesh::Packet *packet, uint32_t due) override;
  mesh::Packet *getNextInbound(uint32_t now) override { return take(In, now); }

 private:
  enum Use : uint8_t { Free, Held, Out, In };
  struct Slot {
    mesh::Packet packet;
    Use use = Free;
    uint8_t priority = 0;
    uint32_t due = 0;
  };
  Slot *slotOf(mesh::Packet *packet);
  mesh::Packet *take(Use use, uint32_t now);
  int count(Use use) const;

  Gate &gate_;
  Slot slots_[16];
};

// Heure système, ou à défaut une heure plausible qui ne recule jamais : les autres nœuds
// ignorent une annonce plus ancienne que la précédente.
class Clock : public mesh::RTCClock {
 public:
  Clock(uint32_t (*wall)(), mesh::MillisecondClock &millis) : wall_(wall), millis_(millis) {}
  uint32_t wall() const;  // 0 si l'heure est inconnue
  uint32_t getCurrentTime() override;
  void setCurrentTime(uint32_t) override {}  // l'heure système appartient au reste du firmware
  void setFloor(uint32_t time) { floor_ = time; }

 private:
  uint32_t (*wall_)();
  mesh::MillisecondClock &millis_;
  uint32_t floor_ = 0;
};

class Node : private BaseChatMesh {
 public:
  Node(mesh::Radio &radio, mesh::MillisecondClock &millis, mesh::RNG &rng, uint32_t (*wall)());

  // Une fois l'identité et les fichiers chargés.
  void begin();
  void loop();
  bool sending() const { return gate_.sending(); }
  // Émission en cours, à venir, ou réponse attendue.
  bool busy();
  // Attente possible avant le prochain loop(), UINT32_MAX si seul un paquet reçu compte.
  uint32_t waitMs();

  // --- Sauvegarde : chaque bloc est opaque, un bloc abîmé est refusé en entier. ---
  void createIdentity(mesh::RNG &entropy);
  std::string saveIdentity();
  bool loadIdentity(const std::string &data);
  std::string saveSettings() const;
  bool loadSettings(const std::string &data);
  std::string saveContacts();
  bool loadContacts(const std::string &data);
  std::string saveHistory() const;
  bool loadHistory(const std::string &data);
  bool settingsDirty = false, contactsDirty = false, historyDirty = false;
  // Temps d'émission à retrouver après un redémarrage.
  uint32_t airtimeUsed() { return gate_.used(); }
  void restoreAirtime(uint32_t ms) { gate_.charge(ms); }

  // --- Voir service.h ---
  uint32_t revision() const { return revision_; }
  int unread() const { return unread_; }
  Status status();
  std::vector<Conversation> conversations();
  std::vector<Message> messages(Id conversation) const;
  void markRead(Id conversation);
  size_t maxText(Id conversation);
  Result send(Id conversation, const char *text);
  Result retry(uint32_t message);
  Result announce();
  Result joinChannel(const char *name);
  void forget(Id conversation);
  bool setName(const char *name);
  void setTransmit(bool allowed);
  void setPower(int dbm);
  int power() const { return settings_.power; }

 private:
  static constexpr int kHistory = 200;
  static constexpr int kAttempts = 3;

  struct Record {
    Id conversation;
    uint32_t id;
    uint32_t at;      // à notre horloge, 0 si inconnue
    uint32_t sentAt;  // à l'horloge de l'expéditeur : reconnaît un message déjà reçu
    State state;
    bool unread;
    char author[kNameSize];
    char text[kTextSize];
  };

  struct Settings {
    char name[kNameSize] = "";
    Consent consent = Consent::Unasked;
    uint8_t power = kDefaultPower;
  };

  // Message en cours d'envoi. Conservé après la fin : un accusé tardif reste reconnu.
  struct Flight {
    uint32_t message = 0;
    bool active = false;
    bool onAir = false;     // émis, accusé attendu
    int attempt = 0;
    uint32_t acks[kAttempts] = {};
    uint32_t ackTimeout = 0;
    unsigned long deadline = 0;
  };

  Id idOf(const ContactInfo &contact) const;
  Id idOf(const mesh::GroupChannel &channel) const;
  ContactInfo *findContact(Id id);
  int findChannel(Id id);
  int channelCount();
  Result ready();  // Ok si un message peut partir
  bool setChannelKey(int index, const char *name, const uint8_t key[16]);

  Record *findRecord(uint32_t id);
  Record &addRecord(Id conversation, const char *author, const char *text);
  void removeRecord(int index);
  void removeRecords(Id conversation);
  void receive(Id conversation, uint32_t sentAt, const char *author, const char *text);
  void historyChanged();

  void startNext();
  void launch(Record &record);
  void attemptFailed();
  void finish(State state);
  void sent(mesh::Packet *packet, bool ok);

  // --- MeshCore ---
  mesh::DispatcherAction onRecvPacket(mesh::Packet *packet) override;
  bool allowPacketForward(const mesh::Packet *) override { return false; }  // pas de répétition
  float getAirtimeBudgetFactor() const override { return kHourMs / kAirtimeLimitMs - 1; }
  int calcRxDelay(float, uint32_t) const override { return 0; }
  bool shouldAutoAddContactType(uint8_t type) const override { return type == ADV_TYPE_CHAT; }
  bool shouldOverwriteWhenFull() const override { return true; }
  void onContactOverwrite(const uint8_t *key) override;
  void onDiscoveredContact(ContactInfo &contact, bool, uint8_t, const uint8_t *) override;
  void onContactPathUpdated(const ContactInfo &) override { contactsDirty = true; }
  ContactInfo *processAck(const uint8_t *data) override;
  void onMessageRecv(const ContactInfo &contact, mesh::Packet *, uint32_t sentAt, const char *text) override;
  void onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *, uint32_t sentAt, const char *text) override;
  void logTx(mesh::Packet *packet, int) override { sent(packet, true); }
  void logTxFail(mesh::Packet *packet, int) override { sent(packet, false); }
  uint32_t calcFloodTimeoutMillisFor(uint32_t airtime) const override;
  uint32_t calcDirectTimeoutMillisFor(uint32_t airtime, uint8_t pathLength) const override;
  // Commandes à distance, télémétrie, salons : non pris en charge.
  void onCommandDataRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *) override {}
  void onCLICommandRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *, char *) override {}
  void onSignedMessageRecv(const ContactInfo &, mesh::Packet *, uint32_t, const uint8_t *, const char *) override {}
  uint8_t onContactRequest(const ContactInfo &, uint32_t, const uint8_t *, uint8_t, uint8_t *) override { return 0; }
  void onContactResponse(const ContactInfo &, const uint8_t *, uint8_t) override {}
  void onSendTimeout() override {}  // voir Flight

  mesh::MillisecondClock &millis_;
  Gate gate_;
  PacketPool pool_;
  SimpleMeshTables seen_;
  Clock clock_;
  Settings settings_;
  Flight flight_;
  Record history_[kHistory];
  int historyCount_ = 0;
  uint32_t lastId_ = 0;
  uint32_t revision_ = 1;
  int unread_ = 0;
  bool announced_ = false;
  unsigned long announcedAt_ = 0;
};

}  // namespace messaging
