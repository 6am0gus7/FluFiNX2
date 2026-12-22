// The docked speeds in handheld, on a charger only: hhboost.c.
#pragma once
#include <switch.h>

enum { HH_OFF, HH_ON, HH_DOCKED, HH_NO_CHARGER, HH_HOT, HH_SLOWED, HH_REFUSED };
extern int nx2_hhboost;        // asked for (game.cfg, the overlay)
extern int nx2_hhboost_state;  // and what came of it, one of the above
void nx2_hhboost_step(int handheld);  // (the log's thread, each round: it looks each half second; handheld as nx2_handheld)
u32 nx2_cpu_mhz(void);                // (nvnwatch.c: the processor's real speed, timed)
