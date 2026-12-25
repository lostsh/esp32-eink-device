// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "feeds_test.h"

#include "feeds/parse.h"
#include "feeds/text.h"
#include "fixtures.h"

using namespace feeds;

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

void testFeeds(void (*check)(bool, const char *)) {
  Section s;
  check(parsed(parseCertFr, "certfr.xml", s) && s.items.size() == 6 && s.items[0].date == 20261224 &&
            s.items[0].title == "Multiples vulnérabilités dans les produits Papercut" && s.items[1].date == 20261218,
        "CERT-FR: sorted by date, date removed from the title");
  check(parsed(parseExploited, "exploited.json", s) && s.items.size() == 6 &&
            s.items[0].title == "Six Apart Movable Type" && s.items[0].meta == "CVE-2026-125615 +1 · 23 Dec" &&
            s.items[1].title == "Quantum CatDV",
        "CIRCL: exploited vulnerabilities, grouped by product");
  check(parsed(parseLobsters, "lobsters.xml", s) && s.items.size() == 6 && s.items[0].meta == "security · 24 Dec" &&
            s.items[0].url.find("https://") == 0,
        "Lobsters");
  {
    TextSource in(fixture("linuxfr.atom"));
    check(parseLinuxFr(in, s) && s.items.size() == 3 && s.items[0].date == 20261224 &&
              s.items[0].url.find("https://linuxfr.org/news/") == 0,
          "LinuxFr");
    printf("       read: %zu KB of 195\n", in.consumed() / 1024);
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
  check(survivesTruncation(parseCertFr, "certfr.xml") && survivesTruncation(parseExploited, "exploited.json") &&
            survivesTruncation(parseLobsters, "lobsters.xml") && survivesTruncation(parseLinuxFr, "linuxfr.atom"),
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
}
