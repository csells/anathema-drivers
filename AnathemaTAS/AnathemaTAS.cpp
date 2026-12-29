// AnathemaTAS: the speaker amplifiers of laptops with two TAS2781 (ACPI TIAS2781) behind the audio codec. AnathemaHDA
// plays into the codec's speaker pin; without this the amplifiers stay off and the speakers silent.
//   - takes the Intel I2C controller that ACPI puts them on (AnathemaI2CHID leaves it alone: no HID device there)
//   - waits for the two files of its laptop model (tas.h), read from the installed system by shared/fw_file.h
//   - loads them, and switches the amplifiers on while AnathemaHDA's output runs
// Not done: the maker's measurements of each single speaker, which some laptops keep in UEFI variables. The files' own
// values are used, as Linux does when it finds none.
// Boot argument antas=0 leaves the amplifiers alone. "AnathemaTAS state" in the registry says how far it came.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <pexpert/pexpert.h>
#include "i2chid.h"
#include "fw_file.h"
#include "speakers.h"
#include "tas.h"

#define LOG(fmt, ...) IOLog("AnathemaTAS: " fmt "\n", ##__VA_ARGS__)

class AnathemaTAS : public IOService {
    OSDeclareDefaultStructors(AnathemaTAS)
    IOPCIDevice *pci;
    IOMemoryMap *map;
    IORegistryEntry *node, *amps;       // the controller and the amplifiers in the ACPI plane
    IOLock *lock;                       // over the bus and what follows
    DWBus bus;
    DWTiming timing;
    Tas tas;
    bool ready, asleep, playing;

    static uint32_t mmioRead(void *c, uint32_t r) { return *(volatile uint32_t *)(((AnathemaTAS *)c)->map->getVirtualAddress() + r); }
    static void mmioWrite(void *c, uint32_t r, uint32_t v) { *(volatile uint32_t *)(((AnathemaTAS *)c)->map->getVirtualAddress() + r) = v; }
    static void mmioDelay(void *, uint32_t us) { IODelay(us); }
    static uint32_t cfgRead(void *d, int r) { return ((IOPCIDevice *)d)->configRead32((UInt8)r); }
    static void cfgWrite(void *d, int r, uint32_t v) { ((IOPCIDevice *)d)->configWrite32((UInt8)r, v); }
    static void cfgWait(void *, uint32_t us) { IOSleep(us / 1000); }

    static bool busWrite(void *c, uint8_t address, const uint8_t *d, size_t n) {
        AnathemaTAS *t = (AnathemaTAS *)c;
        return dw_init(&t->bus, address) && dw_transfer(&t->bus, d, n, nullptr, 0);
    }
    static bool busRead(void *c, uint8_t address, uint8_t reg, uint8_t *v) {
        AnathemaTAS *t = (AnathemaTAS *)c;
        return dw_init(&t->bus, address) && dw_transfer(&t->bus, &reg, 1, v, 1);
    }
    static void busSleep(void *, uint32_t ms) { IOSleep(ms); }

    static OSObject *evaluate(IORegistryEntry *e, const char *method) {
        OSObject *o = nullptr;
        if (e && e->metaCast("IOACPIPlatformDevice")) static_cast<IOACPIPlatformDevice *>(e)->evaluateObject(method, &o);
        return o;
    }

    bool say(const char *s) {
        setProperty("AnathemaTAS state", s);
        if (pci) pci->setProperty("AnathemaTAS state", s);
        LOG("%s", s);
        return false;
    }

    /* the amplifiers' node, if ACPI has one below this controller: the device on the PCI root with its _ADR */
    bool findAmps() {
        const IORegistryPlane *plane = IORegistryEntry::getPlane("IOACPIPlane");
        if (!plane || pci->getBusNumber()) return false;
        const uint64_t address = (uint64_t)pci->getDeviceNumber() << 16 | pci->getFunctionNumber();
        const OSSymbol *id = OSSymbol::withCString("TIAS2781");
        IORegistryIterator *it = IORegistryIterator::iterateOver(plane, kIORegistryIterateRecursively);
        while (IORegistryEntry *e = it && id && !amps ? it->getNextObject() : nullptr) {
            if (!e->compareName(const_cast<OSSymbol *>(id))) continue;
            IORegistryEntry *parent = e->copyParentEntry(plane);
            OSObject *o = parent ? parent->copyProperty("_ADR") : nullptr;
            if (!OSDynamicCast(OSNumber, o)) { OSSafeReleaseNULL(o); o = evaluate(parent, "_ADR"); }
            OSNumber *adr = OSDynamicCast(OSNumber, o);
            if (adr && adr->unsigned64BitValue() == address) { e->retain(); amps = e; node = parent; parent = nullptr; }
            OSSafeReleaseNULL(o);
            OSSafeReleaseNULL(parent);
        }
        OSSafeReleaseNULL(it);
        OSSafeReleaseNULL(id);
        return amps != nullptr;
    }

    bool addresses() {
        OSObject *o = evaluate(amps, "_CRS");
        OSData *crs = OSDynamicCast(OSData, o);
        const int n = crs ? tas_addresses((const uint8_t *)crs->getBytesNoCopy(), crs->getLength(), tas.address, kTasAmps) : 0;
        OSSafeReleaseNULL(o);
        return n == kTasAmps;
    }

    /* the files for this model in memory? If not, the controller is matched again once they are */
    bool files() {
        char model[16] = "";
        OSObject *o = evaluate(amps, "_SUB");
        OSString *s = OSDynamicCast(OSString, o);
        OSData *d = OSDynamicCast(OSData, o);
        char sub[16] = "";
        if (s) strlcpy(sub, s->getCStringNoCopy(), sizeof(sub));
        else if (d) memcpy(sub, d->getBytesNoCopy(), d->getLength() < sizeof(sub) ? d->getLength() : sizeof(sub) - 1);
        OSSafeReleaseNULL(o);
        if (!tas_file(sub, model)) return say("the laptop's model (_SUB) is not known");
        const char *const want[2] = {"TIAS2781RCA2.bin", model};
        if (anx_fw_pin_index(model) < 0) {
            char text[96];
            snprintf(text, sizeof(text), "no settings for this laptop: %s is not in the list", model);
            return say(text);
        }
        if (!anx_fw_need(want, 2)) return say("waiting for its firmware");
        return anx_fw_get(want[0], &tas.rca, &tas.rcaSize) && anx_fw_get(want[1], &tas.dsp, &tas.dspSize);
    }

    void readTiming() {
        static const char *const methods[2] = {"SSCN", "FMCN"};
        for (int i = 0; i < 2; i++) {
            OSObject *o = evaluate(node, methods[i]);
            OSArray *a = OSDynamicCast(OSArray, o);
            OSNumber *n[3] = {};
            for (unsigned k = 0; a && k < 3 && k < a->getCount(); k++) n[k] = OSDynamicCast(OSNumber, a->getObject(k));
            if (n[0] && n[1]) {
                (i ? timing.fs_hcnt : timing.ss_hcnt) = (uint16_t)n[0]->unsigned32BitValue();
                (i ? timing.fs_lcnt : timing.ss_lcnt) = (uint16_t)n[1]->unsigned32BitValue();
                if (i && n[2]) timing.sda_hold = n[2]->unsigned32BitValue();
            }
            OSSafeReleaseNULL(o);
        }
    }

    void wakeController() {
        UInt8 pm = 0;
        OSObject *o = evaluate(node, "_PS0");
        OSSafeReleaseNULL(o);
        if (pci->findPCICapability(kIOPCICapabilityIDPowerManagement, &pm)) lpss_wake(cfgRead, cfgWrite, cfgWait, pci, pm);
        pci->setMemoryEnable(true);
        pci->setBusMasterEnable(true);
    }
    /* Intel's private registers: the function out of reset */
    void leaveReset() {
        if (map->getLength() < 0x208) return;
        mmioWrite(this, 0x204, 0);
        IODelay(10);
        mmioWrite(this, 0x204, 7);
    }

    /* with the lock held */
    void follow() {
        OSObject *o = getResourceService()->copyProperty(kAnaSpeakersPlay);
        playing = o == kOSBooleanTrue;
        OSSafeReleaseNULL(o);
        if (ready && !asleep && !tas_play(&tas, playing)) {
            ready = tas_set_up(&tas) && tas_play(&tas, playing);        // once more from the beginning
            say(ready ? "working (set up again)" : "the amplifiers no longer answer, switched off");
        }
    }

public:
    bool start(IOService *provider) override {
        int on = 1;
        PE_parse_boot_argn("antas", &on, sizeof(on));
        pci = OSDynamicCast(IOPCIDevice, provider);
        if (!on || !pci) return false;
        OSDictionary *m = resourceMatching("ACPI");         // the whole namespace is there
        IOService *acpi = m ? waitForMatchingService(m, 10ULL * 1000 * 1000 * 1000) : nullptr;
        OSSafeReleaseNULL(acpi);
        OSSafeReleaseNULL(m);
        if (!findAmps()) return false;                      // some other I2C controller
        if (!IOService::start(provider)) return false;
        if (!addresses()) return say("not two amplifiers, left alone");
        if (!files()) { anxFwAwait(provider, "AnathemaTAS"); return false; }
        tas.bus = {busWrite, busRead, busSleep, this};
        if (!tas_check(&tas)) return say("the firmware is not what it should be, left alone");

        lock = IOLockAlloc();
        if (!lock) return false;
        wakeController();
        map = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0);
        if (!map) return say("its registers can't be mapped");
        leaveReset();
        bus = {mmioRead, mmioWrite, mmioDelay, this, &timing};
        readTiming();
        if (dw_r(&bus, DW_COMP_TYPE) != DW_MAGIC) return say("no DesignWare controller there");
        if (!tas_set_up(&tas)) return say("the amplifiers did not take their firmware, switched off");
        IOLockLock(lock);
        ready = true;
        IOLockUnlock(lock);
        char text[64];
        snprintf(text, sizeof(text), "working, amplifiers at 0x%x and 0x%x", tas.address[0], tas.address[1]);
        say(text);

        static IOPMPowerState states[2] = {
            {kIOPMPowerStateVersion1, 0, 0, 0},
            {kIOPMPowerStateVersion1, kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn},
        };
        PMinit();
        provider->joinPMtree(this);
        registerPowerDriver(this, states, 2);
        makeUsable();
        registerService();
        // first to be found, then to look whether something plays already: AnathemaHDA does it the other way round
        getResourceService()->setProperty(kAnaSpeakerAmp, this);
        IOLockLock(lock);
        follow();
        IOLockUnlock(lock);
        return true;
    }

    IOReturn callPlatformFunction(const char *name, bool wait, void *a, void *b, void *c, void *d) override {
        if (strcmp(name, kAnaSpeakersPlay)) return IOService::callPlatformFunction(name, wait, a, b, c, d);
        IOLockLock(lock);
        follow();
        IOLockUnlock(lock);
        return kIOReturnSuccess;
    }

    IOReturn setPowerState(unsigned long state, IOService *) override {
        IOLockLock(lock);
        if (!state && !asleep) {
            if (ready) tas_play(&tas, false);
            asleep = true;
        } else if (state && asleep) {
            wakeController();
            leaveReset();
            asleep = false;
            ready = tas_set_up(&tas);
            if (!ready) say("the amplifiers did not come back after sleep");
            follow();
        }
        IOLockUnlock(lock);
        return IOPMAckImplied;
    }

    void stop(IOService *provider) override {
        getResourceService()->removeProperty(kAnaSpeakerAmp);
        if (lock) {
            IOLockLock(lock);
            if (ready && !asleep) tas_reset(&tas);
            ready = false;
            IOLockUnlock(lock);
            PMstop();
        }
        IOService::stop(provider);
    }
    void free() override {
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(amps);
        OSSafeReleaseNULL(node);
        if (lock) IOLockFree(lock);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(AnathemaTAS, IOService)
