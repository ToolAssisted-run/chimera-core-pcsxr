/* cinterface.c - PCSX-Reloaded (PlayStation) behind the Chimera miniBox guest ABI.
 *
 * Compiles identically for the sandboxed guest (core.wbx, miniBox emulibc) and
 * for the native reference driver (run-native, native-shim/emulibc.h), so the
 * core equivalence gate compares the exact same adapter and emulator sources.
 */
#include <emulibc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <waterbox_settings.h>
#include <waterbox_slots.h>

#include "psxcommon.h"
#include "r3000a.h"
#include "psxmem.h"
#include "psxcounters.h"
#include "plugins.h"
#include "cdrom.h"
#include "cdriso.h"
#include "sio.h"
#include "misc.h"
#include "pcsxr_bridge.h"

/* Ready-made Chimera windows (Export Save Data + CPU Registers) built on our
 * exports below. State stays in invisible memory. */
#define WBX_WINDOWS_IMPLEMENTATION
#include <waterbox_windows.h>

#define TEXT_ARG "\x1f"

static char g_loadError[512];
static int g_inited = 0;

/* ---- Disc swap list & tray state (all in visible guest memory -> savestated) ---- */
#define MAX_DISCS 8
static char g_discs[MAX_DISCS][256];
static int g_discCount = 0;
static int g_discIndex = 0;    /* disc currently inserted (-1 when tray open) */
static int g_discSelected = 0; /* disc selected for next tray close */
static uint8_t g_prevDiscBtn[2];
static uint8_t g_trayWasOpen = 0;
static int g_isExe = 0;

/* ---- Memory card pool & live swap state (visible guest memory -> savestated) ---- */
#define MAX_CARDS 8
static int g_memcard1Enabled = 1;
static int g_memcard2Enabled = 0;
static char g_cardPoolName[MAX_CARDS][256];
static uint8_t *g_cardPoolData[MAX_CARDS];
static int g_cardPoolCount = 0;
static int g_slotSelected[2] = { -1, -1 };
static int g_slotInserted[2] = { -1, -1 };
static uint8_t g_slotWasEjected[2] = { 0, 0 };
static uint8_t g_slotPrevBtn[2][2] = { { 0, 0 }, { 0, 0 } };
static int g_biosHle = 0;
static int g_pad1Type = PCSXR_PAD_DIGITAL;
static int g_pad2Type = PCSXR_PAD_NONE;

static void sync_slot_to_pool(int slot)
{
	if (slot < 0 || slot > 1) return;
	int idx = g_slotInserted[slot];
	if (idx >= 0 && idx < g_cardPoolCount && g_cardPoolData[idx])
		memcpy(g_cardPoolData[idx], slot == 0 ? Mcd1Data : Mcd2Data, MCD_SIZE);
}

static void load_card_file_into_buf(const char *path, uint8_t *dst)
{
	FILE *f = (path && path[0]) ? fopen(path, "rb") : NULL;
	if (!f)
	{
		pcsxr_format_mcd_buf((char *)dst);
		return;
	}
	fseek(f, 0, SEEK_END);
	long fsize = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (fsize == MCD_SIZE + 64)
		fseek(f, 64, SEEK_SET);
	else if (fsize == MCD_SIZE + 3904)
		fseek(f, 3904, SEEK_SET);
	memset(dst, 0, MCD_SIZE);
	if (fread(dst, 1, MCD_SIZE, f) != MCD_SIZE)
		pcsxr_format_mcd_buf((char *)dst);
	fclose(f);
}

static void apply_slot_card(int slot, int poolIdx)
{
	if (slot < 0 || slot > 1) return;
	char *cfgMcd = (slot == 0) ? Config.Mcd1 : Config.Mcd2;
	char *slotBuf = (slot == 0) ? Mcd1Data : Mcd2Data;
	if (poolIdx < 0 || poolIdx >= g_cardPoolCount || !g_cardPoolData[poolIdx])
	{
		g_slotInserted[slot] = -1;
		cfgMcd[0] = '\0';
		pcsxr_sio_set_mcd_present(slot, 0);
		return;
	}
	memcpy(slotBuf, g_cardPoolData[poolIdx], MCD_SIZE);
	g_slotInserted[slot] = poolIdx;
	strncpy(cfgMcd, g_cardPoolName[poolIdx], MAXPATHLEN - 1);
	cfgMcd[MAXPATHLEN - 1] = '\0';
	pcsxr_sio_set_mcd_present(slot, 1);
}

/* ---- Memory callback watch table (invisible: frontend tool state, not machine) ---- */
#define MEM_WATCH_MAX 64
ECL_INVISIBLE int pcsxr_mem_watch_active = 0;
ECL_INVISIBLE static uintptr_t (*g_memCallback)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
ECL_INVISIBLE static uint64_t g_memWatchPc = 0;
/* [kind 0=exec 1=read 2=write][scope 0=MainRAM 1=SystemBus] */
ECL_INVISIBLE static uint64_t g_watches[3][2][MEM_WATCH_MAX];
ECL_INVISIBLE static int32_t g_watchCount[3][2];
ECL_INVISIBLE static int32_t g_watchAll[3][2];

static void refresh_mem_watch_active(void)
{
	int any = 0;
	if (g_memCallback != NULL)
	{
		for (int k = 0; k < 3; k++)
			for (int s = 0; s < 2; s++)
				if (g_watchAll[k][s] || g_watchCount[k][s] > 0)
					any = 1;
	}
	pcsxr_mem_watch_active = any;
}

static int watch_matches(int kind, int scope, uint64_t addr)
{
	if (g_watchAll[kind][scope]) return 1;
	for (int i = 0; i < g_watchCount[kind][scope]; i++)
		if (g_watches[kind][scope][i] == addr)
			return 1;
	return 0;
}

static int addr_is_main_ram(u32 addr)
{
	u32 top = addr >> 24;
	return (top == 0x00 || top == 0x80 || top == 0xA0) && ((addr & 0x00FFFFFFu) < 0x00800000u);
}

void pcsxr_mem_watch_exec(u32 pc)
{
	g_memWatchPc = (uint64_t)pc;
	if (!g_memCallback) return;
	if (addr_is_main_ram(pc) && watch_matches(0, 0, pc & 0x1FFFFFu))
		g_memCallback(0, 0, pc & 0x1FFFFFu, 0, 0, 0);
	if (watch_matches(0, 1, pc))
		g_memCallback(0, 1, pc, 0, 0, 0);
}

u32 pcsxr_mem_watch_read(u32 addr, u32 val, int size)
{
	if (!g_memCallback) return val;
	g_memWatchPc = (uint64_t)psxRegs.pc;
	uint64_t now = val;
	if (addr_is_main_ram(addr) && watch_matches(1, 0, addr & 0x1FFFFFu))
	{
		g_memCallback(1, 0, addr & 0x1FFFFFu, now, (uintptr_t)size, (uintptr_t)&now);
		val = (u32)now;
	}
	if (watch_matches(1, 1, addr))
	{
		now = val;
		g_memCallback(1, 1, addr, now, (uintptr_t)size, (uintptr_t)&now);
		val = (u32)now;
	}
	return val;
}

u32 pcsxr_mem_watch_write(u32 addr, u32 val, int size)
{
	if (!g_memCallback) return val;
	g_memWatchPc = (uint64_t)psxRegs.pc;
	uint64_t now = val;
	if (addr_is_main_ram(addr) && watch_matches(2, 0, addr & 0x1FFFFFu))
	{
		g_memCallback(2, 0, addr & 0x1FFFFFu, now, (uintptr_t)size, (uintptr_t)&now);
		val = (u32)now;
	}
	if (watch_matches(2, 1, addr))
	{
		now = val;
		g_memCallback(2, 1, addr, now, (uintptr_t)size, (uintptr_t)&now);
		val = (u32)now;
	}
	return val;
}

/* ---- Helper: detect standalone PS-EXE / CPE / COFF executable ---- */
static int has_ext_ci(const char *path, const char *ext)
{
	size_t plen = strlen(path);
	size_t elen = strlen(ext);
	if (plen < elen) return 0;
	return strcasecmp(path + plen - elen, ext) == 0;
}

static int file_is_psx_exe(const char *path)
{
	if (has_ext_ci(path, ".exe") || has_ext_ci(path, ".psexe") ||
	    has_ext_ci(path, ".ps-exe") || has_ext_ci(path, ".cpe"))
		return 1;

	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	unsigned char hdr[8];
	size_t got = fread(hdr, 1, sizeof hdr, f);
	fclose(f);
	if (got == 8 && memcmp(hdr, "PS-X EXE", 8) == 0)
		return 1;
	if (got >= 3 && hdr[0] == 'C' && hdr[1] == 'P' && hdr[2] == 'E')
		return 1;
	return 0;
}

static int parse_pad_setting(const char *key, const char *def)
{
	char buf[32];
	strncpy(buf, def, sizeof buf - 1);
	buf[sizeof buf - 1] = 0;
	wbx_setting_str(key, buf, sizeof buf);
	if (strcmp(buf, "none") == 0) return PCSXR_PAD_NONE;
	if (strcmp(buf, "dualshock") == 0) return PCSXR_PAD_DUALSHOCK;
	return PCSXR_PAD_DIGITAL;
}

ECL_EXPORT const char *GetLoadError(void)
{
	return g_loadError;
}

ECL_EXPORT int Init(void)
{
	g_loadError[0] = 0;
	g_inited = 0;
	g_discCount = 0;
	g_discIndex = 0;
	g_discSelected = 0;
	g_prevDiscBtn[0] = 0;
	g_prevDiscBtn[1] = 0;
	g_trayWasOpen = 0;
	g_isExe = 0;

	memset(&Config, 0, sizeof Config);
	Config.Cpu = CPU_INTERPRETER;
	Config.UseNet = FALSE;
	Config.PerGameMcd = FALSE;
	Config.RewindCount = 0;
	Config.RewindInterval = 0;
	Config.OverClock = FALSE;
	Config.PsxClock = 1.0f;
	Config.PGXP_Mode = 0;
	Config.Debug = FALSE;
	Config.PsxOut = FALSE;
	Config.Mdec = FALSE;

	/* ---- Read settings ---- */
	char cpuMode[32] = "interpreter";
	wbx_setting_str("cpu", cpuMode, sizeof cpuMode);
	if (strcmp(cpuMode, "dynarec") == 0)
	{
#ifdef PSXREC
		Config.Cpu = CPU_DYNAREC;
#else
		snprintf(g_loadError, sizeof g_loadError, "error.dynarec_unsupported");
		return 0;
#endif
	}
	else
	{
		Config.Cpu = CPU_INTERPRETER;
	}

	char biosMode[32] = "real";
	wbx_setting_str("bios_mode", biosMode, sizeof biosMode);
	g_biosHle = (strcmp(biosMode, "hle") == 0);

	char region[32] = "auto";
	wbx_setting_str("region", region, sizeof region);
	if (strcmp(region, "ntsc") == 0)
	{
		Config.PsxAuto = FALSE;
		Config.PsxType = PSX_TYPE_NTSC;
	}
	else if (strcmp(region, "pal") == 0)
	{
		Config.PsxAuto = FALSE;
		Config.PsxType = PSX_TYPE_PAL;
	}
	else
	{
		Config.PsxAuto = TRUE;
		Config.PsxType = PSX_TYPE_NTSC;
	}

	Config.SlowBoot = wbx_setting_bool("fast_boot", 1) ? FALSE : TRUE;
	Config.SioIrq = wbx_setting_bool("sio_irq", 0) ? TRUE : FALSE;
	Config.SpuIrq = wbx_setting_bool("spu_irq", 0) ? TRUE : FALSE;
	Config.RCntFix = wbx_setting_bool("rcnt_fix", 0) ? TRUE : FALSE;
	Config.VSyncWA = wbx_setting_bool("vsync_wa", 0) ? TRUE : FALSE;
	Config.HackFix = Config.RCntFix ? 1 : 0;
	Config.Xa = wbx_setting_bool("xa_audio", 1) ? FALSE : TRUE; /* Config.Xa == TRUE disables XA in PCSX-R */
	Config.Cdda = wbx_setting_bool("cd_audio", 1) ? CDDA_ENABLED_LE : CDDA_DISABLED;

	int gpuDither = 1;
	{
		char ditherStr[32] = "gouraud";
		wbx_setting_str("gpu_dithering", ditherStr, sizeof ditherStr);
		if (strcmp(ditherStr, "off") == 0) gpuDither = 0;
		else if (strcmp(ditherStr, "always") == 0) gpuDither = 2;
		else gpuDither = 1;
	}
	pcsxr_video_configure(gpuDither);

	int spuReverb = 2;
	{
		char revStr[32] = "psx";
		wbx_setting_str("spu_reverb", revStr, sizeof revStr);
		if (strcmp(revStr, "off") == 0) spuReverb = 0;
		else if (strcmp(revStr, "simple") == 0) spuReverb = 1;
		else spuReverb = 2;
	}
	int spuInterp = 2;
	{
		char interpStr[32] = "gaussian";
		wbx_setting_str("spu_interpolation", interpStr, sizeof interpStr);
		if (strcmp(interpStr, "none") == 0) spuInterp = 0;
		else if (strcmp(interpStr, "simple") == 0) spuInterp = 1;
		else if (strcmp(interpStr, "cubic") == 0) spuInterp = 3;
		else spuInterp = 2;
	}
	pcsxr_audio_configure(spuReverb, spuInterp, Config.SpuIrq ? 1 : 0);

	g_pad1Type = parse_pad_setting("pad1_type", "digital");
	g_pad2Type = parse_pad_setting("pad2_type", "none");
	pcsxr_pad_configure(g_pad1Type, g_pad2Type);

	g_memcard1Enabled = wbx_setting_bool("memcard1", 1) ? 1 : 0;
	g_memcard2Enabled = wbx_setting_bool("memcard2", 0) ? 1 : 0;
	Config.NoMemcard = (!g_memcard1Enabled && !g_memcard2Enabled) ? TRUE : FALSE;

	pcsxr_verbose_log = wbx_setting_bool("verbose", 0) ? 1 : 0;

	/* ---- Resolve BIOS ---- */
	if (g_biosHle)
	{
		Config.HLE = TRUE;
		strcpy(Config.Bios, "HLE");
		Config.BiosDir[0] = '\0';
	}
	else
	{
		FILE *bf = fopen("bios", "rb");
		if (!bf)
		{
			snprintf(g_loadError, sizeof g_loadError, "error.no_bios");
			return 0;
		}
		fseek(bf, 0, SEEK_END);
		long bsz = ftell(bf);
		fclose(bf);
		if (bsz != 524288)
		{
			snprintf(g_loadError, sizeof g_loadError, "error.bad_bios_size" TEXT_ARG "%ld", bsz);
			return 0;
		}
		Config.HLE = FALSE;
		strcpy(Config.Bios, "bios");
		Config.BiosDir[0] = '\0';
	}

	/* ---- Resolve Memory Cards (pool of up to MAX_CARDS for live eject/swap) ---- */
	g_cardPoolCount = 0;
	g_slotSelected[0] = g_slotSelected[1] = -1;
	g_slotInserted[0] = g_slotInserted[1] = -1;
	g_slotWasEjected[0] = g_slotWasEjected[1] = 0;
	memset(g_slotPrevBtn, 0, sizeof g_slotPrevBtn);
	Config.Mcd1[0] = '\0';
	Config.Mcd2[0] = '\0';

	if (g_memcard1Enabled || g_memcard2Enabled)
	{
		int32_t saves = wbx_slot_count("savedata");
		int initIdx[2] = { -1, -1 };
		int extras[MAX_CARDS];
		int extraCount = 0;

		for (int32_t i = 0; i < saves && g_cardPoolCount < MAX_CARDS; i++)
		{
			char entry[256];
			if (!wbx_slot_name("savedata", i, entry, sizeof entry))
				continue;
			int idx = g_cardPoolCount++;
			strncpy(g_cardPoolName[idx], entry, sizeof g_cardPoolName[0] - 1);
			g_cardPoolName[idx][sizeof g_cardPoolName[0] - 1] = '\0';
			g_cardPoolData[idx] = (uint8_t *)calloc(1, MCD_SIZE);
			load_card_file_into_buf(entry, g_cardPoolData[idx]);

			if (strcasecmp(entry, "memcard1.mcd") == 0 && g_memcard1Enabled && initIdx[0] < 0)
				initIdx[0] = idx;
			else if (strcasecmp(entry, "memcard2.mcd") == 0 && g_memcard2Enabled && initIdx[1] < 0)
				initIdx[1] = idx;
			else if (extraCount < MAX_CARDS)
				extras[extraCount++] = idx;
		}
		int ei = 0;
		if (g_memcard1Enabled && initIdx[0] < 0 && ei < extraCount)
			initIdx[0] = extras[ei++];
		if (g_memcard2Enabled && initIdx[1] < 0 && ei < extraCount)
			initIdx[1] = extras[ei++];

		/* Any enabled slot with no provided file starts with a blank formatted card. */
		if (g_memcard1Enabled && initIdx[0] < 0 && g_cardPoolCount < MAX_CARDS)
		{
			int idx = g_cardPoolCount++;
			strcpy(g_cardPoolName[idx], "memcard1.mcd");
			g_cardPoolData[idx] = (uint8_t *)calloc(1, MCD_SIZE);
			pcsxr_format_mcd_buf((char *)g_cardPoolData[idx]);
			initIdx[0] = idx;
		}
		if (g_memcard2Enabled && initIdx[1] < 0 && g_cardPoolCount < MAX_CARDS)
		{
			int idx = g_cardPoolCount++;
			strcpy(g_cardPoolName[idx], "memcard2.mcd");
			g_cardPoolData[idx] = (uint8_t *)calloc(1, MCD_SIZE);
			pcsxr_format_mcd_buf((char *)g_cardPoolData[idx]);
			initIdx[1] = idx;
		}

		for (int s = 0; s < 2; s++)
		{
			if (initIdx[s] >= 0)
			{
				g_slotSelected[s] = initIdx[s];
				g_slotInserted[s] = initIdx[s];
				strncpy(s == 0 ? Config.Mcd1 : Config.Mcd2, g_cardPoolName[initIdx[s]], MAXPATHLEN - 1);
				(s == 0 ? Config.Mcd1 : Config.Mcd2)[MAXPATHLEN - 1] = '\0';
			}
		}
	}

	/* ---- Resolve disc(s) or standalone PS-EXE ---- */
	g_discCount = wbx_slot_count("disc");
	if (g_discCount > MAX_DISCS) g_discCount = MAX_DISCS;
	for (int i = 0; i < g_discCount; i++)
		wbx_slot_name("disc", i, g_discs[i], sizeof g_discs[i]);

	if (g_discCount == 0)
	{
		/* Fallback for bare rom mount ("disc" per waterbox.config romFile) */
		FILE *f = fopen("disc", "rb");
		if (f)
		{
			fclose(f);
			strcpy(g_discs[0], "disc");
			g_discCount = 1;
		}
		else
		{
			snprintf(g_loadError, sizeof g_loadError, "error.no_file");
			return 0;
		}
	}

	/* Verify the first file actually exists */
	{
		FILE *f = fopen(g_discs[0], "rb");
		if (!f)
		{
			snprintf(g_loadError, sizeof g_loadError, "error.unopened" TEXT_ARG "%s", g_discs[0]);
			return 0;
		}
		fclose(f);
	}

	g_isExe = file_is_psx_exe(g_discs[0]);
	pcsxr_is_exe_boot = g_isExe;

	if (g_isExe)
		SetIsoFile("");
	else
		SetIsoFile(g_discs[0]);

	SetAppPath("");

	/* ---- Initialize PCSX-Reloaded machine ---- */
	if (SysInit() == -1)
	{
		snprintf(g_loadError, sizeof g_loadError, "error.init_failed");
		return 0;
	}
	if (LoadPlugins() == -1)
	{
		snprintf(g_loadError, sizeof g_loadError, "error.init_failed");
		return 0;
	}
	if (OpenPlugins() == -1)
	{
		snprintf(g_loadError, sizeof g_loadError, "error.open_disc" TEXT_ARG "%s", g_discs[0]);
		return 0;
	}

	if (!g_isExe)
	{
		if (CheckCdrom() == -1)
		{
			/* Some homebrew or non-standard discs lack SYSTEM.CNF; allow real BIOS to try anyway,
			 * but HLE BIOS requires SYSTEM.CNF or PSX.EXE. */
			if (Config.HLE)
			{
				snprintf(g_loadError, sizeof g_loadError, "error.bad_disc" TEXT_ARG "%s", g_discs[0]);
				return 0;
			}
		}
	}

	/* SysReset runs psxReset() -> loads BIOS (or HLE), sets counters for the
	 * detected PsxType, and if Real BIOS executes bootstrap to 0x80030000. */
	SysReset();

	/* Bind the in-memory card pool buffers to SIO slots 1 and 2 after SysReset. */
	apply_slot_card(0, g_slotInserted[0]);
	apply_slot_card(1, g_slotInserted[1]);

	if (g_isExe)
	{
		if (Load(g_discs[0]) == -1)
		{
			snprintf(g_loadError, sizeof g_loadError, "error.bad_exe" TEXT_ARG "%s", g_discs[0]);
			return 0;
		}
	}
	else
	{
		if (LoadCdrom() == -1)
		{
			snprintf(g_loadError, sizeof g_loadError, "error.bad_disc" TEXT_ARG "%s", g_discs[0]);
			return 0;
		}
	}

	/* Initialize initial frame dimensions (320x240 NTSC / 320x256 PAL). */
	pcsxr_video_present(Config.PsxType == PSX_TYPE_PAL);

	fprintf(stderr, "pcsxr: booted %s (%s, %s BIOS, %s, %s, P1=%d P2=%d)\n",
		g_discs[0],
		g_isExe ? "PS-EXE" : (CdromId[0] ? CdromId : "CD"),
		Config.HLE ? "HLE" : "Real",
		Config.PsxType == PSX_TYPE_PAL ? "PAL" : "NTSC",
		Config.Cpu == CPU_DYNAREC ? "dynarec" : "interpreter",
		g_pad1Type, g_pad2Type);

	g_inited = 1;
	return 1;
}

ECL_EXPORT void SetButton(int32_t index, int32_t state)
{
	pcsxr_pad_set_button(index, state);
}

ECL_EXPORT void SetAxis(int32_t index, int32_t value)
{
	pcsxr_pad_set_axis(index, value);
}

static void handle_disc_swap(void)
{
	if (g_isExe || g_discCount <= 1)
		return;

	int prevBtn = pcsxr_pad_get_button(PCSXR_BTN_PREV_DISC);
	int nextBtn = pcsxr_pad_get_button(PCSXR_BTN_NEXT_DISC);
	if (prevBtn && !g_prevDiscBtn[0])
		g_discSelected = (g_discSelected + g_discCount - 1) % g_discCount;
	if (nextBtn && !g_prevDiscBtn[1])
		g_discSelected = (g_discSelected + 1) % g_discCount;
	g_prevDiscBtn[0] = (uint8_t)prevBtn;
	g_prevDiscBtn[1] = (uint8_t)nextBtn;

	uint8_t open = (uint8_t)pcsxr_pad_get_button(PCSXR_BTN_DISC_SWAP);
	if (open != g_trayWasOpen)
	{
		g_trayWasOpen = open;
		if (open)
		{
			g_discIndex = -1;
			SetCdOpenCaseTime(-1);
			LidInterrupt();
		}
		else
		{
			if (g_discSelected < 0 || g_discSelected >= g_discCount)
				g_discSelected = 0;
			CDR_close();
			SetIsoFile(g_discs[g_discSelected]);
			if (CDR_open() == 0)
			{
				g_discIndex = g_discSelected;
				SetCdOpenCaseTime(0);
				LidInterrupt();
			}
			else
			{
				g_discIndex = -1;
				SetCdOpenCaseTime(-1);
				LidInterrupt();
			}
		}
	}
}

static void handle_memcard_swap(void)
{
	const int enabled[2] = { g_memcard1Enabled, g_memcard2Enabled };
	const int prevBtns[2] = { PCSXR_BTN_PREV_MCD1, PCSXR_BTN_PREV_MCD2 };
	const int nextBtns[2] = { PCSXR_BTN_NEXT_MCD1, PCSXR_BTN_NEXT_MCD2 };
	const int swapBtns[2] = { PCSXR_BTN_MCD1_SWAP, PCSXR_BTN_MCD2_SWAP };

	for (int s = 0; s < 2; s++)
	{
		if (!enabled[s] || g_cardPoolCount <= 0)
			continue;

		if (g_cardPoolCount > 1)
		{
			int prev = pcsxr_pad_get_button(prevBtns[s]);
			int next = pcsxr_pad_get_button(nextBtns[s]);
			if (prev && !g_slotPrevBtn[s][0])
				g_slotSelected[s] = (g_slotSelected[s] + g_cardPoolCount - 1) % g_cardPoolCount;
			if (next && !g_slotPrevBtn[s][1])
				g_slotSelected[s] = (g_slotSelected[s] + 1) % g_cardPoolCount;
			g_slotPrevBtn[s][0] = (uint8_t)prev;
			g_slotPrevBtn[s][1] = (uint8_t)next;
		}

		uint8_t ejected = (uint8_t)pcsxr_pad_get_button(swapBtns[s]);
		if (ejected != g_slotWasEjected[s])
		{
			g_slotWasEjected[s] = ejected;
			if (ejected)
			{
				sync_slot_to_pool(s);
				apply_slot_card(s, -1);
			}
			else
			{
				int target = g_slotSelected[s];
				if (target >= 0 && target < g_cardPoolCount && g_slotInserted[1 - s] != target)
					apply_slot_card(s, target);
				else
					apply_slot_card(s, -1);
			}
		}
	}
}

ECL_EXPORT void FrameAdvance(uint64_t packed)
{
	if (!g_inited)
		return;

	/* All 44 declared buttons fit inside the 64-bit packed mask, which Chimera
	 * passes freshly on every frame (including immediately after state loads). */
	for (int i = 0; i < PCSXR_BTN_COUNT; i++)
		pcsxr_pad_set_button(i, (int32_t)((packed >> i) & 1ULL));

	pcsxr_pad_begin_frame();
	pcsxr_audio_begin_frame();
	pcsxr_drive_begin_frame();
	handle_disc_swap();
	handle_memcard_swap();

	if (pcsxr_pad_get_button(PCSXR_BTN_RESET))
	{
		sync_slot_to_pool(0);
		sync_slot_to_pool(1);
		pcsxr_pad_reset();
		SysReset();
		apply_slot_card(0, g_slotInserted[0]);
		apply_slot_card(1, g_slotInserted[1]);
		if (g_isExe)
			Load(g_discs[0]);
		else
		{
			CheckCdrom();
			LoadCdrom();
		}
	}

	pcsxr_frame_done = 0;
	uint32_t max_blocks = 2000000;
	while (!pcsxr_frame_done && --max_blocks)
		psxCpu->ExecuteBlock();

	/* Ensure the video dimensions and (if rendering enabled) BGRA frame reflect
	 * current PS1 VRAM even on frames where no new GPU primitives triggered swap. */
	pcsxr_video_present(Config.PsxType == PSX_TYPE_PAL);
}

/* ---- Video & Turbo ---- */
ECL_EXPORT void SetRenderingEnabled(int on)
{
	pcsxr_video_set_rendering(on);
}

ECL_EXPORT uint32_t *GetVideoBgra(void) { return pcsxr_video_get_bgra(); }
ECL_EXPORT int GetVideoWidth(void) { return pcsxr_video_get_width(); }
ECL_EXPORT int GetVideoHeight(void) { return pcsxr_video_get_height(); }

/* Exact rational matching psxcounters.c: PSXCLK / (rcnts[3].target * HSyncTotal). */
ECL_EXPORT int GetVsyncNumerator(void)
{
	return (int)PSXCLK;
}

extern u32 HSyncTotal[PSX_TYPE_PAL + 1];

ECL_EXPORT int GetVsyncDenominator(void)
{
	u32 fps = (Config.PsxType == PSX_TYPE_PAL) ? 50u : 60u;
	u32 hsync = HSyncTotal[Config.PsxType];
	if (hsync == 0)
		hsync = (Config.PsxType == PSX_TYPE_PAL) ? 313u : 263u;
	u32 target = PSXCLK / (fps * hsync);
	if (target == 0) target = 1;
	return (int)(target * hsync);
}

/* ---- Audio ---- */
ECL_EXPORT int16_t *GetAudio(void) { return pcsxr_audio_get_buffer(); }
ECL_EXPORT int GetAudioSampleCount(void) { return pcsxr_audio_get_sample_count(); }

/* ---- Input / Lag ---- */
ECL_EXPORT int InputWasRead(void) { return pcsxr_pad_input_was_read(); }

ECL_EXPORT void SetInputPollCallback(uint64_t fn)
{
	pcsxr_pad_set_poll_callback(fn);
}

ECL_EXPORT int32_t IsButtonActive(int32_t index)
{
	if (index < 0 || index >= PCSXR_BTN_COUNT)
		return 0;
	if (index < PCSXR_BTN_P2_BASE)
	{
		if (g_pad1Type == PCSXR_PAD_NONE) return 0;
		if (g_pad1Type == PCSXR_PAD_DIGITAL && index >= 14) return 0; /* L3, R3, Analog */
		return 1;
	}
	if (index < PCSXR_BTN_RESET)
	{
		int off = index - PCSXR_BTN_P2_BASE;
		if (g_pad2Type == PCSXR_PAD_NONE) return 0;
		if (g_pad2Type == PCSXR_PAD_DIGITAL && off >= 14) return 0;
		return 1;
	}
	if (index == PCSXR_BTN_RESET)
		return 1;
	if (index == PCSXR_BTN_PREV_DISC || index == PCSXR_BTN_NEXT_DISC || index == PCSXR_BTN_DISC_SWAP)
		return (!g_isExe && g_discCount > 1) ? 1 : 0;
	if (index == PCSXR_BTN_PREV_MCD1 || index == PCSXR_BTN_NEXT_MCD1)
		return (g_memcard1Enabled && g_cardPoolCount > 1) ? 1 : 0;
	if (index == PCSXR_BTN_MCD1_SWAP)
		return g_memcard1Enabled ? 1 : 0;
	if (index == PCSXR_BTN_PREV_MCD2 || index == PCSXR_BTN_NEXT_MCD2)
		return (g_memcard2Enabled && g_cardPoolCount > 1) ? 1 : 0;
	if (index == PCSXR_BTN_MCD2_SWAP)
		return g_memcard2Enabled ? 1 : 0;
	return 0;
}

ECL_EXPORT int32_t IsAxisActive(int32_t index)
{
	if (index < 0 || index >= PCSXR_AXIS_COUNT)
		return 0;
	if (index < PCSXR_AXES_PER_PORT)
		return g_pad1Type == PCSXR_PAD_DUALSHOCK ? 1 : 0;
	return g_pad2Type == PCSXR_PAD_DUALSHOCK ? 1 : 0;
}

/* ---- Memory Domains ---- */
static int memdom_resolve(int i, const char **name, uint8_t **ptr, int64_t *size, int *writable)
{
	int idx = 0;
	if (i == idx++) { *name = "Main RAM"; *ptr = (uint8_t *)psxM; *size = 0x200000; *writable = 1; return 1; }
	if (i == idx++) { *name = "GPU VRAM"; *ptr = pcsxr_video_get_vram(); *size = 0x100000; *writable = 1; return 1; }
	if (i == idx++) { *name = "SPU RAM"; *ptr = pcsxr_audio_get_ram(); *size = 0x80000; *writable = 1; return 1; }
	if (i == idx++) { *name = "Scratchpad"; *ptr = (uint8_t *)psxH; *size = 0x400; *writable = 1; return 1; }
	if (i == idx++) { *name = "BIOS ROM"; *ptr = (uint8_t *)psxR; *size = 0x80000; *writable = 0; return 1; }
	if (g_memcard1Enabled)
		if (i == idx++) { *name = "Memory Card 1"; *ptr = (uint8_t *)Mcd1Data; *size = MCD_SIZE; *writable = 1; return 1; }
	if (g_memcard2Enabled)
		if (i == idx++) { *name = "Memory Card 2"; *ptr = (uint8_t *)Mcd2Data; *size = MCD_SIZE; *writable = 1; return 1; }
	return 0;
}

ECL_EXPORT int GetMemoryDomainCount(void)
{
	return 5 + (g_memcard1Enabled ? 1 : 0) + (g_memcard2Enabled ? 1 : 0);
}

ECL_EXPORT const char *GetMemoryDomainName(int i)
{
	const char *n = NULL; uint8_t *p = NULL; int64_t s = 0; int w = 0;
	return memdom_resolve(i, &n, &p, &s, &w) ? n : NULL;
}

ECL_EXPORT uint8_t *GetMemoryDomainPtr(int i)
{
	const char *n = NULL; uint8_t *p = NULL; int64_t s = 0; int w = 0;
	return memdom_resolve(i, &n, &p, &s, &w) ? p : NULL;
}

ECL_EXPORT int64_t GetMemoryDomainSize(int i)
{
	const char *n = NULL; uint8_t *p = NULL; int64_t s = 0; int w = 0;
	return memdom_resolve(i, &n, &p, &s, &w) ? s : 0;
}

ECL_EXPORT int GetMemoryDomainWritable(int i)
{
	const char *n = NULL; uint8_t *p = NULL; int64_t s = 0; int w = 0;
	return memdom_resolve(i, &n, &p, &s, &w) ? w : 0;
}

/* ---- CPU Registers (R3000A) ---- */
static const char *const g_regNames[38] = {
	"PC",
	"R0", "AT", "V0", "V1", "A0", "A1", "A2", "A3",
	"T0", "T1", "T2", "T3", "T4", "T5", "T6", "T7",
	"S0", "S1", "S2", "S3", "S4", "S5", "S6", "S7",
	"T8", "T9", "K0", "K1", "GP", "SP", "FP", "RA",
	"LO", "HI", "SR", "CAUSE", "EPC"
};

ECL_EXPORT int32_t GetRegisterCount(void) { return g_inited ? 38 : 0; }
ECL_EXPORT const char *GetRegisterName(int32_t i) { return (i >= 0 && i < 38) ? g_regNames[i] : NULL; }
ECL_EXPORT int32_t GetRegisterBits(int32_t i) { (void)i; return 32; }
ECL_EXPORT const char *GetRegisterRoles(void) { return "pc PC\nsp SP\n"; }

ECL_EXPORT int64_t GetRegisterValue(int32_t i)
{
	if (!g_inited || i < 0 || i >= 38) return 0;
	if (i == 0) return (int64_t)psxRegs.pc;
	if (i >= 1 && i <= 32) return (int64_t)psxRegs.GPR.r[i - 1];
	if (i == 33) return (int64_t)psxRegs.GPR.n.lo;
	if (i == 34) return (int64_t)psxRegs.GPR.n.hi;
	if (i == 35) return (int64_t)psxRegs.CP0.n.Status;
	if (i == 36) return (int64_t)psxRegs.CP0.n.Cause;
	if (i == 37) return (int64_t)psxRegs.CP0.n.EPC;
	return 0;
}

ECL_EXPORT void SetRegisterValue(int32_t i, int64_t v)
{
	if (!g_inited || i < 0 || i >= 38) return;
	u32 u = (u32)v;
	if (i == 0) psxRegs.pc = u;
	else if (i >= 2 && i <= 32) psxRegs.GPR.r[i - 1] = u; /* R0 is hardwired 0 */
	else if (i == 33) psxRegs.GPR.n.lo = u;
	else if (i == 34) psxRegs.GPR.n.hi = u;
	else if (i == 35) psxRegs.CP0.n.Status = u;
	else if (i == 36) psxRegs.CP0.n.Cause = u;
	else if (i == 37) psxRegs.CP0.n.EPC = u;
}

/* ---- Memory Callbacks ---- */
ECL_EXPORT const char *GetMemoryCallbackScopes(void) { return "Main RAM\nSystem Bus"; }
ECL_EXPORT int32_t GetMemoryCallbackReplaceable(void) { return (1 << 1) | (1 << 2); }
ECL_EXPORT const uint64_t *GetMemoryCallbackPc(void) { return &g_memWatchPc; }

ECL_EXPORT void SetMemoryCallback(uint64_t fn)
{
	g_memCallback = (uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))(uintptr_t)fn;
	refresh_mem_watch_active();
}

ECL_EXPORT int32_t AddMemoryWatch(int32_t kind, int32_t scope, uint64_t address)
{
	if (kind < 0 || kind > 2 || scope < 0 || scope > 1) return 0;
	if (address == UINT64_MAX)
		g_watchAll[kind][scope] = 1;
	else if (!watch_matches(kind, scope, address))
	{
		if (g_watchCount[kind][scope] >= MEM_WATCH_MAX) return 0;
		g_watches[kind][scope][g_watchCount[kind][scope]++] = address;
	}
	refresh_mem_watch_active();
	return 1;
}

ECL_EXPORT void RemoveMemoryWatch(int32_t kind, int32_t scope, uint64_t address)
{
	if (kind < 0 || kind > 2 || scope < 0 || scope > 1) return;
	if (address == UINT64_MAX)
		g_watchAll[kind][scope] = 0;
	else
		for (int i = 0; i < g_watchCount[kind][scope]; i++)
			if (g_watches[kind][scope][i] == address)
			{
				g_watches[kind][scope][i] = g_watches[kind][scope][--g_watchCount[kind][scope]];
				break;
			}
	refresh_mem_watch_active();
}

/* ---- Save Data Export (all Memory Cards in the pool) ---- */
ECL_EXPORT int32_t GetSaveDataFileCount(void)
{
	if (!g_inited) return 0;
	return g_cardPoolCount;
}

ECL_EXPORT const char *GetSaveDataFileName(int32_t i)
{
	if (!g_inited || i < 0 || i >= g_cardPoolCount) return NULL;
	return g_cardPoolName[i];
}

ECL_EXPORT int64_t GetSaveDataFileSize(int32_t i)
{
	return GetSaveDataFileName(i) != NULL ? (int64_t)MCD_SIZE : 0;
}

ECL_EXPORT const uint8_t *GetSaveDataFileBuffer(int32_t i)
{
	if (!g_inited || i < 0 || i >= g_cardPoolCount) return NULL;
	sync_slot_to_pool(0);
	sync_slot_to_pool(1);
	return g_cardPoolData[i];
}

/* ---- Drive Activity & Removable Media Status (CD + Memory Card Slots) ---- */
/* Maps drive index -> kind: 0 = CD, 1 = Memory Card 1, 2 = Memory Card 2, -1 = invalid */
static int drive_kind(int32_t i)
{
	if (!g_inited || i < 0) return -1;
	int idx = 0;
	if (!g_isExe && g_discCount > 0)
	{
		if (i == idx++) return 0;
	}
	if (g_memcard1Enabled)
	{
		if (i == idx++) return 1;
	}
	if (g_memcard2Enabled)
	{
		if (i == idx++) return 2;
	}
	return -1;
}

ECL_EXPORT int32_t GetDriveCount(void)
{
	if (!g_inited) return 0;
	return ((!g_isExe && g_discCount > 0) ? 1 : 0)
		+ (g_memcard1Enabled ? 1 : 0)
		+ (g_memcard2Enabled ? 1 : 0);
}

ECL_EXPORT const char *GetDriveName(int32_t i)
{
	switch (drive_kind(i))
	{
	case 0: return "CD";
	case 1: return "Memory Card 1";
	case 2: return "Memory Card 2";
	default: return NULL;
	}
}

ECL_EXPORT int32_t GetDriveLight(int32_t i)
{
	switch (drive_kind(i))
	{
	case 0: return pcsxr_drive_was_active();
	case 1: return pcsxr_mcd_was_active(0);
	case 2: return pcsxr_mcd_was_active(1);
	default: return 0;
	}
}

ECL_EXPORT int32_t GetDriveMediaCount(int32_t i)
{
	switch (drive_kind(i))
	{
	case 0: return g_discCount;
	case 1:
	case 2: return g_cardPoolCount;
	default: return 0;
	}
}

ECL_EXPORT const char *GetDriveMediaName(int32_t i, int32_t m)
{
	switch (drive_kind(i))
	{
	case 0:
		return (m >= 0 && m < g_discCount) ? g_discs[m] : NULL;
	case 1:
	case 2:
		return (m >= 0 && m < g_cardPoolCount) ? g_cardPoolName[m] : NULL;
	default:
		return NULL;
	}
}

ECL_EXPORT int32_t GetDriveMediaSelected(int32_t i)
{
	switch (drive_kind(i))
	{
	case 0: return g_discSelected;
	case 1: return g_slotSelected[0];
	case 2: return g_slotSelected[1];
	default: return -1;
	}
}

ECL_EXPORT int32_t GetDriveMediaInserted(int32_t i)
{
	switch (drive_kind(i))
	{
	case 0: return g_discIndex;
	case 1: return g_slotInserted[0];
	case 2: return g_slotInserted[1];
	default: return -1;
	}
}

#ifdef CHIMERA_GUEST
int main(void) { return 0; }
#endif
