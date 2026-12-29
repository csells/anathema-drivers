/*
 * Which registers a card of the AX210's boot is started, fed and stopped with: the AX210 and the BE200 have most of them
 * in different places (the driver's own source on kit.h). Expected values: Linux 6.12 iwlwifi, for IWL_DEVICE_FAMILY_BZ
 * and what is below it.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include "../../src/iwl/IwlBackend.cpp"
#include "fake_card.h"
#include <sys/wait.h>
#include <unistd.h>

static int bad;
static const char *card;
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("FAIL %s: ", card); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t reg(uint32_t r) { uint32_t v; memcpy(&v, kitRegs + r, 4); return v; }
static void put(uint32_t r, uint32_t v) { memcpy(kitRegs + r, &v, 4); }

static void run(const FakeCard &c)
{
	static const uint8_t mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
	const bool bz = c.device == 0x272b;
	FakeClient cl;
	IOPCIDevice *pci = fakePci(c);
	auto *b = (IwlBackend *)anxwifi_intel_create((IOService *)pci, (OSObject *)pci, &cl);
	if (!b) { bad++; printf("no backend: %s", kitLastLog); return; }
	CHECK(b->bz == bz && b->gen3, "wrong transport");

	/* reset and start */
	put(0x020, 0); put(0x1c80, 0); put(0x460, 0); put(0x02c, 0);
	CHECK(b->transInit(), "no start: %s", kitLastLog);
	CHECK(!memcmp(b->mac, mac, 6), "address %02x:%02x:%02x:%02x:%02x:%02x", b->mac[0], b->mac[1], b->mac[2], b->mac[3], b->mac[4], b->mac[5]);
	CHECK((reg(0x020) != 0) == !bz, "CSR_RESET 0x%x", reg(0x020));
	CHECK(!bz || (reg(0x024) & 0x80000040) == 0x80000040, "CSR_GP_CNTRL 0x%x: no reset or no MAC_INIT", reg(0x024));
	CHECK(bz || (reg(0x024) & 0x4), "CSR_GP_CNTRL 0x%x: no INIT_DONE", reg(0x024));
	CHECK(b->dataBc.len >= (bz ? 8192u : 2048u), "byte count table of %u bytes", (unsigned)b->dataBc.len);
	CHECK(reg(0x02c) == (bz ? 0x01010101u : 0), "CSR_FUNC_SCRATCH 0x%x", reg(0x02c));
	CHECK(!!(reg(0x024) & 1u << 7) == bz, "CSR_GP_CNTRL 0x%x: ROM_START", reg(0x024));
	CHECK(((reg(HBUS_TARG_PRPH_WADDR) & 0xffffff) == UREG_CPU_INIT_RUN + IWL_GEN3_UMAC_PRPH_OFFSET) == !bz, "the last peripheral write is to 0x%x",
	    reg(HBUS_TARG_PRPH_WADDR));

	/* the receive ring: its write index, and who filled what */
	const uint32_t idx = b->rxWidx();
	CHECK(idx, "nothing given to the card");
	CHECK(reg(bz ? 0x460 : 0x1c80) == (bz ? 512u << 16 | idx : idx), "write index 0x%x / 0x%x", reg(0x460), reg(0x1c80));
	CHECK(!reg(bz ? 0x1c80 : 0x460), "the other family's write index is written");
	uint8_t *used = b->rxUsed.va;
	memset(used, 0, 64);
	if (bz) { used[4] = 0x23; used[5] = 0x01; } else { used[32 + 4] = 0x23; used[32 + 5] = 0x01; }
	CHECK(b->rxVid(1) == 0x123, "buffer %u in position 1", b->rxVid(1));

	/* a firmware error has another bit */
	CHECK(b->swErrCause() == 1u << (bz ? 5 : 25), "error cause 0x%x", b->swErrCause());
	b->watchErrors();
	CHECK((b->hwErrOn & b->swErrCause()) && !(reg(CSR_MSIX_HW_INT_MASK_AD) & b->swErrCause()), "the error cause is not enabled: 0x%x", b->hwErrOn);

	/* the version of PHY_CONTEXT_CMD that is sent: 4, or what the firmware names if the bytes are known to be the same */
	static const uint8_t say[][2] = { { 3, 4 }, { 4, 4 }, { 5, 5 }, { 6, 6 }, { 7, 4 }, { 99, 4 } };
	for (auto &s : say) {
		uint8_t e[4] = { PHY_CONTEXT_CMD, LONG_GROUP, s[0], 0 };
		b->fw.cmd_ver = e; b->fw.cmd_ver_len = 4;
		CHECK(b->phyCmdVersion() == s[1], "PHY_CONTEXT_CMD %u for a firmware with %u", b->phyCmdVersion(), s[0]);
		b->fw.cmd_ver = nullptr; b->fw.cmd_ver_len = 0;
	}

	/* stop */
	b->alive = true; b->fwDead = false;
	put(0x130, 0); put(HBUS_TARG_PRPH_WADDR, 0);
	b->gen3StopHandshake();
	CHECK(!!reg(0x130) == bz && !!reg(HBUS_TARG_PRPH_WADDR) == !bz, "doorbell 0x%x / peripheral 0x%x", reg(0x130), reg(HBUS_TARG_PRPH_WADDR));
	/* the way to the NIC's own registers */
	put(0x024, reg(0x024) & ~(1u << 3 | 1u << 21));
	CHECK(b->grabNic() && !!(reg(0x024) & 1u << 21) == bz && !!(reg(0x024) & 1u << 3) == !bz, "CSR_GP_CNTRL 0x%x: access asked", reg(0x024));
	b->releaseNic();
	CHECK(!(reg(0x024) & (1u << 3 | 1u << 21)), "CSR_GP_CNTRL 0x%x: access kept", reg(0x024));
	put(0x024, reg(0x024) & ~(1u << 29));
	b->transStop();
	CHECK(!!(reg(0x024) & 1u << 29) == bz, "CSR_GP_CNTRL 0x%x: the bus master", reg(0x024));
	CHECK(!(reg(0x024) & (bz ? 1u << 6 : 1u << 2)), "CSR_GP_CNTRL 0x%x: still initialised", reg(0x024));
}

int main()
{
	int all = 0;
	for (auto &c : kCards) {
		if (c.device != 0x2725 && c.device != 0x272b) continue;
		fflush(stdout);
		pid_t kid = fork();
		if (!kid) { card = c.name; alarm(60); run(c); fflush(stdout); _exit(bad != 0); }
		int st = 0;
		waitpid(kid, &st, 0);
		if (st) { all++; printf("FAIL %s: status 0x%x\n", c.name, st); }
	}
	printf("test_transport: %s\n", all ? "FAILED" : "ok");
	return all != 0;
}
