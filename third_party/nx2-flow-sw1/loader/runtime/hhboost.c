// The docked speeds in handheld, on a charger only (game.cfg handheldboost=on, the overlay's row "Docked speeds in handheld").
//
// A program says which of the system's own configurations it wants in each mode, and the system runs it on that one: handheld is given
// 0x30001 here, what the system itself uses docked. No clock is set by hand, so nothing is left behind: the system drops it as the
// program ends, crashes or goes to the background, and its own care of the heat goes on.
//
// On the battery it makes things worse, seen on the console on 2026-12-14: the processor fell from 1100 to 490 MHz. Others measured the
// same (kaiDockPerf, KaiKart): on the battery the console halves the processor's real speed while the graphics processor or the memory
// run above handheld's. So it is asked for only while a charger gives enough, and taken back:
//  - within half a second of the charger going (or of the console being docked, where it is not needed);
//  - at 75 degrees, until it is under 65 again;
//  - when the processor is found far slower than it should be all the same: then not again until the charger is taken off and put back.
// Docked it has nothing to give: the console is on those speeds already. Nintendo's own "Handheld Mode Boost" (system version 22.0.0 and
// later, Switch games only) works on the battery, and by what isn't known: of every number asked (2026-12-14, over a Switch 2 game) only 0x30000 to
// 0x30005 are configurations, and none is a faster graphics processor without 0x30001's (2 to 5: the graphics processor at 300 MHz).
// What was there before (the game's own, 0x20003) is what it is put back to. A game may say its own again at any time: looked at each round.
#include <string.h>

#include <switch.h>

#include "nx2.h"
#include "hhboost.h"

int nx2_hhboost;
int nx2_hhboost_state = HH_OFF;

void nx2_hhboost_step(int handheld) {
    enum { DOCKED_SPEEDS = 0x30001, HOT = 75, COOL = 65, SLOW_MHZ = 750, SLOW_ROUNDS = 4, SETTLE_ROUNDS = 4, MINUTE = 120 };
    static int ready = -1, warm = -1, hot, slow, stopped, refused, said;
    static u32 before, rounds;
    static u64 last;
    static TsSession sensor;
    const u64 now = armGetSystemTick();
    if (last && armTicksToNs(now - last) < 500000000ull) return;
    last = now;
    if (!nx2_hhboost && !before) {
        nx2_hhboost_state = HH_OFF, stopped = 0;
        return;
    }
    if (ready < 0) {
        ready = R_SUCCEEDED(apmInitialize()) && R_SUCCEEDED(psmInitialize());
        warm = R_SUCCEEDED(tsInitialize()) && R_SUCCEEDED(tsOpenSession(&sensor, TsDeviceCode_LocationExternal));
        nx2_log("[boost] the charger %s be asked about, the temperature %s\n", ready ? "can" : "can't", warm ? "can" : "can't");
    }
    PsmChargerType charger = PsmChargerType_Unconnected;
    bool enough = false;
    float heat = 0;
    if (!ready || R_FAILED(psmGetChargerType(&charger)) || R_FAILED(psmIsEnoughPowerSupplied(&enough))) enough = false;
    const int powered = enough && charger == PsmChargerType_EnoughPower;
    if (warm && R_SUCCEEDED(tsSessionGetTemperature(&sensor, &heat))) hot = hot ? heat >= COOL : heat >= HOT;
    if (!powered) stopped = 0;

    const u32 mhz = nx2_cpu_mhz();
    if (before && powered && handheld == 1 && ++rounds > SETTLE_ROUNDS) {
        slow = mhz && mhz < SLOW_MHZ ? slow + 1 : 0;
        if (slow >= SLOW_ROUNDS) stopped = 1;
    }
    const int state = !nx2_hhboost ? HH_OFF : !ready || refused ? HH_REFUSED : handheld != 1 ? HH_DOCKED : !powered ? HH_NO_CHARGER : stopped ? HH_SLOWED : hot ? HH_HOT : HH_ON;
    const int changed = state != nx2_hhboost_state;

    u32 at = 0;
    if ((state == HH_ON || before) && R_SUCCEEDED(apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &at))) {
        const u32 want = state == HH_ON ? DOCKED_SPEEDS : before;
        Result rc = 0;
        if (state == HH_ON && !before) before = at == DOCKED_SPEEDS ? 0x20003 : at, rounds = slow = 0;
        if (at != want) rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, want);
        if (R_FAILED(rc)) {
            if (state == HH_ON) refused = 1, before = 0;  // (nothing was changed; one not put back is tried again next round)
        } else if (state != HH_ON) before = 0;
        if (at != want && said < 60) said++, nx2_log("[boost] the configuration for handheld was %x, %x asked (%x)\n", (u64)at, (u64)want, (u64)rc);
    }
    nx2_hhboost_state = refused && nx2_hhboost ? HH_REFUSED : state;
    if ((changed || (before && rounds % MINUTE == MINUTE - 1)) && said < 200)
        said++, nx2_log("[boost] state %u; charger %u, enough %u; %u degrees; the processor at %u MHz\n", (u64)nx2_hhboost_state, (u64)charger, (u64)enough, (u64)(heat > 0 ? heat : 0), (u64)mhz);
}
