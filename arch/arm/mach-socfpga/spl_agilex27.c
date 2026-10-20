// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2025 Altera Corporation <www.altera.com>
 *
 */

#include <init.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <hang.h>
#include <spl.h>
#include <asm/arch/base_addr_soc64.h>
#include <asm/arch/agilex27-handoff.h>
#include <asm/arch/clock_manager.h>
#include <asm/arch/firewall.h>
#include <asm/arch/mailbox_s10.h>
#include <asm/arch/misc.h>
#include <asm/arch/reset_manager.h>
#include <asm/arch/system_manager.h>
#include <wdt.h>
#include <dm/uclass.h>

DECLARE_GLOBAL_DATA_PTR;

/* SecMgr TZ init: force TSN0/1/2 Non-Secure */
#define AGILEX27_SECMGR_TZ_INI_CTRL	0x091520D0U
#define AGILEX27_SECMGR_TZ_INI_EN	0x091520D4U
#define AGILEX27_TZ_TSN_ALL_MSK		0x00000070U  /* TSN0|TSN1|TSN2 */

/* CLKMGR / reset blocks for EMAC GMII-1G + RGMII */
#define AGILEX27_CLK_PERPLL_EN		(SOCFPGA_CLKMGR_ADDRESS + 0x0D0U)
#define AGILEX27_CLK_EMACCTL		(SOCFPGA_CLKMGR_ADDRESS + 0x100U)
#define AGILEX27_CLK_EXTCNTRST		(SOCFPGA_CLKMGR_ADDRESS + 0x124U)
#define AGILEX27_PER0MODRST		(SOCFPGA_RSTMGR_ADDRESS + 0x24U)
#define AGILEX27_EMAC0SEL_BIT		26U
#define AGILEX27_EMAC1SEL_BIT		27U
#define AGILEX27_EMAC2SEL_BIT		28U

/* HS SysMgr TBU — SECURE stream_ctrl must be written in SPL/EL3 */
#define AGILEX27_HS_SYSMGR		0x0D2B0000U
#define AGILEX27_XGMAC0_TBU_STASH	(AGILEX27_HS_SYSMGR + 0x500U)
#define AGILEX27_XGMAC0_TBU_STREAM_CTRL	(AGILEX27_HS_SYSMGR + 0x504U)
#define AGILEX27_XGMAC1_TBU_STASH	(AGILEX27_HS_SYSMGR + 0x50CU)
#define AGILEX27_XGMAC1_TBU_STREAM_CTRL	(AGILEX27_HS_SYSMGR + 0x510U)
#define AGILEX27_XGMAC2_TBU_STASH	(AGILEX27_HS_SYSMGR + 0x518U)
#define AGILEX27_XGMAC2_TBU_STREAM_CTRL	(AGILEX27_HS_SYSMGR + 0x51CU)
#define AGILEX27_TBU_STREAM_CTRL_DV	0x33U
#define AGILEX27_TBU_STASH_DV		0xFFC000ACU

/*
 * EMAC clock/reset + TZ SecMgr for cacheless NS DDR DMA.
 * TBU matches DV emac_ddr_hw_init(): STREAM_CTRL=0x33, stash=0xFFC000AC.
 * Stream ID left at reset (same as that DV function). TZ TSN stays NS.
 * Ported from spl_km.c. CORE2/CORE3/COMP0 counters are already programmed
 * by agilex27_clkmgr_emu_apply_clkmgr_top_bin1().
 */
static void agilex27_emac_ddr_hw_init(void)
{
	u32 val;

	/* Enable EMAC0/1/2 + PTP peripheral clocks */
	val = readl(AGILEX27_CLK_PERPLL_EN);
	val |= (1U << 0) | (1U << 1) | (1U << 2) | (1U << 3);
	writel(val, AGILEX27_CLK_PERPLL_EN);

	/*
	 * Force EMAC0/1/2 onto EMACA (RGMII 1G: ~250 MHz per bring-up table).
	 * For CONFIG_SOCFPGA_EMU_GMII_2P5G, VIP must supply PHY 312.5 MHz
	 * (USEFPGA=1 fabric path); EMACA select is N/A in that mode.
	 */
	val = readl(AGILEX27_CLK_EMACCTL);
	val &= ~((1U << AGILEX27_EMAC0SEL_BIT) |
		 (1U << AGILEX27_EMAC1SEL_BIT) |
		 (1U << AGILEX27_EMAC2SEL_BIT));
	writel(val, AGILEX27_CLK_EMACCTL);

	/* Release EMACA/EMACB/PTP counter resets */
	val = readl(AGILEX27_CLK_EXTCNTRST);
	val &= ~((1U << 0) | (1U << 1) | (1U << 2));
	writel(val, AGILEX27_CLK_EXTCNTRST);

	/* De-assert TSN0/1/2 + EMAC PTP module resets */
	val = readl(AGILEX27_PER0MODRST);
	val &= ~((1U << 0) | (1U << 1) | (1U << 2) | (1U << 22));
	writel(val, AGILEX27_PER0MODRST);

	/* TZ SecMgr: TSN0/1/2 Non-Secure (PROT[1]=1) */
	val = readl(AGILEX27_SECMGR_TZ_INI_CTRL);
	writel(val | AGILEX27_TZ_TSN_ALL_MSK, AGILEX27_SECMGR_TZ_INI_CTRL);
	val = readl(AGILEX27_SECMGR_TZ_INI_EN);
	writel(val | AGILEX27_TZ_TSN_ALL_MSK, AGILEX27_SECMGR_TZ_INI_EN);

	/* DV concurrent_alt_ddr TBU (ctrl is SECURE — EL3 only) */
	writel(AGILEX27_TBU_STREAM_CTRL_DV, AGILEX27_XGMAC0_TBU_STREAM_CTRL);
	writel(AGILEX27_TBU_STASH_DV, AGILEX27_XGMAC0_TBU_STASH);
	writel(AGILEX27_TBU_STREAM_CTRL_DV, AGILEX27_XGMAC1_TBU_STREAM_CTRL);
	writel(AGILEX27_TBU_STASH_DV, AGILEX27_XGMAC1_TBU_STASH);
	writel(AGILEX27_TBU_STREAM_CTRL_DV, AGILEX27_XGMAC2_TBU_STREAM_CTRL);
	writel(AGILEX27_TBU_STASH_DV, AGILEX27_XGMAC2_TBU_STASH);
	printf("AGILEX27 SPL: TBU xgmac0/1/2 STREAM_CTRL=0x%x stash=0x%08x\n",
	       AGILEX27_TBU_STREAM_CTRL_DV, AGILEX27_TBU_STASH_DV);

	/*
	 * Sysmgr HSP XGMAC PHY interface select (EL3, secure register).
	 * phy_intf_sel  [1:0]: 0=GMII/MII, 1=RGMII, 2=RMII, 3=RESET
	 * gmii_txclk_source [2]: 0=Clock Manager, 1=PHY phy_clk_tx_i
	 * XGMAC0 @ 0x0D2B006C, XGMAC1 @ 0x0D2B0074, XGMAC2 @ 0x0D2B007C
	 */
	if (IS_ENABLED(CONFIG_SOCFPGA_EMU_GMII_2P5G)) {
		/* GMII: phy_intf_sel=0 | gmii_txclk_source=1 (PHY 312.5 MHz) */
		writel(0x00000004, AGILEX27_HS_SYSMGR + 0x6CU);
		writel(0x00000004, AGILEX27_HS_SYSMGR + 0x74U);
		writel(0x00000004, AGILEX27_HS_SYSMGR + 0x7CU);
	} else {
		writel(0x00000001, AGILEX27_HS_SYSMGR + 0x6CU);
		writel(0x00000001, AGILEX27_HS_SYSMGR + 0x74U);
		writel(0x00000001, AGILEX27_HS_SYSMGR + 0x7CU);
	}

	/*
	 * HPS Pinmux: EMAC pads.
	 * Pins 12-23 → sel=0 (EMAC function).
	 * USEFPGA: 0 = HPS pads (RGMII 1G), 1 = FPGA fabric (GMII 2.5G).
	 */
	{
		int pi;

		for (pi = 12; pi <= 23; pi++)
			writel(0, 0x09166000 + (pi * 4));
	}
	if (IS_ENABLED(CONFIG_SOCFPGA_EMU_GMII_2P5G)) {
		writel(1, 0x09166424); /* EMAC0 use_fpga = 1 (fabric) */
		writel(1, 0x09166428); /* EMAC1 use_fpga = 1 (fabric) */
		writel(1, 0x0916642C); /* EMAC2 use_fpga = 1 (fabric) */
	} else {
		writel(0, 0x09166424); /* EMAC0 use_fpga = 0 (HPS IO) */
		writel(0, 0x09166428); /* EMAC1 use_fpga = 0 (HPS IO) */
		writel(0, 0x0916642C); /* EMAC2 use_fpga = 0 (HPS IO) */
	}
}

u32 reset_flag(u32 flag)
{
	/* Check rstmgr.stat for warm reset status */
	u32 status = readl(SOCFPGA_RSTMGR_ADDRESS);

	/* Check whether any L4 watchdogs or SDM had triggered warm reset */
	u32 warm_reset_mask = RSTMGR_L4WD_MPU_WARMRESET_MASK;

	if (status & warm_reset_mask)
		return 0;

	return 1;
}

static inline void enable_interleaving_normal_noncachable(void)
{
	u64 val;

	asm volatile("mrs	%0, S3_0_C15_C3_4\n"	/* Read CLUSTERECTLR */
		"orr	%0, %0, #1\n"		/* Set bit[0] */
		"msr	S3_0_C15_C3_4, %0\n"	/* Write back CLUSTERECTLR */
		"isb\n"				/* Synchronize context on sysreg write */
		: "=r"(val)
		:
		: "memory");
}

void board_init_f(ulong dummy)
{
	int ret;
	struct udevice *dev;

	/* Enable Async */
	asm volatile("msr daifclr, #4");

	enable_interleaving_normal_noncachable();

#ifdef CONFIG_SPL_BUILD
	spl_save_restore_data();
#endif

	ret = spl_early_init();
	if (ret)
		hang();

#if IS_ENABLED(CONFIG_AGILEX27_CLKMGR_MMIO_TRACE)
	/*
	 * MMIO_TRACE needs the console up before the CLKMGR handoff register
	 * writes so the trace is visible; the normal preloader_console_init()
	 * below runs after the clock driver probe.
	 */
	preloader_console_init();
#endif

	socfpga_get_sys_mgr_addr();
	socfpga_get_managers_addr();

	/* TODO ubootAgilex27 */
	// socfpga_pinmux_init();

	/* Ensure watchdog is paused when debugging is happening */
	writel(SYSMGR_WDDBG_PAUSE_ALL_CPU,
	       socfpga_get_sysmgr_addr() + SYSMGR_SOC64_WDDBG);

	timer_init();
	/* TODO ubootAgilex27 */
	// mbox_init();
	/* TODO ubootAgilex27 */
	// mbox_hps_stage_notify(HPS_EXECUTION_STATE_FSBL);

	/*
	 * Agilex 27 CLKMGR bring-up:
	 *
	 *   CONFIG_AGILEX27_CLKMGR_HANDOFF_EMBED_DEMO: binary blob via
	 *	clk_mgr_init_from_blob() (REG_ABS + KV_STRING parser).
	 *
	 *   No producer enabled: hang().
	 */
	if (IS_ENABLED(CONFIG_AGILEX27_CLKMGR_HANDOFF_EMBED_DEMO)) {
		clk_mgr_init_from_blob();
	} else {
		printf("AGILEX27: no CLKMGR handoff producer configured\n");
		hang();
	}
	ret = uclass_get_device(UCLASS_CLK, 0, &dev);
	if (ret) {
		debug("Clock init failed: %d\n", ret);
		hang();
	}

	/*
	 * Enable watchdog as early as possible before initializing other
	 * component. Watchdog need to be enabled after clock driver because
	 * it will retrieve the clock frequency from clock driver.
	 */
	if (CONFIG_IS_ENABLED(WDT))
		initr_watchdog();

	preloader_console_init();
	/* GMII 2.5G or RGMII is selected inside agilex27_emac_ddr_hw_init(). */
	agilex27_emac_ddr_hw_init();
	print_reset_info();

	cm_print_clock_quick_summary();

	/*
	 * Program the CCU master/region setup via the device tree.
	 */

	ret = uclass_get_device_by_name(UCLASS_NOP, "socfpga-ccu", &dev);
	if (ret) {
		printf("CCU settings init failed: %d\n", ret);
		hang();
	}

	if (IS_ENABLED(CONFIG_SPL_ALTERA_SDRAM)) {
		ret = uclass_get_device(UCLASS_RAM, 0, &dev);
		if (ret) {
			debug("DRAM init failed: %d\n", ret);
			hang();
		}
	}

#if 0
	ret = uclass_get_device_by_name(UCLASS_NOP, "socfpga-firewall-config", &dev);
	if (ret) {
		printf("HPS firewall settings init failed: %d\n", ret);
		hang();
	}

	ret = uclass_get_device(UCLASS_POWER_DOMAIN, 0, &dev);
	if (ret) {
		debug("PSS SRAM power-off failed: %d\n", ret);
		hang();
	}

	/*
	 * Set secure transaction for mmc, so ATF image from mmc can be loaded
	 * to secure region reserved for ATF in DDR.
	 */
	if (IS_ENABLED(CONFIG_SPL_MMC))
		writel(SECURE_TRANS_SET, SECURE_TRANS_REG);

	if (IS_ENABLED(CONFIG_SPL_MMC_HS400_SUPPORT)) {
		/* Below configuration for the data strobe pull down need to be removed
		 * once eMMC GHRD is updated.
		 */
		printf("%s %d Set data strobe 20k ohm pull down\n", __func__, __LINE__);
		writel(0x94, 0x10D1322C);
	}

	if (IS_ENABLED(CONFIG_CADENCE_QSPI))
		mbox_qspi_open();

	/* Enable non secure access to ocram */
	clrbits_le32(SOCFPGA_OCRAM_FIREWALL_ADDRESS + 0x18, BIT(0));
#endif
}
