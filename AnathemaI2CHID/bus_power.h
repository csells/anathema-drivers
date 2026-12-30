#pragma once
#include "i2chid.h"

// Hold the bus lock for admission and for the entire transfer. The work
// loop serializes timer and interrupt sources, but not client HID requests.
struct HidBusPower {
    bool blocked;
    unsigned downs, resumes, failures;

    static bool accessible(uint16_t command, bool hasPM, uint16_t pmcsr) {
        return command != 0xffff && (command & 2) && (!hasPM || !(pmcsr & 3));
    }

    bool transfer(DWBus *bus, uint8_t address, const uint8_t *w, size_t wn,
                  uint8_t *r, size_t rn) const {
        return !blocked && dw_init(bus, address) && dw_transfer(bus, w, wn, r, rn);
    }
    static bool command(DWBus *bus, uint8_t address, uint16_t reg, uint8_t arg, uint8_t op) {
        uint8_t bytes[4] = {(uint8_t)reg, (uint8_t)(reg >> 8), arg, op};
        return dw_init(bus, address) && dw_transfer(bus, bytes, 4, nullptr, 0);
    }
    template<class SleepDevices>
    bool pause(DWBus *bus, SleepDevices sleepDevices) {
        if (blocked) return false;
        blocked = true;
        ++downs;
        // Disable the controller even if a child failed to acknowledge.
        bool ok = sleepDevices();
        if (dw_r(bus, DW_COMP_TYPE) != DW_MAGIC || !dw_enable(bus, 0)) ok = false;
        if (!ok) ++failures;
        return ok;
    }
    template<class Restore>
    bool resume(DWBus *bus, Restore restore) {
        if (!blocked) return false;
        if (dw_r(bus, DW_COMP_TYPE) != DW_MAGIC) {
            ++failures;
            return false;
        }
        if (!restore()) {
            if (dw_r(bus, DW_COMP_TYPE) == DW_MAGIC) dw_enable(bus, 0);
            ++failures;
            return false;
        }
        ++resumes;
        blocked = false;
        return true;
    }
};
