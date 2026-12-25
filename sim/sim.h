#pragma once
// Commandes du simulateur, partagées par les scénarios (un fichier test_*.cpp par app).
// Chaque scénario part de l'accueil et y revient.

extern int refreshes;     // rafraîchissements de la dalle depuis le début
extern bool homeFlag;     // mettre à vrai : appui sur le bouton home
extern long liveBlocks;   // allocations en cours, pour détecter les fuites

void run(int ms);
void tap(int x, int y, int holdMs = 100, int waitMs = 200);
bool shows(const char *text);   // un label affiché contient ce texte
void save(const char *name);    // capture dans sim/out/<name>.pgm
void check(bool ok, const char *what);

void testReader();
void testMesh();
void testPower();
