#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "mesh/service.h"
#include "mesh_sim.h"
#include "mesh_test.h"
#include "sim.h"
#include "ui/keyboard.h"
#include "ui/ui.h"

using namespace messaging;

// --- Clavier : frappe rapide, avec une dalle qui bloque tout pendant chaque rafraîchissement ---

namespace {

struct Press {
  uint32_t from, to;
  lv_point_t at;
};
std::vector<Press> presses;
uint32_t blockedMs = 0;
void (*realFlush)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);

lv_point_t keyPoint(const std::string &c) {
  static const char *const kRows[] = {"éèêàâùçôî'", "azertyuiop", "qsdfghjklm"};
  for (int row = 0; row < 3; row++) {
    int column = 0;
    for (const char *p = kRows[row]; *p; column++) {
      const int n = (*p & 0xE0) == 0xC0 ? 2 : 1;
      if (c == std::string(p, n)) return {static_cast<lv_coord_t>(27 + 54 * column), static_cast<lv_coord_t>(537 + 94 * row)};
      p += n;
    }
  }
  static const std::string kThird = "wxcvbn-";
  if (c != " " && kThird.find(c) != std::string::npos) return {static_cast<lv_coord_t>(81 + 27 + 54 * kThird.find(c)), 819};
  if (c == "MAJ") return {40, 819};
  if (c == "EFF") return {500, 819};
  if (c == "123") return {40, 913};
  if (c == ",") return {108, 913};
  if (c == ".") return {378, 913};
  if (c == "?") return {432, 913};
  if (c == "!") return {500, 913};
  return {240, 913};  // espace
}

// Tape `text` d'un trait : `down` ms d'appui, `up` ms entre deux touches.
void typeText(const std::string &text, int down, int up) {
  presses.clear();
  uint32_t at = lv_tick_get() + 50;
  for (size_t i = 0; i < text.size();) {
    size_t n = 1;
    while (i + n < text.size() && (text[i + n] & 0xC0) == 0x80) n++;
    presses.push_back({at, at + down, keyPoint(text.substr(i, n))});
    at += down + up;
    i += n;
  }
  lv_indev_drv_t *input = lv_indev_get_next(nullptr)->driver;
  lv_disp_drv_t *output = lv_disp_get_default()->driver;
  const auto realRead = input->read_cb;
  realFlush = output->flush_cb;
  input->read_cb = [](lv_indev_drv_t *, lv_indev_data_t *data) {
    static lv_point_t last;
    data->state = LV_INDEV_STATE_RELEASED;
    for (const Press &p : presses) {
      if (lv_tick_get() < p.from || lv_tick_get() >= p.to) continue;
      data->state = LV_INDEV_STATE_PRESSED;
      last = p.at;
    }
    data->point = last;
  };
  output->flush_cb = [](lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *px) {
    const bool lastPart = lv_disp_flush_is_last(drv);
    realFlush(drv, area, px);
    if (lastPart) lv_tick_inc(blockedMs);
  };
  while (lv_tick_get() < at + 300) run(5);
  input->read_cb = realRead;
  output->flush_cb = realFlush;
}

void testKeyboard() {
  // Le clavier se place dans l'app affichée ; le launcher ne s'en occupe pas, donc on l'anime ici.
  lv_obj_t *root = ui::box(lv_scr_act());
  lv_obj_set_pos(root, 0, 84);
  lv_obj_set_size(root, 540, 876);
  static std::unique_ptr<ui::Keyboard> keyboard;
  keyboard = std::make_unique<ui::Keyboard>(root, "Essai", "OK", "", 44);
  lv_timer_t *timer = lv_timer_create([](lv_timer_t *) { keyboard->update(); }, 5, nullptr);
  run(100);
  blockedMs = 70;
  int before = refreshes;
  const std::string sentence = "les filles d'été sont allées à la mer";
  typeText(sentence, 80, 60);
  check(keyboard->text() == sentence, "clavier : 7 lettres par seconde, aucune perdue malgré les rafraîchissements");
  if (keyboard->text() != sentence) printf("       « %s »\n", keyboard->text().c_str());
  check(refreshes - before <= 8 && shows((sentence + "|").c_str()), "clavier : l'affichage suit sans rafraîchir à chaque lettre");
  printf("       %d rafraîchissements pour 37 caractères\n", refreshes - before);
  typeText("éééé", 80, 200);
  check(keyboard->text() == sentence + "é", "clavier : limite comptée en octets, pas en lettres");
  save("mesh-clavier-plein");
  blockedMs = 0;
  before = refreshes;
  run(20000);
  check(refreshes == before, "clavier : aucun rafraîchissement au repos");
  lv_timer_del(timer);
  keyboard = std::make_unique<ui::Keyboard>(root, "Essai", "OK", "aé", 40);
  timer = lv_timer_create([](lv_timer_t *) { keyboard->update(); }, 5, nullptr);
  const lv_point_t erase = keyPoint("EFF"), shift = keyPoint("MAJ"), e = keyPoint("é"), z = keyPoint("z");
  tap(erase.x, erase.y);
  check(keyboard->text() == "a", "clavier : effacer retire un caractère entier");
  before = refreshes;
  tap(shift.x, shift.y);
  check(refreshes == before + 1, "clavier : majuscule, un seul rafraîchissement");
  tap(e.x, e.y);
  tap(z.x, z.y);
  check(keyboard->text() == "aÉz", "clavier : majuscule accentuée, pour une seule lettre");
  tap(shift.x, shift.y);
  tap(shift.x, shift.y);
  tap(z.x, z.y);
  tap(z.x, z.y);
  save("mesh-clavier-maj");
  check(keyboard->text() == "aÉzZZ", "clavier : majuscules verrouillées");
  tap(40, 913);
  save("mesh-clavier-chiffres");
  tap(27, 537);
  tap(40, 819);
  save("mesh-clavier-rares");
  tap(27 + 54 * 5, 537);
  check(keyboard->text() == "aÉzZZ1œ", "clavier : pages de chiffres et de caractères rares");
  tap(420, 134);
  check(keyboard->update() == ui::Keyboard::Outcome::Confirmed, "clavier : validation");
  lv_timer_del(timer);
  keyboard.reset();
  lv_obj_del(root);
  run(100);
}

// --- L'app ------------------------------------------------------------------

constexpr int kFoot = 914;

void home() {
  homeFlag = true;
  run(300);
}
void type(const char *text) {
  blockedMs = 0;
  typeText(text, 60, 60);
}
void openRow(int row) { tap(200, 178 + 108 * row); }
void back() { tap(45, 130); }

void testApp() {
  ether.hears = [](int, int) { return true; };
  tap(400, 300);
  check(shows("Activer l'émission") && shows("antenne 868 MHz"), "mesh : l'accord est demandé à la première ouverture");
  save("mesh-1-accord");
  tap(270, 906);
  check(shows("émission désactivée") && shows("Public"), "mesh : lecture seule, le canal Public est là");
  save("mesh-2-vide");

  Device alice("Alice"), hugo("Hugo Lefèvre"), camille("Camille");
  int before = refreshes;
  alice.node.announce();
  run(6000);
  check(shows("Alice") && refreshes == before + 1, "mesh : nouveau contact affiché, un seul rafraîchissement");
  hugo.node.announce();
  run(6000);
  camille.node.announce();
  run(6000);
  before = refreshes;
  run(60000);
  check(refreshes == before, "mesh : liste, aucun rafraîchissement au repos");

  const int sentBefore = me().sentAt.size();
  tap(140, kFoot);
  check(shows("Activer l'émission"), "mesh : « S'annoncer » sans accord redemande l'accord");
  tap(270, 814);
  check(shows("émission activée") && static_cast<int>(me().sentAt.size()) == sentBefore, "mesh : accepter n'envoie rien tout seul");
  tap(140, kFoot);
  run(8000);
  check(shows("Annonce envoyée") && conversationNamed(alice.node, status().name), "mesh : annonce reçue par les autres");
  tap(140, kFoot);
  check(shows("attends une minute"), "mesh : annonce trop rapprochée refusée, avec la raison");

  openRow(1);
  check(shows("Aucun message") && shows("Alice ("), "mesh : conversation ouverte");
  tap(440, kFoot);
  check(shows("Message à Alice") && shows("0/160"), "mesh : clavier ouvert");
  type("on se retrouve à midi ?");
  save("mesh-3-saisie");
  before = refreshes;
  tap(420, 134);
  check(shows("on se retrouve à midi ?") && shows("en attente") && refreshes == before + 1, "mesh : message affiché, un seul rafraîchissement");
  run(15000);
  check(shows("remis"), "mesh : l'état passe à « remis »");
  const Id fromAlice = conversationNamed(alice.node, status().name);
  check(alice.node.messages(fromAlice).size() == 1, "mesh : une seule fois chez Alice");
  alice.node.send(fromAlice, "Oui, devant la gare. J'apporte le plan et les piles, prends ta lampe !");
  run(15000);
  check(shows("devant la gare") && unread() == 0, "mesh : réponse affichée, lue aussitôt");
  ether.hears = [](int, int) { return false; };
  tap(440, kFoot);
  type("ok");
  tap(420, 134);
  run(90000);
  check(shows("échec, toucher"), "mesh : échec affiché");
  save("mesh-4-conversation");
  ether.hears = [](int, int) { return true; };
  tap(200, 178 + 200);
  run(20000);
  check(!shows("échec, toucher"), "mesh : toucher le message en échec le renvoie");
  before = refreshes;
  run(60000);
  check(refreshes == before, "mesh : conversation, aucun rafraîchissement au repos");
  back();

  hugo.node.joinChannel("rando");
  const Id publicId = conversationNamed(hugo.node, "Public");
  hugo.node.send(publicId, "Bonjour à tous, premier essai depuis le col de la Croix");
  run(8000);
  camille.node.announce();
  run(8000);
  me().node.announce();
  run(8000);
  camille.node.send(conversationNamed(camille.node, status().name), "Tu me reçois ? Je suis au refuge.");
  run(12000);
  check(unread() == 2 && shows("Je suis au refuge") && shows("premier essai"), "mesh : non-lus et aperçus dans la liste");
  save("mesh-5-liste");
  homeFlag = true;
  run(200);
  check(shows("2 non lus"), "mesh : non-lus annoncés sur l'accueil");
  save("mesh-10-accueil");
  tap(400, 300);

  // Conversation longue.
  for (int i = 1; i <= 25; i++) {
    hugo.node.send(publicId, ("Message " + std::to_string(i) + (i % 3 ? "" : ", un peu plus long que les autres pour occuper deux ou trois lignes de l'écran")).c_str());
    ether.run(12000);
  }
  run(2000);
  check(unread() == 27, "mesh : 27 non-lus");
  openRow(0);
  check(shows("Message 25") && !shows("Message 1,") && unread() == 1, "mesh : les plus récents d'abord, marqués lus");
  save("mesh-6-public");
  before = refreshes;
  tap(95, kFoot);
  check(!shows("Message 25") && refreshes == before + 1, "mesh : page plus ancienne");
  hugo.node.send(publicId, "Arrivé pendant la lecture");
  before = refreshes;
  run(10000);
  check(refreshes == before && unread() == 2, "mesh : lire l'ancien n'est pas dérangé par un nouveau message");
  for (int i = 0; i < 6; i++) tap(95, kFoot);
  check(shows("premier essai"), "mesh : jusqu'au tout premier message");
  for (int i = 0; i < 8; i++) tap(265, kFoot);
  check(shows("Arrivé pendant") && unread() == 1, "mesh : retour aux plus récents");
  back();

  tap(400, kFoot);
  check(shows("Puissance : 14 dBm") && shows("sur 360 s"), "mesh : réglages");
  save("mesh-7-reglages");
  tap(270, 406);
  check(shows("Puissance : 17 dBm"), "mesh : puissance suivante");
  tap(270, 222);
  for (int i = 0; i < 12; i++) tap(500, 819);
  type("béa");
  tap(420, 134);
  check(shows("Nom : béa") && !strcmp(status().name, "béa"), "mesh : nom modifié");
  tap(270, 498);
  type("rando");
  tap(420, 134);
  check(shows("#rando"), "mesh : canal rejoint");
  hugo.node.send(conversationNamed(hugo.node, "#rando"), "Départ à 8 h \xF0\x9F\xA5\xBE");
  run(8000);
  check(shows("Départ à 8 h"), "mesh : message reçu sur ce canal");
  openRow(0);
  save("mesh-8-emoji");
  tap(440, 130);
  check(shows("Sûr ?"), "mesh : oublier demande confirmation");
  tap(440, 130);
  check(!shows("#rando") && shows("Public"), "mesh : canal quitté");
  tap(400, kFoot);
  tap(270, 314);
  check(shows("Émission : désactivée") && status().consent == Consent::Refused, "mesh : émission coupée depuis les réglages");
  back();
  const size_t sent = me().sentAt.size();
  alice.node.send(conversationNamed(alice.node, "béa") ? conversationNamed(alice.node, "béa") : fromAlice, "Toujours là ?");
  run(60000);
  check(shows("Toujours là ?") && me().sentAt.size() == sent, "mesh : émission coupée, message lu, aucun accusé");

  // Des dizaines de contacts et un nom hostile.
  {
    std::vector<std::unique_ptr<Device>> crowd;
    for (int i = 0; i < 20; i++) {
      crowd.push_back(std::make_unique<Device>(("Voisin " + std::to_string(i)).c_str()));
      crowd.back()->node.announce();
      ether.run(3000);
      crowd.pop_back();
    }
  }
  run(3000);
  before = refreshes;
  tap(400, 822);
  check(shows("Voisin") && refreshes == before + 1, "mesh : page suivante des conversations");
  tap(400, 822);
  tap(400, 822);
  save("mesh-9-fin-de-liste");
  tap(140, 822);
  home();
  check(shows("Liseuse"), "mesh : retour à l'accueil");

  const auto cycle = [] {
    tap(400, 300);
    openRow(0);
    back();
    tap(400, kFoot);
    tap(270, 222);  // clavier ouvert, puis bouton home
    home();
  };
  cycle();
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 100; i++) cycle();
  check(liveBlocks == blocks, "mesh : aucun bloc perdu après 100 ouvertures/fermetures, clavier compris");
}

}  // namespace

void testMesh() {
  testMeshProtocol();
  testKeyboard();
  testApp();
}
