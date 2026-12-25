#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <memory>
#include <string>

#include "apps.h"
#include "hal/hal.h"
#include "mesh/radio_plan.h"
#include "mesh/service.h"
#include "ui/keyboard.h"
#include "ui/ui.h"

namespace apps {
namespace {

using messaging::Consent;
using messaging::Conversation;
using messaging::Message;
using messaging::Result;
using messaging::State;

constexpr int kMargin = 20, kInner = 540 - 2 * kMargin;
constexpr int kHeadHeight = 92, kFootHeight = 92;
constexpr int kRowHeight = 108, kRows = 6;
constexpr int kNoticeHeight = 40;
// Un canal bavard ne doit pas faire clignoter l'écran sans arrêt.
constexpr uint32_t kRefreshMs = 1500;

// « 14:05 » aujourd'hui, « 24/12 » avant ; vide si l'heure était inconnue.
std::string when(uint32_t at) {
  if (!at) return "";
  const time_t then = at, current = time(nullptr);
  tm t, today;
  localtime_r(&then, &t);
  localtime_r(&current, &today);
  char text[8];
  strftime(text, sizeof text, t.tm_yday == today.tm_yday && t.tm_year == today.tm_year ? "%H:%M" : "%d/%m", &t);
  return text;
}

class Mesh : public App {
 public:
  void onInit(lv_obj_t *root) override {
    root_ = root;
    lv_obj_update_layout(root);  // sa hauteur sert à placer les éléments
    if (messaging::status().consent == Consent::Unasked) view_ = View::Consent;
    build();
  }

  // Les gestes ne font que changer l'état : la page est refaite ici, une seule fois.
  void onUpdate() override {
    if (keyboard_) {
      const ui::Keyboard::Outcome outcome = keyboard_->update();
      if (outcome == ui::Keyboard::Outcome::Editing) return;
      if (outcome == ui::Keyboard::Outcome::Confirmed) typed(keyboard_->text());
      keyboard_.reset();
      stale_ = true;
    }
    if (stale_) build();
    else if (outdated() && lv_tick_elaps(loadedAt_) >= kRefreshMs) refresh();
  }

  void onExit() override { keyboard_.reset(); }
  bool busy() const override { return stale_ || (!keyboard_ && outdated()); }

 private:
  enum class View { List, Talk, Settings, Consent };
  enum class Entry { Text, Name, Channel };

  bool outdated() const { return messaging::revision() != revision_; }

  // --- Mise à jour ---

  void load() {
    if (view_ == View::Talk && anchors_.empty()) messaging::markRead(peer_.id);
    revision_ = messaging::revision();
    loadedAt_ = lv_tick_get();
    status_ = messaging::status();
    if (view_ == View::List) {
      conversations_ = messaging::conversations();
      page_ = std::min(page_, (static_cast<int>(conversations_.size()) - 1) / kRows);
    } else if (view_ == View::Talk) {
      messages_ = messaging::messages(peer_.id);
      paginate();
    }
  }

  // Ce que la page affiche : inutile de la refaire si rien n'a changé.
  std::string content() const {
    std::string s = notice();
    if (view_ == View::List) {
      s += '\n' + std::to_string(conversations_.size() > static_cast<size_t>(page_ + 1) * kRows);
      for (size_t i = page_ * kRows; i < conversations_.size() && i < static_cast<size_t>(page_ + 1) * kRows; i++) {
        const Conversation &c = conversations_[i];
        s += '\n' + std::to_string(c.id) + c.name + '\n' + c.preview + '\n' + std::to_string(c.unread) + when(c.at);
      }
    } else if (view_ == View::Talk) {
      s += '\n' + std::to_string(first_ > 0);
      for (int i = first_; i < end_; i++) s += '\n' + std::to_string(messages_[i].id);
    } else if (view_ == View::Settings) {
      s += '\n' + std::string(status_.name) + std::to_string(status_.powerDbm) + std::to_string(static_cast<int>(status_.consent));
    }
    return s;
  }

  void refresh() {
    load();
    if (content() != drawn_) return draw();
    if (view_ != View::Talk) return;
    for (int i = first_; i < end_; i++) ui::setText(details_[i - first_], detail(messages_[i]).c_str());
  }

  void build() {
    load();
    draw();
  }

  void draw() {
    stale_ = false;
    drawn_ = content();
    lv_obj_clean(root_);
    switch (view_) {
      case View::List: return drawList();
      case View::Talk: return drawTalk();
      case View::Settings: return drawSettings();
      case View::Consent: return drawConsent();
    }
  }

  void go(View view) {
    view_ = view;
    notice_.clear();
    confirming_ = false;
    stale_ = true;
  }

  void report(Result result, const char *success = "") {
    notice_ = result == Result::Ok ? success : messaging::describe(result);
    stale_ = true;
  }

  // Vrai si l'émission est permise ; sinon propose de l'activer.
  bool mayTransmit() {
    if (messaging::status().consent == Consent::Granted) return true;
    back_ = view_;
    go(View::Consent);
    return false;
  }

  // --- Éléments ---

  template <void (Mesh::*Action)()>
  static void on(lv_event_t *e) {
    (static_cast<Mesh *>(lv_event_get_user_data(e))->*Action)();
  }

  lv_obj_t *button(const char *text, lv_event_cb_t action, int x, int y, int width) {
    lv_obj_t *b = ui::button(root_, text, action, this);
    lv_obj_set_width(b, width);
    lv_obj_set_pos(b, x, y);
    return b;
  }

  lv_obj_t *line(const lv_font_t *font, const char *text, int x, int y, int width, lv_obj_t *parent = nullptr) {
    lv_obj_t *l = ui::label(parent ? parent : root_, font, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, width, lv_font_get_line_height(font));
    lv_obj_set_pos(l, x, y);
    return l;
  }

  void head(const std::string &title, int width = 540 - 90 - kMargin) {
    lv_obj_t *back = ui::box(root_);
    lv_obj_set_size(back, 90, kHeadHeight);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(back, [](lv_event_t *e) { static_cast<Mesh *>(lv_event_get_user_data(e))->go(View::List); },
                        LV_EVENT_CLICKED, this);
    lv_obj_center(ui::label(back, &font_ui_32, LV_SYMBOL_LEFT));
    line(&font_ui_32, title.c_str(), 90, (kHeadHeight - lv_font_get_line_height(&font_ui_32)) / 2, width);
  }

  int height() const { return lv_obj_get_height(root_); }

  std::string notice() const {
    if (!notice_.empty()) return notice_;
    if (view_ != View::List) return "";
    if (!status_.radio) return hal::radioWanted() ? "Radio absente" : "Radio coupée dans Réglages";
    if (status_.consent != Consent::Granted) return "À l'écoute, émission désactivée";
    if (status_.airtimeMs + messaging::airtimeMs(255) > status_.airtimeLimitMs) return "À l'écoute, temps d'émission épuisé";
    return "À l'écoute, émission activée";
  }

  // --- Liste des conversations ---

  void drawList() {
    line(&font_ui_22, notice().c_str(), kMargin, 10, kInner);
    int y = kNoticeHeight;
    for (size_t i = page_ * kRows; i < conversations_.size() && i < static_cast<size_t>(page_ + 1) * kRows; i++, y += kRowHeight)
      row(conversations_[i], y);

    y = height() - 2 * kFootHeight + 8;
    if (page_ > 0) button("Précédents", on<&Mesh::previousRows>, kMargin, y, 240);
    if (conversations_.size() > static_cast<size_t>(page_ + 1) * kRows) button("Suivants", on<&Mesh::nextRows>, 280, y, 240);
    if (conversations_.size() == 1 && !conversations_[0].at) {
      lv_obj_t *help = ui::label(root_, &font_ui_24,
                                 "Tes contacts apparaîtront ici quand leur appareil s'annoncera.\n\n"
                                 "Pour qu'ils te voient, touche «\xC2\xA0S'annoncer\xC2\xA0».");
      lv_obj_set_width(help, kInner);
      lv_obj_set_pos(help, kMargin, kNoticeHeight + kRowHeight + 40);
    }
    y += kFootHeight;
    button("S'annoncer", on<&Mesh::announce>, kMargin, y, 240);
    button("Réglages", on<&Mesh::openSettings>, 280, y, 240);
  }

  void row(const Conversation &c, int y) {
    lv_obj_t *box = ui::box(root_);
    lv_obj_set_size(box, 540, kRowHeight);
    lv_obj_set_pos(box, 0, y);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(box, const_cast<Conversation *>(&c));  // conversations_ ne change qu'avec la page
    lv_obj_add_event_cb(box, onRow, LV_EVENT_CLICKED, this);
    lv_obj_t *rule = ui::box(box);
    lv_obj_set_size(rule, kInner, 1);
    lv_obj_set_pos(rule, kMargin, kRowHeight - 1);
    lv_obj_set_style_bg_color(rule, lv_color_hex(0x888888), 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);

    line(&font_ui_32, c.name, kMargin, 12, 390, box);
    lv_obj_align(ui::label(box, &font_ui_22, when(c.at).c_str()), LV_ALIGN_TOP_RIGHT, -kMargin, 18);
    const char *preview = *c.preview ? c.preview : c.channel ? "Aucun message" : "Nouveau contact";
    line(&font_ui_22, preview, kMargin, 62, c.unread ? 420 : kInner, box);
    if (!c.unread) return;
    lv_obj_t *badge = ui::box(box);
    lv_obj_set_size(badge, 60, 36);
    lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -kMargin, 56);
    lv_obj_set_style_radius(badge, 18, 0);
    lv_obj_set_style_bg_color(badge, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_t *count = ui::label(badge, &font_ui_24, std::to_string(c.unread).c_str());
    lv_obj_set_style_text_color(count, lv_color_white(), 0);
    lv_obj_center(count);
  }

  static void onRow(lv_event_t *e) {
    auto *self = static_cast<Mesh *>(lv_event_get_user_data(e));
    if (self->stale_) return;
    self->peer_ = *static_cast<Conversation *>(lv_obj_get_user_data(lv_event_get_current_target(e)));
    self->anchors_.clear();
    self->draft_.clear();
    self->go(View::Talk);
  }

  void previousRows() { page_--; stale_ = true; }
  void nextRows() { page_++; stale_ = true; }
  void openSettings() { go(View::Settings); }
  void announce() {
    if (mayTransmit()) report(messaging::announce(), "Annonce envoyée");
  }

  // --- Conversation ---

  int talkTop() const { return kHeadHeight; }
  int talkHeight() const { return height() - kHeadHeight - kNoticeHeight - kFootHeight; }

  static int textHeight(const Message &m) {
    lv_point_t size;
    lv_txt_get_size(&size, m.text, &font_ui_24, 0, 0, kInner, LV_TEXT_FLAG_NONE);
    return size.y;
  }
  static int blockHeight(const Message &m) { return lv_font_get_line_height(&font_ui_22) + 4 + textHeight(m) + 20; }

  // Remplit la page en remontant depuis le message le plus récent, ou depuis le repère.
  void paginate() {
    end_ = messages_.size();
    if (!anchors_.empty()) {
      for (end_ = 0; end_ < static_cast<int>(messages_.size());)
        if (messages_[end_++].id == anchors_.back()) break;
    }
    int room = talkHeight();
    first_ = end_;
    while (first_ > 0 && (room -= blockHeight(messages_[first_ - 1])) >= 0) first_--;
  }

  static std::string detail(const Message &m) {
    std::string s = m.state != State::Received ? "Moi" : m.author;
    const std::string at = when(m.at);
    if (!at.empty()) s += (s.empty() ? "" : " · ") + at;
    switch (m.state) {
      case State::Received: return s.empty() ? "Reçu" : s;
      case State::Pending: return s + " · en attente";
      case State::Sent: return s + " · émis";
      case State::Delivered: return s + " · remis";
      case State::Failed: return s + " · échec, toucher pour renvoyer";
    }
    return s;
  }

  void drawTalk() {
    std::string title = peer_.name;
    if (*peer_.key) title += std::string(" (") + peer_.key + ")";
    const bool removable = strcmp(peer_.name, "Public") != 0 || !peer_.channel;
    head(title, removable ? 250 : 540 - 90 - kMargin);
    if (removable) button(confirming_ ? "Sûr ?" : "Oublier", on<&Mesh::forget>, 540 - kMargin - 160, 8, 160);

    details_.clear();
    int y = talkTop();
    if (messages_.empty()) line(&font_ui_24, "Aucun message", kMargin, y + 20, kInner);
    for (int i = first_; i < end_; i++) {
      const Message &m = messages_[i];
      lv_obj_t *box = ui::box(root_);
      lv_obj_set_size(box, 540, blockHeight(m));
      lv_obj_set_pos(box, 0, y);
      const bool mine = m.state != State::Received;
      if (mine) {  // trait à gauche : mes messages se repèrent d'un coup d'œil
        lv_obj_set_style_border_width(box, 6, 0);
        lv_obj_set_style_border_side(box, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_pad_all(box, -6, 0);  // LVGL réserve la bordure des quatre côtés
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(box, reinterpret_cast<void *>(static_cast<uintptr_t>(m.id)));
        lv_obj_add_event_cb(box, onMessage, LV_EVENT_CLICKED, this);
      }
      details_.push_back(line(&font_ui_22, detail(m).c_str(), kMargin, 0, kInner, box));
      lv_obj_set_style_text_color(details_.back(), lv_color_hex(0x444444), 0);
      lv_obj_t *text = ui::label(box, &font_ui_24, m.text);
      lv_obj_set_width(text, kInner);
      lv_obj_set_pos(text, kMargin, lv_font_get_line_height(&font_ui_22) + 4);
      y += blockHeight(m);
    }

    y = height() - kFootHeight + 8;
    line(&font_ui_22, notice().c_str(), kMargin, y - kNoticeHeight, kInner);
    if (first_ > 0) button("Avant", on<&Mesh::older>, kMargin, y, 150);
    if (!anchors_.empty()) button("Après", on<&Mesh::newer>, 190, y, 150);
    button("Écrire", on<&Mesh::compose>, 360, y, 160);
  }

  static void onMessage(lv_event_t *e) {
    auto *self = static_cast<Mesh *>(lv_event_get_user_data(e));
    const auto id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
    for (const Message &m : self->messages_)
      if (m.id == id && m.state == State::Failed && self->mayTransmit()) return self->report(messaging::retry(id));
  }

  void older() {
    if (first_ > 0) anchors_.push_back(messages_[first_ - 1].id);
    notice_.clear();
    stale_ = true;
  }
  void newer() {
    if (!anchors_.empty()) anchors_.pop_back();
    notice_.clear();
    stale_ = true;
  }
  void forget() {
    if (confirming_) {
      messaging::forget(peer_.id);
      return go(View::List);
    }
    confirming_ = stale_ = true;
  }
  void compose() {
    if (!mayTransmit()) return;
    ask(Entry::Text, (std::string("Message à ") + peer_.name).c_str(), "Envoyer", draft_, messaging::maxText(peer_.id));
  }

  // --- Saisie ---

  void ask(Entry entry, const char *title, const char *confirm, const std::string &text, size_t maxBytes) {
    entry_ = entry;
    keyboard_ = std::make_unique<ui::Keyboard>(root_, title, confirm, text, maxBytes);
  }

  void typed(const std::string &text) {
    if (text.find_first_not_of(' ') == std::string::npos) return;
    if (entry_ == Entry::Name) {
      messaging::setName(text.c_str());
    } else if (entry_ == Entry::Channel) {
      const Result result = messaging::joinChannel(text.c_str());
      if (result == Result::Ok) go(View::List);
      else report(result);
    } else {
      const Result result = messaging::send(peer_.id, text.c_str());
      draft_ = result == Result::Ok ? "" : text;  // refusé : le texte n'est pas perdu
      anchors_.clear();
      report(result);
    }
  }

  // --- Réglages ---

  void drawSettings() {
    head("Réglages MeshCore");
    char text[96];
    int y = kHeadHeight + 8;
    const auto option = [&](const char *label, lv_event_cb_t action) {
      button(label, action, kMargin, y, kInner);
      y += 92;
    };
    snprintf(text, sizeof text, "Nom : %s", status_.name);
    option(text, on<&Mesh::rename>);
    option(status_.consent == Consent::Granted ? "Émission : activée" : "Émission : désactivée", on<&Mesh::toggleTransmit>);
    snprintf(text, sizeof text, "Puissance : %d dBm", status_.powerDbm);
    option(text, on<&Mesh::nextPower>);
    option("Rejoindre un canal #", on<&Mesh::joinChannel>);
    if (!notice_.empty()) line(&font_ui_22, notice_.c_str(), kMargin, y, kInner);

    const hal::RadioStats radio = hal::radioStats();
    char info[420];
    int n = snprintf(info, sizeof info,
                     "Émis depuis une heure : %u s sur %u s permises par la loi\n"
                     "Canal : 869,618 MHz, 62,5 kHz, SF8 (Europe)\n"
                     "Clé publique : %s…\n"
                     "%d contact%s\n",
                     static_cast<unsigned>((status_.airtimeMs + 999) / 1000), static_cast<unsigned>(status_.airtimeLimitMs / 1000),
                     status_.key, status_.contacts, status_.contacts > 1 ? "s" : "");
    if (!status_.radio) snprintf(info + n, sizeof info - n, hal::radioWanted() ? "Radio absente" : "Radio coupée dans Réglages");
    else if (radio.packets) snprintf(info + n, sizeof info - n, "Radio : %u paquets reçus, dernier à %.0f dBm", static_cast<unsigned>(radio.packets), radio.rssi);
    else snprintf(info + n, sizeof info - n, "Radio : à l'écoute, rien reçu pour l'instant");
    lv_obj_t *l = ui::label(root_, &font_ui_22, info);
    lv_obj_set_width(l, kInner);
    lv_obj_set_style_text_line_space(l, 8, 0);
    lv_obj_set_pos(l, kMargin, y + 40);
  }

  void rename() { ask(Entry::Name, "Nom visible par les autres", "Valider", status_.name, messaging::kNameSize - 1); }
  void joinChannel() { ask(Entry::Channel, "Nom du canal, sans #", "Valider", "", messaging::kNameSize - 2); }
  void toggleTransmit() {
    if (!mayTransmit()) return;
    messaging::setTransmit(false);
    stale_ = true;
  }
  void nextPower() {
    int next = messaging::kPowers[0];
    for (const int dbm : messaging::kPowers)
      if (dbm > status_.powerDbm) {
        next = dbm;
        break;
      }
    messaging::setPower(next);
    stale_ = true;
  }

  // --- Accord ---

  void drawConsent() {
    line(&font_ui_32, "Activer l'émission ?", kMargin, 30, kInner);
    lv_obj_t *l = ui::label(root_, &font_ui_24,
                            "Visse d'abord l'antenne 868 MHz sur la carte. Émettre sans antenne peut abîmer l'émetteur.\n\n"
                            "Avec l'émission, la carte envoie tes messages, tes annonces et les accusés de réception. "
                            "Elle ne répète pas les messages des autres.\n\n"
                            "En lecture seule, tu reçois les messages mais rien ne part : personne ne sait que tu les as lus.\n\n"
                            "Ce choix se change dans les réglages de MeshCore.");
    lv_obj_set_width(l, kInner);
    lv_obj_set_style_text_line_space(l, 6, 0);
    lv_obj_set_pos(l, kMargin, 100);
    button("Antenne vissée, activer", on<&Mesh::accept>, kMargin, height() - 2 * kFootHeight, kInner);
    button("Lecture seule", on<&Mesh::refuse>, kMargin, height() - kFootHeight, kInner);
  }

  void accept() {
    messaging::setTransmit(true);
    go(back_);
  }
  void refuse() {
    messaging::setTransmit(false);
    go(back_);
  }

  lv_obj_t *root_ = nullptr;
  View view_ = View::List, back_ = View::List;
  bool stale_ = false;  // page à refaire
  std::string drawn_, notice_;
  uint32_t revision_ = 0, loadedAt_ = 0;
  messaging::Status status_ = {};

  std::vector<Conversation> conversations_;
  int page_ = 0;

  Conversation peer_ = {};
  std::vector<Message> messages_;
  int first_ = 0, end_ = 0;         // messages affichés
  std::vector<uint32_t> anchors_;   // dernier message de chaque page plus ancienne ouverte
  std::vector<lv_obj_t *> details_;
  bool confirming_ = false;

  std::unique_ptr<ui::Keyboard> keyboard_;
  Entry entry_ = Entry::Text;
  std::string draft_;
};

}  // namespace

const AppInfo mesh = {"MeshCore", "\xEF\x94\x99", []() -> App * { return new Mesh; }};

}  // namespace apps
