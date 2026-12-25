// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Simulator commands, shared by the scenarios (one test_*.cpp file per app).
// Each scenario starts from the home screen and returns to it.

extern int refreshes;    // panel refreshes since the start
extern bool homeFlag;    // set to true: press of the home touch key
extern bool sideFlag;    // set to true: short press of the side button
extern long liveBlocks;  // live allocations, to detect leaks

void run(int ms);
void tap(int x, int y, int holdMs = 100, int waitMs = 200);
bool shows(const char *text);  // a displayed label contains this text
void save(const char *name);   // capture to sim/out/<name>.pgm
void check(bool ok, const char *what);

void testReader();
void testMesh();
void testPower();
void testSleep();
void testGps();
void testGpsBoard();
void gpsShot(const char *name);  // capture of the GPS app; fails if a text is cut or overlaps another
