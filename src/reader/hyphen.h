#pragma once
// Césure française par la méthode de Liang, avec les motifs de TeX.
#include <stddef.h>
#include <stdint.h>

namespace reader {

static constexpr size_t kMaxHyphenWord = 40;

// `word` : lettres et apostrophes seulement. cuts[i] devient vrai si on peut couper avant word[i].
// Laisse au moins deux lettres avant la coupure et trois après.
void hyphenateFrench(const uint32_t *word, size_t size, bool *cuts);

// Lettre reconnue par la césure (ou apostrophe).
bool isWordLetter(uint32_t cp);

}  // namespace reader
