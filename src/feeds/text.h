// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace feeds {

// Replaces XML entities (&amp; &#233; &#xe9; …).
std::string decodeEntities(const std::string &in);
std::string escapeHtml(const std::string &text);
// Keeps only the characters present in the fonts and normalizes spaces.
std::string displayable(const std::string &utf8);
// "Fri, 24 Jul 2015 …" or "2015-07-24T…" to 20150724; 0 if unreadable.
int parseDate(const char *text);
std::string shortDate(int date);  // 24 Jul
std::string longDate(int date);   // Friday 24 July

}  // namespace feeds
