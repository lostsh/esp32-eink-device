// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "parse.h"

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>

#include "articles.h"
#include "markdown.h"
#include "text.h"

namespace feeds {

static constexpr size_t kMaxItems = 6;

static bool publish(std::vector<Item> &&items, Section &out) {
  if (items.empty()) return false;
  out.items = std::move(items);
  out.stale = false;
  return true;
}

// --- XML ------------------------------------------------------------------

namespace {

// Extracts title, date, link and categories (into `meta`) from each <item> (RSS) or <entry> (Atom).
class FeedReader {
 public:
  explicit FeedReader(ByteSource &in, bool wantsContent = false) : in_(in), wantsContent_(wantsContent) {}

  // About the last item read.
  std::string id, author, rights, description, content;
  bool cut = false;  // the content was too long

  bool next(Item &item) {
    item = Item();
    clear();
    bool inside = false;
    std::string text, *target = nullptr, date, category;
    for (int c; (c = in_.read()) >= 0;) {
      if (c != '<') {
        if (target && text.size() < limit(target)) text += static_cast<char>(c);
        continue;
      }
      const std::string tag = readTag(target ? &text : nullptr, limit(target));
      const std::string name = tag.substr(0, tag.find_first_of(" \t\r\n/", 1));
      if (name == "item" || name == "entry") {
        inside = true;
      } else if (name == "/item" || name == "/entry") {
        item.date = parseDate(date.c_str());
        item.title = displayable(item.title);
        if (!item.title.empty()) return true;
        item = Item();
        clear();
        date.clear();
        inside = false;
      } else if (inside && name == "title" && item.title.empty()) {
        begin(target, text, &item.title);
      } else if (inside && (name == "pubDate" || name == "published") && date.empty()) {
        begin(target, text, &date);
      } else if (inside && name == "category" && tag.back() != '/') {
        begin(target, text, &category);
      } else if (inside && (name == "guid" || name == "id") && id.empty()) {
        begin(target, text, &id);
      } else if (inside && name == "name" && author.empty()) {
        begin(target, text, &author);
      } else if (inside && name == "rights" && rights.empty()) {
        begin(target, text, &rights);
      } else if (inside && name == "description" && description.empty()) {
        begin(target, text, &description);
      } else if (inside && wantsContent_ && name == "content" && content.empty() && tag.back() != '/') {
        begin(target, text, &content);
      } else if (inside && name == "link" && item.url.empty()) {
        const std::string href = attribute(tag, "href");
        if (!href.empty())
          item.url = decodeEntities(href);
        else if (tag.back() != '/')
          begin(target, text, &item.url);
      } else if (target && name[0] == '/') {
        if (target == &content) cut = text.size() >= kMaxContent;
        *target = decodeEntities(text);
        if (target == &category && !category.empty() && item.meta.size() < kMaxText)
          item.meta += (item.meta.empty() ? "" : ", ") + category;
        target = nullptr;
      }
    }
    return false;
  }

 private:
  static constexpr size_t kMaxText = 600;
  static constexpr size_t kMaxContent = 2 * kMaxArticle;  // "<" is written "&lt;"

  size_t limit(const std::string *target) const { return target == &content ? kMaxContent : kMaxText; }

  void clear() {
    for (std::string *s : {&id, &author, &rights, &description, &content}) s->clear();
    cut = false;
  }

  static void begin(std::string *&target, std::string &text, std::string *field) {
    target = field;
    text.clear();
  }

  // Reads up to '>'. The contents of a CDATA go into `text`.
  std::string readTag(std::string *text, size_t limit) {
    std::string tag;
    for (int c; (c = in_.read()) >= 0 && c != '>';) {
      if (tag.size() < kMaxText) tag += static_cast<char>(c);
      if (tag == "![CDATA[") {
        std::string body;
        size_t brackets = 0;
        while ((c = in_.read()) >= 0 && !(c == '>' && brackets >= 2)) {
          brackets = c == ']' ? brackets + 1 : 0;
          if (body.size() < limit) body += static_cast<char>(c);
        }
        if (body.size() >= 2 && body.size() < limit) body.resize(body.size() - 2);
        if (text) {
          // A CDATA is raw text: protect it from the entity decoding that follows.
          for (char b : body) {
            if (text->size() >= limit) break;
            *text += b == '&' ? std::string("&amp;") : std::string(1, b);
          }
        }
        return "!";
      }
    }
    return tag.empty() ? "!" : tag;
  }

  static std::string attribute(const std::string &tag, const char *name) {
    size_t at = tag.find(std::string(" ") + name + "=");
    if (at == std::string::npos) return "";
    at += strlen(name) + 2;
    if (at >= tag.size() || (tag[at] != '"' && tag[at] != '\'')) return "";
    const size_t end = tag.find(tag[at], at + 1);
    return end == std::string::npos ? "" : tag.substr(at + 1, end - at - 1);
  }

  ByteSource &in_;
  const bool wantsContent_;
};

}  // namespace

bool parseCertFr(ByteSource &in, Section &out) {
  std::vector<Item> items;
  Item item;
  for (FeedReader reader(in); reader.next(item);) {
    // The title ends with the date, already shown separately.
    const size_t paren = item.title.rfind(" (");
    if (paren != std::string::npos && item.title.back() == ')' && item.title.size() - paren < 24)
      item.title.resize(paren);
    item.text = textVersion(item.title + reader.description);
    // The feed is not sorted: keep the most recent ones along the way.
    const auto newer = [](const Item &a, const Item &b) { return a.date > b.date; };
    items.insert(std::upper_bound(items.begin(), items.end(), item, newer), item);
    if (items.size() > kMaxItems) items.pop_back();
  }
  for (Item &i : items) i.meta = shortDate(i.date);
  return publish(std::move(items), out);
}

bool parseLobsters(ByteSource &in, Section &out) {
  std::vector<Item> items;
  Item item;
  for (FeedReader reader(in); items.size() < kMaxItems && reader.next(item);) {
    // `meta` holds the categories read from the feed.
    item.meta = displayable(item.meta) + (item.meta.empty() ? "" : " · ") + shortDate(item.date);
    if (reader.id.compare(0, 8, "https://") == 0) item.comments = displayable(reader.id.substr(8));
    items.push_back(item);
  }
  return publish(std::move(items), out);
}

bool parseLinuxFr(ByteSource &in, Section &out, const OnText &onText) {
  std::vector<Item> items;
  Item item;
  // The feed contains the full articles (200 KB): stop as soon as there is enough to show.
  for (FeedReader reader(in, onText != nullptr); items.size() < kMaxItems && reader.next(item);) {
    item.meta = shortDate(item.date);
    if (onText && !reader.content.empty()) {
      std::string &html = reader.content;
      // Links added by the site under each article: EPUB version, comments.
      const size_t epub = reader.cut ? std::string::npos : html.rfind(".epub\"");
      const size_t links = epub == std::string::npos ? epub : html.rfind("<div>", epub);
      if (links != std::string::npos) html.resize(links);
      if (reader.cut || html.size() > kMaxArticle) shorten(html);
      html += "<hr><p><em>LinuxFr.org" + (reader.author.empty() ? "" : ", " + escapeHtml(reader.author)) + ". " +
              escapeHtml(reader.rights) + "</em></p>";
      onText(item, html);
    }
    items.push_back(item);
  }
  return publish(std::move(items), out);
}

// --- JSON -----------------------------------------------------------------

static bool readJson(ByteSource &in, JsonDocument &doc, const char *filterJson) {
  JsonDocument filter;
  deserializeJson(filter, filterJson);
  return deserializeJson(doc, in, DeserializationOption::Filter(filter)) == DeserializationError::Ok;
}

static std::string str(JsonVariantConst v) { return v.is<const char *>() ? v.as<const char *>() : ""; }

bool parsePlace(ByteSource &in, Weather &out) {
  JsonDocument doc;
  if (!readJson(in, doc, R"({"results":[{"name":true,"latitude":true,"longitude":true}]})")) return false;
  const JsonObjectConst place = doc["results"][0];
  if (!place["latitude"].is<float>() || !place["longitude"].is<float>()) return false;
  out.city = displayable(str(place["name"]));
  out.latitude = place["latitude"];
  out.longitude = place["longitude"];
  return true;
}

bool parseWeather(ByteSource &in, Weather &out) {
  JsonDocument doc;
  if (!readJson(in, doc, R"({"daily":true,"hourly":true})")) return false;
  const JsonObjectConst day = doc["daily"], hourly = doc["hourly"];
  const int date = parseDate(str(day["time"][0]).c_str());
  if (!date || !day["temperature_2m_max"][0].is<float>() || !hourly["temperature_2m"][0].is<float>()) return false;

  out.date = date;
  out.code = day["weather_code"][0] | 3;
  out.high = day["temperature_2m_max"][0];
  out.low = day["temperature_2m_min"][0];
  out.wind = day["wind_speed_10m_max"][0];
  const auto clock = [](const std::string &iso) { return iso.size() >= 16 ? iso.substr(11, 5) : std::string(); };
  out.sunrise = clock(str(day["sunrise"][0]));
  out.sunset = clock(str(day["sunset"][0]));
  for (int h = 0; h < 24; h++) {
    out.hours[h].temperature = hourly["temperature_2m"][h];
    out.hours[h].rainMm = hourly["precipitation"][h];
    out.hours[h].rainChance = hourly["precipitation_probability"][h];
  }
  out.stale = false;
  return true;
}

static int nextVisible(ByteSource &in) {
  int c;
  while ((c = in.read()) == ' ' || c == '\t' || c == '\r' || c == '\n') {
  }
  return c;
}

// Moves to the first element of the array `key`.
static bool enterArray(ByteSource &in, const char *key) {
  const std::string quoted = std::string("\"") + key + '"';
  size_t matched = 0;
  for (int c; (c = in.read()) >= 0;) {
    matched = c == quoted[matched] ? matched + 1 : c == '"';
    if (matched == quoted.size()) return nextVisible(in) == ':' && nextVisible(in) == '[';
  }
  return false;
}

// "Name | Affected: … | Description: … | Required action: … | Due date: …"
static std::string exploitedText(const std::string &cve, const std::string &notes) {
  static constexpr char kSeparator[] = " | ";
  std::string html = "<h3>" + escapeHtml(cve) + "</h3>";
  for (size_t at = 0; at < notes.size();) {
    const size_t end = std::min(notes.find(kSeparator, at), notes.size());
    const std::string part = notes.substr(at, end - at);
    at = end + strlen(kSeparator);
    if (part.compare(0, 5, "Notes") == 0) continue;  // only links
    const size_t colon = part.find(": ");
    html += "<p>";
    if (colon < 40)
      html += "<b>" + escapeHtml(part.substr(0, colon + 1)) + "</b>" + escapeHtml(part.substr(colon + 1));
    else
      html += escapeHtml(part);
    html += "</p>";
  }
  return html;
}

bool parseExploited(ByteSource &in, Section &out, const OnText &onText) {
  JsonDocument filter;
  deserializeJson(filter, R"({"vulnerability":{"vulnId":true},"timestamps":{"asserted_at":true},"scope":{"notes":true},
      "evidence":[{"details":{"vendorProject":true,"product":true,"knownRansomwareCampaignUse":true}}]})");
  if (!enterArray(in, "data")) return false;

  std::vector<Item> items;
  std::vector<int> extra;  // other vulnerabilities of the same product, grouped on its line
  std::vector<std::string> suffixes, texts;
  // One entry in memory at a time.
  for (int after = ','; after != ']'; after = nextVisible(in)) {
    JsonDocument entry;
    if (after != ',' || deserializeJson(entry, in, DeserializationOption::Filter(filter)) != DeserializationError::Ok)
      return false;
    const JsonObjectConst details = entry["evidence"][0]["details"];
    const std::string cve = str(entry["vulnerability"]["vulnId"]);
    if (cve.empty()) continue;
    const std::string text = exploitedText(cve, str(entry["scope"]["notes"]).substr(0, 8000));
    const std::string vendor = displayable(str(details["vendorProject"]));
    const std::string product = displayable(str(details["product"]));
    Item item;
    item.title = product.compare(0, vendor.size(), vendor) == 0 ? product
                 : product.empty()                              ? vendor
                                                                : vendor + " " + product;
    if (item.title.empty()) item.title = cve;
    item.date = parseDate(str(entry["timestamps"]["asserted_at"]).c_str());

    const auto same = std::find_if(items.begin(), items.end(),
                                   [&](const Item &i) { return i.title == item.title && i.date == item.date; });
    if (same != items.end()) {
      extra[same - items.begin()]++;
      if (texts[same - items.begin()].size() < kMaxArticle / 2) texts[same - items.begin()] += text;
      continue;
    }
    if (items.size() == kMaxItems) break;
    item.url = "https://vulnerability.circl.lu/vuln/" + cve;
    item.meta = cve;
    suffixes.push_back(str(details["knownRansomwareCampaignUse"]) == "Known" ? " · ransomware" : "");
    items.push_back(item);
    extra.push_back(0);
    texts.push_back(text);
  }
  for (size_t i = 0; i < items.size(); i++) {
    if (extra[i]) items[i].meta += " +" + std::to_string(extra[i]);
    items[i].meta += " · " + shortDate(items[i].date) + suffixes[i];
    if (onText)
      onText(items[i], texts[i] +
                           "<hr><p><em>Source: CISA, Known Exploited Vulnerabilities catalog, public domain. Served by "
                           "vulnerability.circl.lu (CIRCL).</em></p>");
  }
  return publish(std::move(items), out);
}

std::string alertUrl(const Item &alert) {
  static constexpr char kStart[] = "https://www.cert.cyber.gouv.fr/alerte/CERTFR-";
  const size_t start = strlen(kStart);
  if (alert.url.compare(0, start, kStart) != 0 || alert.url.back() != '/' || alert.url.size() > start + 20) return "";
  for (size_t i = start; i + 1 < alert.url.size(); i++)
    if (!isalnum(static_cast<unsigned char>(alert.url[i])) && alert.url[i] != '-') return "";
  return alert.url + "json/";
}

bool parseAlert(ByteSource &in, const Item &alert, std::string &html) {
  JsonDocument doc;
  if (!readJson(in, doc, R"({"summary":true,"content":true,"affected_systems":[{"description":true}],
      "affected_systems_content":true,"risks":[{"description":true}],"cves":[{"name":true}],
      "vendor_advisories":[{"title":true}],"links":[{"title":true}]})"))
    return false;
  const std::string summary = str(doc["summary"]), content = str(doc["content"]);
  if (summary.empty() && content.empty()) return false;

  std::string out;
  const auto list = [&](const char *array, const char *key) {
    std::string items;
    for (const JsonObjectConst o : doc[array].as<JsonArrayConst>()) {
      if (items.size() > kMaxArticle) break;
      items += "<li>" + escapeHtml(str(o[key])) + "</li>";
    }
    return items.empty() ? items : "<ul>" + items + "</ul>";
  };
  const auto part = [&](const char *title, const std::string &body) {
    if (!body.empty()) out += "<h2>" + std::string(title) + "</h2>" + body;
  };
  // Same titles as on the site, in French like the rest.
  part("Résumé", markdownToHtml(summary));
  part("Risques", list("risks", "description"));
  part("Systèmes affectés",
       list("affected_systems", "description") + markdownToHtml(str(doc["affected_systems_content"])));
  out += markdownToHtml(content);
  part("Documentation", list("vendor_advisories", "title") + list("links", "title") + list("cves", "name"));
  if (out.size() > kMaxArticle) shorten(out);
  html = out + "<hr><p><em>Source : CERT-FR (ANSSI), Licence Ouverte 2.0. " + escapeHtml(alert.url) + "</em></p>";
  return true;
}

// --- Cache ----------------------------------------------------------------

static void put(JsonObject to, const Section &s) {
  for (const Item &i : s.items) {
    const JsonObject o = to["items"].add<JsonObject>();
    o["title"] = i.title;
    o["meta"] = i.meta;
    o["url"] = i.url;
    o["date"] = i.date;
    if (i.text) o["text"] = i.text;
    if (!i.comments.empty()) o["comments"] = i.comments;
  }
}

static void get(JsonObjectConst from, Section &s) {
  for (const JsonObjectConst o : from["items"].as<JsonArrayConst>())
    s.items.push_back(
        {str(o["title"]), str(o["meta"]), str(o["url"]), o["date"] | 0, o["text"] | 0u, str(o["comments"])});
}

std::string serialize(const Dashboard &d) {
  JsonDocument doc;
  doc["syncedAt"] = d.syncedAt;
  const Weather &w = d.weather;
  const JsonObject o = doc["weather"].to<JsonObject>();
  o["query"] = w.query;
  o["city"] = w.city;
  o["lat"] = w.latitude;
  o["lon"] = w.longitude;
  o["date"] = w.date;
  o["code"] = w.code;
  o["low"] = w.low;
  o["high"] = w.high;
  o["wind"] = w.wind;
  o["sunrise"] = w.sunrise;
  o["sunset"] = w.sunset;
  for (const Hour &h : w.hours) {
    o["temperature"].add(h.temperature);
    o["rainMm"].add(h.rainMm);
    o["rainChance"].add(h.rainChance);
  }
  put(doc["alerts"].to<JsonObject>(), d.alerts);
  put(doc["exploited"].to<JsonObject>(), d.exploited);
  put(doc["lobsters"].to<JsonObject>(), d.lobsters);
  put(doc["linuxfr"].to<JsonObject>(), d.linuxfr);
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool deserialize(ByteSource &in, Dashboard &out) {
  JsonDocument doc;
  if (deserializeJson(doc, in) != DeserializationError::Ok) return false;
  Dashboard d;
  d.syncedAt = str(doc["syncedAt"]);
  Weather &w = d.weather;
  const JsonObjectConst o = doc["weather"];
  w.query = str(o["query"]);
  w.city = str(o["city"]);
  w.latitude = o["lat"];
  w.longitude = o["lon"];
  w.date = o["date"];
  w.code = o["code"] | -1;
  w.low = o["low"];
  w.high = o["high"];
  w.wind = o["wind"];
  w.sunrise = str(o["sunrise"]);
  w.sunset = str(o["sunset"]);
  for (int h = 0; h < 24; h++) w.hours[h] = {o["temperature"][h], o["rainMm"][h], o["rainChance"][h]};
  get(doc["alerts"], d.alerts);
  get(doc["exploited"], d.exploited);
  get(doc["lobsters"], d.lobsters);
  get(doc["linuxfr"], d.linuxfr);
  out = std::move(d);
  return true;
}

// --- Rain summary -----------------------------------------------------------

std::string rainSummary(const Weather &w) {
  std::string ranges;
  int count = 0;
  for (int h = 0; h < 24; h++) {
    const auto wet = [&](int i) { return i < 24 && w.hours[i].rainChance >= 50 && w.hours[i].rainMm >= 0.1f; };
    if (!wet(h)) continue;
    const int start = h;
    // A single dry hour does not split the shower in two.
    while (wet(h + 1) || wet(h + 2)) h++;
    if (++count > 2) return "Intermittent rain all day";
    char text[40];
    if (start == 0 && h == 23) return "Rain all day";
    snprintf(text, sizeof text, "%s%d:00 to %d:00", count > 1 ? " and " : "", start, h + 1);
    ranges += text;
  }
  if (!ranges.empty()) return "Rain likely " + ranges;
  // The weather code of the day may announce showers while the hourly totals are zero.
  return w.code >= 51 ? "Light rain possible" : "No rain expected";
}

}  // namespace feeds
