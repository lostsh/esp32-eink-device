// Protocole : échanges chiffrés réels entre nœuds MeshCore, puis paquets hostiles.
#include "mesh_test.h"

#include <stdio.h>
#include <string.h>

#include <memory>

#include "mesh/text.h"
#include "mesh_sim.h"
#include "sim.h"

using namespace messaging;

static Message last(Device &d, Id conversation) {
  const std::vector<Message> all = d.node.messages(conversation);
  return all.empty() ? Message{} : all.back();
}

static uint32_t busiestHour(const Station &s) {
  uint32_t worst = 0;
  for (size_t i = 0; i < s.sentAt.size(); i++) {
    uint32_t sum = 0;
    for (size_t j = i; j < s.sentAt.size() && s.sentAt[j].first - s.sentAt[i].first < kHourMs; j++) sum += s.sentAt[j].second;
    worst = std::max(worst, sum);
  }
  return worst;
}

static void meet(Device &a, Device &b) {
  a.node.announce();
  ether.run(5000);
  b.node.announce();
  ether.run(5000);
}

static void testExchange() {
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob"), toAlice = conversationNamed(bob.node, "Alice");
  check(toBob && toAlice, "mesh : une annonce crée le contact des deux côtés");

  check(alice.node.send(toBob, "Salut, ça va ?") == Result::Ok, "mesh : message accepté");
  check(last(alice, toBob).state == State::Pending, "mesh : d'abord en attente");
  check(alice.node.busy(), "mesh : occupé tant que l'accusé manque");
  ether.run(1000);
  check(last(alice, toBob).state == State::Sent, "mesh : puis émis");
  ether.run(10000);
  check(last(alice, toBob).state == State::Delivered, "mesh : puis remis, sur accusé chiffré");
  check(!strcmp(last(bob, toAlice).text, "Salut, ça va ?") && bob.node.unread() == 1, "mesh : reçu, déchiffré, non lu");
  bob.node.markRead(toAlice);
  check(bob.node.unread() == 0, "mesh : marqué lu");
  ether.run(10000);
  check(!alice.node.busy() && alice.node.waitMs() == UINT32_MAX, "mesh : au repos, seul un paquet peut le réveiller");

  std::string longest;
  while (longest.size() + 2 <= bob.node.maxText(toAlice)) longest += "é";
  check(longest.size() == 160 && bob.node.send(toAlice, longest.c_str()) == Result::Ok, "mesh : 160 octets acceptés");
  check(bob.node.send(toAlice, (longest + "e").c_str()) == Result::TooLong, "mesh : 161 octets refusés");
  ether.run(20000);
  check(last(alice, toBob).text == longest && last(bob, toAlice).state == State::Delivered, "mesh : message le plus long remis");

  const Id publicId = conversationNamed(alice.node, "Public");
  std::string post(alice.node.maxText(publicId), 'x');
  alice.node.send(publicId, post.c_str());
  ether.run(20000);
  check(last(alice, publicId).state == State::Sent && last(bob, publicId).text == post &&
            !strcmp(last(bob, publicId).author, "Alice"),
        "mesh : canal Public, message le plus long, auteur affiché");

  alice.node.joinChannel("#Test");
  bob.node.joinChannel("test");
  const Id hashtag = conversationNamed(alice.node, "#test");
  uint8_t key[16];
  mesh::Utils::sha256(key, 16, reinterpret_cast<const uint8_t *>("#test"), 5);
  check(key[0] == 0x9c && key[15] == 0x3f, "mesh : clé de #test conforme à la documentation de MeshCore");
  alice.node.send(hashtag, "privé ? non");
  ether.run(10000);
  check(hashtag && !strcmp(last(bob, hashtag).text, "privé ? non"), "mesh : canal par mot-dièse");

  const std::string identity = bob.node.saveIdentity(), settings = bob.node.saveSettings(),
                    contacts = bob.node.saveContacts(), history = bob.node.saveHistory();
  auto copy = std::make_unique<Device>("", false);
  check(copy->node.loadIdentity(identity) && copy->node.loadSettings(settings) && copy->node.loadContacts(contacts) &&
            copy->node.loadHistory(history),
        "mesh : relecture après un redémarrage");
  copy->node.begin();
  check(!strcmp(copy->node.status().key, bob.node.status().key) && !strcmp(copy->node.status().name, "Bob") &&
            copy->node.status().consent == Consent::Granted && conversationNamed(copy->node, "Alice") == toAlice &&
            conversationNamed(copy->node, "#test") == hashtag && last(*copy, toAlice).text == longest,
        "mesh : identité, réglages, contacts, canaux et messages retrouvés");
  bool refused = true;
  for (size_t i = 0; i < history.size(); i += 97) {
    std::string damaged = history;
    damaged[i] ^= 0x20;
    refused &= !copy->node.loadHistory(damaged) && !copy->node.loadHistory(history.substr(0, i));
  }
  check(refused && !copy->node.loadContacts(history), "mesh : fichier abîmé, tronqué ou d'un autre type refusé");
}

static void testLoss() {
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob"), toAlice = conversationNamed(bob.node, "Alice");
  int muted = 1;
  ether.hears = [&](int from, int) { return from != 1 || muted-- <= 0; };  // premier accusé perdu
  alice.node.send(toBob, "Tu m'entends ?");
  ether.run(60000);
  check(last(alice, toBob).state == State::Delivered && bob.node.messages(toAlice).size() == 1,
        "mesh : accusé perdu, nouvel essai, pas de doublon");
  ether.hears = [](int, int) { return false; };
  const int before = ether.transmissions;
  alice.node.send(toBob, "Allô ?");
  ether.run(120000);
  check(last(alice, toBob).state == State::Failed && ether.transmissions == before + 3, "mesh : sans réponse, échec après trois essais");
  ether.hears = [](int, int) { return true; };
  check(alice.node.retry(last(alice, toBob).id) == Result::Ok, "mesh : un échec peut être renvoyé");
  ether.run(20000);
  check(last(alice, toBob).state == State::Delivered, "mesh : renvoi remis");

  // Un quart des paquets perdus.
  uint8_t dice;
  ether.hears = [&](int, int) { return alice.random(&dice, 1), dice >= 64; };
  int delivered = 0;
  const size_t seen = bob.node.messages(toAlice).size();
  for (int i = 0; i < 30; i++) {
    alice.node.send(toBob, ("n° " + std::to_string(i)).c_str());
    ether.run(60000);
    delivered += last(alice, toBob).state == State::Delivered;
  }
  printf("       25 %% de pertes : %d messages remis sur 30, %d reçus\n", delivered,
         static_cast<int>(bob.node.messages(toAlice).size() - seen));
  check(delivered >= 24, "mesh : tient avec un quart des paquets perdus");
  ether.hears = [](int, int) { return true; };
}

static void testRelay() {
  Device alice("Alice"), bob("Bob");
  Relay relay;
  ether.hears = [](int from, int to) { return from == 2 || to == 2; };  // Alice et Bob hors de portée
  alice.node.announce();
  ether.run(20000);
  bob.node.announce();
  ether.run(20000);
  const Id toBob = conversationNamed(alice.node, "Bob"), toAlice = conversationNamed(bob.node, "Alice");
  alice.node.send(toBob, "par le relais");
  ether.run(40000);
  check(last(alice, toBob).state == State::Delivered, "mesh : remis à travers un relais");
  size_t before = relay.sentAt.size();
  alice.node.send(toBob, "chemin direct");
  ether.run(40000);
  check(last(alice, toBob).state == State::Delivered && relay.sentAt.size() == before + 2,
        "mesh : chemin appris, un seul relais par sens");
  relay.mesh().forward = false;  // le relais disparaît, Alice et Bob se rapprochent
  ether.hears = [](int, int) { return true; };
  alice.node.send(toBob, "autre chemin");
  ether.run(90000);
  check(last(alice, toBob).state == State::Delivered && bob.node.messages(toAlice).size() == 3,
        "mesh : chemin périmé, le dernier essai repart en diffusion");
}

static void testLimits() {
  Device alice("Alice"), bob("Bob"), mute("Muet", false);
  Relay stranger;
  stranger.mesh().forward = false;
  meet(alice, bob);
  const Id publicId = conversationNamed(mute.node, "Public"), toBob = conversationNamed(alice.node, "Bob");
  check(mute.node.send(publicId, "x") == Result::Forbidden && mute.node.announce() == Result::Forbidden, "mesh : émission refusée sans accord");

  // Bob connaît Muet (qui a été autorisé un instant) et lui écrit.
  mute.node.setTransmit(true);
  mute.node.announce();
  ether.run(5000);
  mute.node.setTransmit(false);
  mute.sentAt.clear();
  bob.node.send(conversationNamed(bob.node, "Muet"), "accuse réception !");
  ether.run(60000);
  check(!strcmp(last(mute, conversationNamed(mute.node, "Bob")).text, "accuse réception !") && mute.sentAt.empty() && !mute.node.busy(),
        "mesh : sans accord, message lu mais aucun accusé");
  mute.node.setTransmit(true);
  ether.run(60000);
  check(mute.sentAt.empty(), "mesh : rien d'ancien ne part quand l'accord est donné");
  mute.node.setTransmit(false);

  check(alice.node.announce() == Result::Ok && alice.node.announce() == Result::TooSoon, "mesh : pas deux annonces dans la même minute");
  ether.run(5000);

  // Alice écrit sans arrêt : l'heure la plus chargée doit rester sous 10 %.
  const std::string text(alice.node.maxText(publicId), 'a');
  bool spent = false;
  for (int i = 0; i < 3 * 3600; i++) {
    spent |= alice.node.send(publicId, text.c_str()) == Result::AirtimeSpent;
    ether.run(1000);
  }
  printf("       heure la plus chargée : %u ms émises, limite %u\n", busiestHour(alice), kAirtimeLimitMs);
  check(spent && busiestHour(alice) <= kAirtimeLimitMs && busiestHour(alice) > kAirtimeLimitMs * 9 / 10,
        "mesh : 10 % du temps au plus, sur toute heure glissante");

  // Bob, bavard, fait accuser réception à Alice sans arrêt : il ne peut pas prendre tout son temps.
  ether.run(2 * kHourMs);
  alice.sentAt.clear();
  Device chatter("Bavard");
  chatter.node.announce();
  ether.run(5000);
  alice.node.announce();
  ether.run(5000);
  const Id toAlice = conversationNamed(chatter.node, "Alice");
  uint32_t acks = 0;
  for (int hour = 0; hour < 2; hour++) {
    for (int i = 0; i < 900; i++) {
      chatter.node.send(toAlice, std::to_string(i).c_str());
      ether.run(4000);
    }
  }
  acks = busiestHour(alice);
  printf("       accusés dans l'heure la plus chargée : %u ms\n", acks);
  check(acks <= kAirtimeLimitMs / 2 + 5000 && alice.node.send(toBob, "à moi") == Result::Ok, "mesh : les accusés laissent la moitié du temps à l'utilisateur");
  ether.run(5000);

  Airtime airtime;
  uint32_t clock = UINT32_MAX - 30 * 60 * 1000;  // le compteur repasse par zéro dans une demi-heure
  for (int i = 0; i < 60; i++) airtime.add(clock += 60000, 1000);
  check(airtime.used(clock) == 60000 && airtime.used(clock + 62 * 60000) == 0, "mesh : décompte juste quand millis() repasse par zéro");
}

static std::string raw(const mesh::Packet *packet) {
  uint8_t bytes[256];
  const int n = packet->writeTo(bytes);
  return std::string(reinterpret_cast<const char *>(bytes), n);
}

// Fait passer un paquet fabriqué, sans attendre sa durée d'émission.
static void inject(Device &to, Relay &from, mesh::Packet *packet) {
  packet->header |= ROUTE_TYPE_FLOOD;
  to.inbox.push(raw(packet));
  from.mesh().releasePacket(packet);
  ether.run(1);
}

static void testHostile() {
  Device alice("Alice"), bob("Bob");
  Relay evil;
  evil.mesh().forward = false;
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob"), publicId = conversationNamed(alice.node, "Public");
  alice.node.send(toBob, "à garder");
  ether.run(10000);

  char out[24];
  clean(out, sizeof out, "a\xFF\xFE\xC3(\xED\xA0\x80" "b\n\tc\xE2\x80\xAE" "d\xC0\x80\xE2\x82");
  check(!strcmp(out, "a?(?b  cd?"), "mesh : octets invalides, sauts de ligne et caractères invisibles neutralisés");
  clean(out, 6, "ééé");
  check(!strcmp(out, "éé"), "mesh : coupe entre deux caractères");

  mesh::GroupChannel channel = {};
  static const uint8_t kPublic[] = {0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a, 0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72};
  memcpy(channel.secret, kPublic, 16);
  mesh::Utils::sha256(channel.hash, 1, channel.secret, 16);
  const auto post = [&](uint32_t time, const std::string &text) {
    std::string data(reinterpret_cast<const char *>(&time), 4);
    data += '\0';
    data += text;
    inject(alice, evil, evil.mesh().createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel, reinterpret_cast<const uint8_t *>(data.data()), data.size()));
  };
  post(1, "\xFF\xFF: \xF0\x9F\x91\x8D ok\xFF");
  check(!strcmp(last(alice, publicId).author, "?") && !strcmp(last(alice, publicId).text, "\xF0\x9F\x91\x8D ok?"), "mesh : UTF-8 invalide nettoyé dans un canal");
  const size_t count = alice.node.messages(publicId).size();
  post(2, "");
  post(3, "x: \n\n\n");
  check(alice.node.messages(publicId).size() == count, "mesh : message vide ignoré");
  post(4, std::string(160, 'w'));
  check(strlen(last(alice, publicId).text) == 160, "mesh : texte sans auteur accepté");
  for (int i = 0; i < 1000; i++) post(100 + i, "Spam: " + std::to_string(i));
  check(alice.node.messages(toBob).size() == 1 && alice.node.messages(publicId).size() == 199, "mesh : 1000 messages sur Public n'effacent pas la conversation privée");

  for (int i = 0; i < 400; i++) {
    mesh::LocalIdentity fake(&evil);
    uint8_t data[MAX_ADVERT_DATA_SIZE];
    const std::string name = "Faux " + std::to_string(i) + "\xFF";
    inject(alice, evil, evil.mesh().createAdvert(fake, data, AdvertDataBuilder(ADV_TYPE_CHAT, name.c_str()).encodeTo(data)));
  }
  check(alice.node.status().contacts == 100 && conversationNamed(alice.node, "Bob") == toBob, "mesh : 400 faux contacts, au plus 100 gardés, dont ceux à qui on a écrit");
  mesh::LocalIdentity repeater(&evil);
  uint8_t data[MAX_ADVERT_DATA_SIZE];
  inject(alice, evil, evil.mesh().createAdvert(repeater, data, AdvertDataBuilder(ADV_TYPE_REPEATER, "Relais").encodeTo(data)));
  check(!conversationNamed(alice.node, "Relais"), "mesh : les relais n'encombrent pas les contacts");
  mesh::Packet *forged = evil.mesh().createAdvert(repeater, data, AdvertDataBuilder(ADV_TYPE_CHAT, "Usurpateur").encodeTo(data));
  forged->payload[40] ^= 1;
  inject(alice, evil, forged);
  check(!conversationNamed(alice.node, "Usurpateur"), "mesh : annonce à la signature fausse refusée");

  // Un contact connu envoie un chemin plus long que ses données.
  meet(alice, bob);
  {
    mesh::LocalIdentity cheat(&evil);
    inject(alice, evil, evil.mesh().createAdvert(cheat, data, AdvertDataBuilder(ADV_TYPE_CHAT, "Tricheur").encodeTo(data)));
    check(conversationNamed(alice.node, "Tricheur"), "mesh : tricheur ajouté");
    uint8_t secret[PUB_KEY_SIZE], key[PUB_KEY_SIZE];
    const std::string identity = alice.node.saveIdentity();
    mesh::LocalIdentity self;
    self.readFrom(reinterpret_cast<const uint8_t *>(identity.data()) + 4, PRV_KEY_SIZE);
    memcpy(key, self.pub_key, sizeof key);
    cheat.calcSharedSecret(secret, key);
    evil.mesh().self_id = cheat;
    for (int length = 1; length < 40; length++) {
      for (const uint8_t path : {0x3F, 0x40, 0x5F, 0x95, 0xC1, 0xFF}) {
        uint8_t body[64];
        evil.random(body, sizeof body);
        body[0] = path;
        mesh::Packet *packet = evil.mesh().createDatagram(PAYLOAD_TYPE_TXT_MSG, mesh::Identity(key), secret, body, length);
        packet->header = PAYLOAD_TYPE_PATH << PH_TYPE_SHIFT;
        inject(alice, evil, packet);
      }
    }
  }

  ether.run(60000);  // laisse partir les réponses au tricheur

  // Bruit, puis vrais paquets abîmés ou tronqués.
  mesh::Packet *model = evil.mesh().createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel, reinterpret_cast<const uint8_t *>("abcd\0x: y"), 9);
  model->header |= ROUTE_TYPE_FLOOD;
  const std::string valid = raw(model);
  evil.mesh().releasePacket(model);
  for (int i = 0; i < 200000; i++) {
    uint8_t dice[4];
    evil.random(dice, sizeof dice);
    std::string packet = valid;
    if (i % 2) {
      packet.resize(1 + dice[0] % 255);
      evil.random(reinterpret_cast<uint8_t *>(&packet[0]), packet.size());
    } else {
      packet[dice[0] % packet.size()] ^= dice[1];
      packet.resize(1 + dice[2] % packet.size());
    }
    alice.inbox.push(packet);
    ether.run(i % 50 == 0);
  }
  ether.run(60000);
  alice.sentAt.clear();
  check(alice.inbox.empty() && !alice.node.busy(), "mesh : 200 000 paquets aléatoires ou abîmés sans dégât");
  const size_t before = alice.node.messages(toBob).size();
  alice.node.send(toBob, "toujours là");
  ether.run(60000);
  check(alice.node.messages(toBob).size() == before + 1 && last(alice, toBob).state == State::Delivered, "mesh : fonctionne encore après");
}

static void testClock() {
  const uint32_t epoch = ether.epoch;
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const std::string identity = bob.node.saveIdentity(), contacts = bob.node.saveContacts();
  ether.epoch = 0;  // redémarrage de Bob, pile de l'horloge vide
  Device again("Bob");
  again.node.loadIdentity(identity);
  again.node.loadContacts(contacts);
  again.node.setName("Bob 2");
  again.node.begin();
  again.node.announce();
  ether.run(5000);
  check(conversationNamed(alice.node, "Bob 2"), "mesh : heure inconnue, l'annonce reste acceptée par les autres");
  again.node.send(conversationNamed(again.node, "Alice"), "quelle heure est-il ?");
  ether.run(5000);
  const Message m = last(again, conversationNamed(again.node, "Alice"));
  check(m.at == 0 && m.state == State::Delivered, "mesh : heure inconnue, message remis et non daté");
  ether.epoch = epoch;
}

// millis() est un compteur de 32 bits : une échéance vieille de 25 jours ne doit pas sembler à venir.
static void testSilence() {
  const auto start = ether.now;
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob");
  for (int hour = 0; hour < 26 * 24; hour++) {
    ether.now += kHourMs - 50;
    ether.run(50);
  }
  alice.node.send(toBob, "toujours là ?");
  ether.run(60000);
  check(last(alice, toBob).state == State::Delivered, "mesh : émet encore après 26 jours de silence");
  ether.now = start;  // les autres essais n'ont pas vécu ces 26 jours
}

void testMeshProtocol() {
  const std::vector<Station *> others = std::move(ether.stations);  // l'appareil du simulateur ne participe pas
  ether.stations.clear();
  testExchange();
  testLoss();
  testRelay();
  testLimits();
  ether.hears = [](int, int) { return true; };
  testHostile();
  testClock();
  testSilence();
  ether.stations = others;
}
