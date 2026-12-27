// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace feeds {

// The Markdown of the CERT-FR alerts: titles, lists, code, quotes, bold, links (their text only). The HTML tags it
// contains are kept: the result is for the reading engine, which ignores what it does not know.
std::string markdownToHtml(const std::string &markdown);

}  // namespace feeds
