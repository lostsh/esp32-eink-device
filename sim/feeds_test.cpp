// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "feeds_test.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "feeds/articles.h"
#include "feeds/markdown.h"
#include "feeds/parse.h"
#include "feeds/text.h"
#include "fixtures.h"
#include "hal/storage.h"
#include "reader/layout.h"
#include "sim.h"
#include "storage_sim.h"

using namespace feeds;

static bool exploited(ByteSource &in, Section &s) { return parseExploited(in, s); }
static bool linuxFr(ByteSource &in, Section &s) { return parseLinuxFr(in, s); }

template <class F>
static bool parsed(F parse, const char *file, Section &s) {
  TextSource in(fixture(file));
  return parse(in, s);
}

// Cuts the response at many places: never a crash, never an output damaged by a failure.
static bool survivesTruncation(bool (*parse)(ByteSource &, Section &), const char *file) {
  const std::string full = fixture(file);
  for (size_t n = 0; n < full.size(); n += 1 + full.size() / 700) {
    TextSource in(full.substr(0, n));
    Section s;
    s.items.push_back({"witness", "", "", 1});
    if (!parse(in, s) && (s.items.size() != 1 || s.items[0].title != "witness")) return false;
  }
  return true;
}

// --- Texts of the articles ---

class HtmlSource : public reader::Source {
 public:
  explicit HtmlSource(const std::string &s) : s_(s) {}
  size_t read(char *out, size_t size) override {
    const size_t n = std::min(size, s_.size() - at_);
    memcpy(out, s_.data() + at_, n);
    at_ += n;
    return n;
  }
  bool failed() const override { return false; }

 private:
  const std::string s_;
  size_t at_ = 0;
};

struct SquareMetrics : reader::Metrics {
  SquareMetrics() {
    width = 416;
    height = 700;
    em = 26;
    lineHeight = titleHeight = 36;
    baseline = titleBaseline = 28;
  }
  int advance(reader::Face, uint32_t, uint32_t) const override { return 12; }
};

// The text as the app shows it: one line per paragraph. "" if the pages do not follow each other to the end.
static std::string pages(const std::string &html) {
  reader::Chapter chapter(std::unique_ptr<reader::Source>(new HtmlSource(html)), html.size(), reader::Chapter::Xhtml,
                          {});
  while (chapter.pump()) {
  }
  SquareMetrics metrics;
  reader::Layout layout(metrics);
  reader::Page page;
  std::string out;
  const uint32_t end = chapter.text().end();
  for (uint32_t at = 0; at < end; at = page.end) {
    layout.build(chapter.text(), at, page);
    if (page.end <= at) return "";
    for (const reader::Run &r : page.runs) out += page.text.substr(r.at, r.size) + " ";
  }
  return out;
}

static bool contains(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

static std::string textOf(const Item &item) {
  std::string html;
  return readText(item, html) ? html : "";
}

static double seconds() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

static void testMarkdown(void (*check)(bool, const char *)) {
  const auto is = [](const char *markdown, const char *html) {
    const std::string got = markdownToHtml(markdown);
    if (got != html) printf("       %s\n    -> %s\n", markdown, got.c_str());
    return got == html;
  };
  check(is("## Titre\nUn *mot* et **deux\nmots**.\n\nSuite",
           "<h2>Titre</h2><p>Un <i>mot</i> et <b>deux\nmots</b>.</p>"
           "<p>Suite</p>") &&
            is("* un\n* deux\n    - bis\n* trois\n\nfin",
               "<ul><li>un</li><li>deux</li><ul><li>bis</li></ul><li>trois</li></ul><p>fin</p>") &&
            is("1. un\n2) deux", "<ol><li>un</li><li>deux</li></ol>") &&
            is("```\n<a> *b*\n```\nx `y<z` w", "<pre>&lt;a> *b*\n</pre><p>x <code>y&lt;z</code> w</p>") &&
            is("[texte](https://x/) \\[MaJ\\] ![schema](a.png) [2]", "<p>texte [MaJ] schema [2]</p>") &&
            is("[a]) [b](c", "<p>[a]) [b](c</p>") &&
            is("> cite\n---\n| a | b |\n|---|---|", "<blockquote> cite</blockquote><hr><p> a \u00B7 b</p>"),
        "Markdown: titles, lists, code, links, quote, table");
  check(is("system_logs 3 * 4 * 5 a < b `x **y", "<p>system_logs 3 * 4 * 5 a &lt; b `x **y</p>") && is("***", "<hr>") &&
            is("", "") && is("```", "<pre></pre>") && is("#", "<p>#</p>") && is("-", "<p>-</p>"),
        "Markdown: signs that are not formatting stay");

  srand(3);
  static const char *const kPieces[] = {"*", "**", "_", "`", "```", "[", "](", ")",  "\n",  "\n\n", "- ",   "  ", "1. ",
                                        "#", "> ", "|", "<", "<b",  ">", "&",  "\\", "mot", "\xC3", "\xE9", "---"};
  bool ok = true;
  for (int i = 0; i < 3000; i++) {
    std::string s;
    for (int n = rand() % 60; n > 0; n--) s += kPieces[rand() % (sizeof kPieces / sizeof *kPieces)];
    const std::string html = markdownToHtml(s);
    ok = ok && html.size() < 40 * s.size() + 100 && (pages(html + "<p>fin</p>") != "");
  }
  const std::string endless = "[a](" + std::string(3000, 'x') + ")";
  check(markdownToHtml(endless) == "<p>" + endless + "</p>",
        "Markdown: the end of a link is not searched for far away");
  const double start = seconds();
  for (const char *piece : {"*", "[", "[a](", "`", "_a", "- a\n", "**a ", "<", "|", "&", "  - a\n"}) {
    std::string flood;
    while (flood.size() < 200000) flood += piece;
    markdownToHtml(flood);
    decodeEntities(flood);
  }
  const double took = seconds() - start;
  printf("       hostile Markdown: %.1f s\n", took);
  check(ok, "Markdown: random and hostile texts");
  check(took < 10, "Markdown: in bounded time");  // 0.3 s on a PC that is not busy
}

static void testArticles(void (*check)(bool, const char *)) {
  testMarkdown(check);
  Section linuxfr, none;
  std::vector<std::string> texts;
  const OnText collect = [&](Item &, const std::string &html) { texts.push_back(html); };
  {
    TextSource in(fixture("linuxfr.atom"));
    check(parseLinuxFr(in, linuxfr, collect) && linuxfr.items.size() == 6 && texts.size() == 5,
          "LinuxFr: texts read with the feed, one article has none");
    const std::string shown = pages(texts[0]);
    check(contains(shown, "Le matériel") && contains(shown, "flash") && contains(texts[0], "Auteur 1.") &&
              contains(texts[0], "CC By‑SA") && !contains(shown, "EPUB") && !contains(shown, "Commentaires"),
          "LinuxFr: author and license kept, links of the site removed");
  }
  {
    texts.clear();
    TextSource in(fixture("exploited.json"));
    Section s;
    check(parseExploited(in, s, collect) && s.items.size() == 6 && texts.size() == 6 &&
              contains(texts[0], "CVE-2026-125615") && contains(texts[0], "<b>Required action:</b>") &&
              contains(texts[0], "<b>Due date:</b> 2026-12-26") && texts[0].find("<h3>", 4) != std::string::npos &&
              !contains(texts[0], "Notes (KEV)") && contains(texts[0], "CIRCL"),
          "CIRCL: description, action and dates of every vulnerability of the line");
  }
  Item alert;
  alert.url = "https://www.cert.cyber.gouv.fr/alerte/CERTFR-2026-ALE-025/";
  {
    const std::string full = fixture("certfr-alert.json");
    TextSource in(full);
    std::string html = "witness";
    check(parseAlert(in, alert, html) && contains(html, "<h2>Résumé</h2><p>Le 24 décembre 2026") &&
              contains(html, "<h2>Contournements provisoires</h2>") &&
              contains(html, "<li>PaperCut MF versions 26.0.x") && contains(html, "Bulletin de sécurité de Papercut") &&
              contains(html, "Licence Ouverte") && contains(pages(html), "server.log"),
          "CERT-FR: whole text of an alert");
    bool ok = true;
    for (size_t n = 0; n < full.size(); n += 7) {
      TextSource cut(full.substr(0, n));
      html = "witness";
      ok = ok && !parseAlert(cut, alert, html) && html == "witness";
    }
    for (const char *bad : {"", "[]", "{}", "null", "{\"summary\":3}", "{\"content\":[],\"cves\":4}"}) {
      TextSource in(bad);
      ok = ok && !parseAlert(in, alert, html) && html == "witness";
    }
    check(ok, "CERT-FR: damaged alert refused");
  }
  check(alertUrl(alert) == alert.url + "json/", "CERT-FR: address of the text");
  for (const char *url :
       {"", "http://www.cert.cyber.gouv.fr/alerte/CERTFR-2026-ALE-025/",
        "https://example.org/alerte/CERTFR-2026-ALE-1/", "https://www.cert.cyber.gouv.fr/alerte/CERTFR-../../x/",
        "https://www.cert.cyber.gouv.fr/alerte/CERTFR-2026"}) {
    Item other;
    other.url = url;
    if (!alertUrl(other).empty()) check(false, url);
  }

  // Content cut by the size limit, hostile content.
  for (const char *piece : {"mot ", "&lt;p&gt;mot&lt;/p&gt;", "&amp;", "&lt;", "&lt;ul&gt;&lt;li&gt;", "x", "\xC3\xA9",
                            "&lt;pre&gt;a\n", "&lt;script&gt;", "\xF0\x9F\x8E\x89", "→"}) {
    std::string feed = "<feed><entry><title>Long</title><link href=\"https://x/\"/><content>";
    while (feed.size() < 300000) feed += piece;
    TextSource in(feed + "</content></entry></feed>");
    texts.clear();
    Section s;
    if (!parseLinuxFr(in, s, collect) || texts.size() != 1 || texts[0].size() > kMaxArticle + 300 ||
        !contains(texts[0], "too long"))
      check(false, piece);
    Item item;
    item.url = "https://x/";
    keepText(item, none, texts[0]);
    const std::string kept = textOf(item);
    if (kept.empty() || kept.size() > 4 * kMaxArticle || pages("<h1>x</h1>" + kept).empty()) check(false, piece);
  }
  check(true, "articles too long or hostile: cut, kept, shown to the end");

  // On the card.
  Dashboard d;
  Item item;
  item.url = "https://linuxfr.org/news/1";
  keepText(item, none, "<p>a → b 🎉 nᵒ \xE9</p>");
  check(item.text && textOf(item) == "<p>a -&gt; b  n\u00BA \u00E9</p>",
        "text on the card, limited to the characters in the fonts");
  d.linuxfr.items.push_back(item);
  const uint32_t version = item.text;
  item.text = 0;
  int written = storage::sim::written;
  keepText(item, d.linuxfr, "<p>a → b 🎉 nᵒ \xE9</p>");
  check(item.text == version && storage::sim::written == written, "same text: nothing written");
  storage::sim::sectorsLeft = 0;
  item.text = 0;
  keepText(item, d.linuxfr, "<p>new</p>");
  storage::sim::sectorsLeft = -1;
  storage::sim::failing = false;
  check(item.text == version && contains(textOf(item), "a -&gt; b"), "card refused the new text: the old one stays");
  item.text = 0;
  keepText(item, d.linuxfr, "<p>new</p>");
  check(item.text != version && textOf(item) == "<p>new</p>", "changed text: replaced");

  Section alerts, before;
  parsed(parseCertFr, "certfr.xml", alerts);
  const Section offered = alerts;
  int asked = 0;
  const auto download = [&](const Item &i, std::string &html) {
    html = "<p>" + i.title + "</p>";
    return ++asked != 2;
  };
  keepAlerts(alerts, before, download);
  check(asked == 6 && alerts.items[0].text && !alerts.items[1].text && alerts.items[5].text,
        "alerts: a failure does not spoil the others");
  before = alerts;
  alerts = offered;
  asked = 10;
  keepAlerts(alerts, before, download);
  check(asked == 11 && alerts.items[1].text, "alerts: only the missing text is downloaded");
  before = alerts;
  alerts = offered;
  alerts.items[2].text = 5;  // updated by CERT-FR
  alerts.items[3].text = 5;
  alerts.items[4].text = 5;
  asked = 0;
  keepAlerts(alerts, before, [&](const Item &, std::string &) { return ++asked < 0; });
  check(asked == 2 && alerts.items[2].text == before.items[2].text && !textOf(alerts.items[4]).empty(),
        "alerts: network lost, two attempts and yesterday's texts stay");
  d.alerts = alerts;
  storage::write("/cache/articles/old.html", "x");
  removeOldTexts(d);
  std::vector<storage::Entry> files;
  storage::list("/cache/articles", files);
  check(files.size() == 7 && !textOf(d.linuxfr.items[0]).empty(), "texts that left the dashboard are removed");
  storage::sim::failing = true;
  removeOldTexts(d);
  check(textOf(d.linuxfr.items[0]).empty(), "no card: no text, no crash");
  storage::sim::failing = false;
  removeOldTexts(Dashboard());
  storage::list("/cache/articles", files);
  check(files.empty(), "empty dashboard: empty folder");

  // Damaged files.
  srand(5);
  bool ok = true;
  const std::string sound = fixture("linuxfr.atom").substr(0, 9000);
  for (int i = 0; i < 400; i++) {
    std::string bad = decodeEntities(sound);
    for (int n = 0; n < 40; n++) bad[rand() % bad.size()] = static_cast<char>(rand());
    ok = ok && !pages("<h1>x</h1>" + bad.substr(rand() % 4000)).empty();
  }
  check(ok, "damaged texts: shown to the end");
}

void testFeeds(void (*check)(bool, const char *)) {
  Section s;
  check(parsed(parseCertFr, "certfr.xml", s) && s.items.size() == 6 && s.items[0].date == 20261224 &&
            s.items[0].title == "Multiples vulnérabilités dans les produits Papercut" && s.items[1].date == 20261218,
        "CERT-FR: sorted by date, date removed from the title");
  check(parsed(exploited, "exploited.json", s) && s.items.size() == 6 && s.items[0].title == "Six Apart Movable Type" &&
            s.items[0].meta == "CVE-2026-125615 +1 · 23 Dec" && s.items[1].title == "Quantum CatDV",
        "CIRCL: exploited vulnerabilities, grouped by product");
  check(parsed(parseLobsters, "lobsters.xml", s) && s.items.size() == 6 && s.items[0].meta == "security · 24 Dec" &&
            s.items[0].url.find("https://") == 0,
        "Lobsters");
  {
    TextSource in(fixture("linuxfr.atom"));
    check(parseLinuxFr(in, s) && s.items.size() == 6 && s.items[0].date == 20261224 &&
              s.items[0].url.find("https://linuxfr.org/news/") == 0,
          "LinuxFr");
    printf("       read: %zu KB of 57\n", in.consumed() / 1024);
  }
  Weather w;
  {
    TextSource place(fixture("place.json")), day(fixture("weather.json"));
    check(parsePlace(place, w) && w.city == "Besançon" && w.latitude > 45 && parseWeather(day, w) &&
              w.date == 20261225 && w.code == 80 && w.sunset == "16:58" && w.city == "Besançon",
          "Open-Meteo: city and forecast of the day");
  }
  for (const char *bad :
       {"", "<html>502 Bad Gateway</html>", "[]", "{}", "null", "{\"data\":3}", "<rss><item><title>x"}) {
    Weather keep = w;
    TextSource a(bad), b(bad), c(bad), d(bad), e(bad), f(bad);
    Section none;
    if (parseCertFr(a, none) || parseExploited(b, none) || parseLobsters(c, none) || parseLinuxFr(d, none) ||
        parseWeather(e, keep) || parsePlace(f, keep) || keep.date != w.date)
      check(false, bad);
  }
  {
    std::string flood = "<rss><item><title>";
    for (int i = 0; i < 20000; i++) flood += "<![CDATA[&&&&&&&&&&&&&&&&&&&&]]>";
    TextSource in(flood + "</title></item></rss>");
    check(parseLobsters(in, s) && s.items.size() == 1 && s.items[0].title.size() <= 600, "oversized title: truncated");
  }
  check(survivesTruncation(parseCertFr, "certfr.xml") && survivesTruncation(exploited, "exploited.json") &&
            survivesTruncation(parseLobsters, "lobsters.xml") && survivesTruncation(linuxFr, "linuxfr.atom"),
        "responses cut midway: no damaged data");

  {
    TextSource in(
        "<rss><channel><title>non</title><item><title><![CDATA[A &amp; <b> ]] "
        "fin]]></title><link>http://x/?a=1&amp;b=2</link>"
        "<pubDate>Fri, 01 May 2026 00:00:00 +0000</pubDate></item></channel></rss>");
    check(parseCertFr(in, s) && s.items[0].title == "A &amp; <b> ]] fin" && s.items[0].url == "http://x/?a=1&b=2" &&
              s.items[0].date == 20260501,
          "XML: CDATA, entities, date");
  }
  check(displayable(" a\n\t b\u202F! \U0001F600 \u4E2D l\u2019\u00E9t\u00E9 \u0141\u00F3d\u017A \xFF") ==
            "a b\u00A0! l\u2019\u00E9t\u00E9 \u0141\u00F3d\u017A",
        "text limited to the characters in the fonts");
  check(longDate(20261225) == "Friday 25 December" && longDate(20260201) == "Sunday 1 February" &&
            longDate(20280229) == "Tuesday 29 February",
        "day of the week");

  Weather rain;
  const auto wet = [&](int from, int to) {
    for (int h = from; h < to; h++) rain.hours[h] = {10, 1, 80};
  };
  check(rainSummary(rain) == "No rain expected", "rain: none");
  check(rainSummary(w) == "Light rain possible", "rain: shower code but zero total");
  wet(15, 18);
  check(rainSummary(rain) == "Rain likely 15:00 to 18:00", "rain: one range");
  wet(22, 24);
  check(rainSummary(rain) == "Rain likely 15:00 to 18:00 and 22:00 to 24:00", "rain: two ranges");
  wet(0, 24);
  check(rainSummary(rain) == "Rain all day", "rain: all day");

  Dashboard d, back;
  d.weather = w;
  d.syncedAt = "25 Dec, 14:05";
  parsed(parseLobsters, "lobsters.xml", d.lobsters);
  TextSource cache(serialize(d));
  check(deserialize(cache, back) && serialize(back) == serialize(d) && back.lobsters.items.size() == 6,
        "cache: identical round trip");
  d.lobsters.items[0].text = 0xFFFFFFFF;
  TextSource again(serialize(d));
  check(deserialize(again, back) && back.lobsters.items[0].text == 0xFFFFFFFF &&
            back.lobsters.items[0].comments == "lobste.rs/s/000001",
        "cache: texts and comments");

  const long blocks = liveBlocks;
  testArticles(check);
  check(liveBlocks == blocks, "articles: no memory block lost");
}
