// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Simulator commands, shared by the scenarios (one test_*.cpp file per app).
// Each scenario starts from the home screen and returns to it.

extern int refreshes;    // panel refreshes since the start
extern bool homeFlag;    // set to true: press of the home touch key
extern bool sideFlag;    // set to true: short press of the side button
extern long liveBlocks;  // live allocations, to detect leaks

// Careful transitions asked for.
extern int qualityRequests;

void run(int ms);
void tap(int x, int y, int holdMs = 100, int waitMs = 200);
void drag(int x1, int y1, int x2, int y2);
void touch(bool down, int x, int y);  // without letting the time go by
void finishSync(const char *error);   // of the feeds; empty: with fresh data
bool shows(const char *text);         // a displayed label contains this text
void save(const char *name);          // capture to sim/out/<name>.pgm
void check(bool ok, const char *what);

void testReader();
void testMesh();
void testPower();
void testSleep();
void testGps();
void testGpsBoard();
void testHike();
void testStability();
void gpsShot(const char *name,
             const char *app = "gps");  // capture of the GPS app; fails if a text is cut or overlaps another
