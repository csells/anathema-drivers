#include "ure_power.h"
#include <cassert>
#include <cstdio>

int main() {
    UrePower pm{};
    assert(pm.available() && !pm.up() && !pm.takeRestart());
    assert(pm.down(true) && !pm.available() && !pm.down(false));
    assert(!pm.takeRestart() && pm.drained(true, true, 0, 32, 32));
    assert(pm.up() && !pm.up() && pm.takeRestart() && !pm.takeRestart());
    pm.initialized(false);
    assert(pm.needsInit && !pm.restores && pm.errors == 1);
    pm.initialized(true);
    assert(!pm.needsInit && pm.restores == 1 && pm.downs == 1 && pm.resumes == 1);

    // Family disable on either side of power down cancels automatic restart.
    pm.disable();
    assert(pm.down(false) && pm.up() && !pm.takeRestart() && pm.needsInit);
    assert(pm.down(true));
    pm.disable();
    assert(pm.up() && !pm.takeRestart());
    assert(pm.down(true) && pm.up());
    pm.initialized(true); // Family enable won the race with the queued kick.
    assert(!pm.takeRestart());
    assert(pm.down(true) && pm.up() && pm.down(false) && pm.up());
    assert(pm.takeRestart()); // Second sleep before the kick ran.

    assert(!pm.drained(false, true, 0, 32, 32));
    assert(!pm.drained(true, false, 0, 32, 32));
    assert(!pm.drained(true, true, 1, 32, 32));
    assert(!pm.drained(true, true, 0, 31, 32));
    assert(pm.drainFailed && pm.errors == 5);
    assert(pm.drained(true, true, 0, 32, 32) && !pm.drainFailed);
    assert(pm.down(true));
    pm.detach();
    assert(!pm.available() && !pm.up() && !pm.takeRestart());
    puts("ure power ordering and transfer drain: ok");
}
