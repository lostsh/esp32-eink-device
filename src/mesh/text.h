#pragma once
#include <stddef.h>

namespace messaging {

// Copie un texte reçu par radio, donc hostile : octets invalides remplacés par « ? », sauts de
// ligne par des espaces, caractères invisibles retirés, coupe entre deux caractères.
// `size` compte le zéro final. Renvoie la longueur écrite.
size_t clean(char *out, size_t size, const char *in);

}  // namespace messaging
