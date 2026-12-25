#pragma once
// Allocateur du simulateur : compte les blocs vivants, pour détecter les fuites entre apps.
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *sim_malloc(size_t size);
void sim_free(void *ptr);
void *sim_realloc(void *ptr, size_t size);
#ifdef __cplusplus
}
#endif
