#pragma once
#include <string>

namespace feeds {

// Remplace les entités XML (&amp; &#233; &#xe9; …).
std::string decodeEntities(const std::string &in);
// Ne garde que les caractères présents dans les polices et normalise les espaces.
std::string displayable(const std::string &utf8);
// « Fri, 24 Jul 2015 … » ou « 2015-07-24T… » vers 20150724 ; 0 si illisible.
int parseDate(const char *text);
std::string shortDate(int date);  // 24/07
std::string longDate(int date);   // vendredi 24 juillet

}  // namespace feeds
