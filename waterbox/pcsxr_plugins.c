/* pcsxr_plugins.c - static plugin wiring, Sys* callbacks, and debug stubs.
 *
 * Replaces PCSX-Reloaded's GTK frontend, dlopen plugin loader, and TCP remote
 * debugger with static C function pointer wiring and zero host dependencies.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "psxcommon.h"
#include "r3000a.h"
#include "plugins.h"
#include "cdriso.h"
#include "sio.h"
#include "spu.h"
#include "pgxp_mem.h"
#include "pcsxr_bridge.h"

int pcsxr_frame_done = 0;
int pcsxr_verbose_log = 0;
int pcsxr_is_exe_boot = 0;

static int g_driveActive = 0;
static int g_mcdActive[2] = { 0, 0 };

void pcsxr_notify_drive_activity(void)
{
	g_driveActive = 1;
}

void pcsxr_notify_mcd_activity(int slot)
{
	if (slot >= 0 && slot < 2)
		g_mcdActive[slot] = 1;
}

void pcsxr_drive_begin_frame(void)
{
	g_driveActive = 0;
	g_mcdActive[0] = 0;
	g_mcdActive[1] = 0;
}

int pcsxr_drive_was_active(void)
{
	return g_driveActive;
}

int pcsxr_mcd_was_active(int slot)
{
	return (slot >= 0 && slot < 2) ? g_mcdActive[slot] : 0;
}

/* ---- No-op defaults for optional GPU/NET hooks ---- */
static long stub_ret0(void) { return 0; }
static void stub_void(void) {}
static void stub_keypressed(int k) { (void)k; }
static void stub_clearDynarec(void (*cb)(void)) { (void)cb; }
static void stub_addVertex(short sx, short sy, s64 fx, s64 fy, s64 fz)
{
	(void)sx; (void)sy; (void)fx; (void)fy; (void)fz;
}
static void stub_setSpeed(float s) { (void)s; }
static void stub_pgxpMemory(unsigned int a, unsigned char *p) { (void)a; (void)p; }
static void stub_pgxpCacheVertex(short sx, short sy, const unsigned char *p)
{
	(void)sx; (void)sy; (void)p;
}
static long stub_getScreenPic_wrap(unsigned char *p)
{
	if (p) memset(p, 0, 128 * 96 * 3);
	return 0;
}
static long stub_showScreenPic_wrap(unsigned char *p)
{
	(void)p;
	return 0;
}

static struct pcsxr_gpu_funcs g_gpuFuncs;
static struct pcsxr_spu_funcs g_spuFuncs;

static long wrap_gpu_freeze(uint32_t mode, GPUFreeze_t *f)
{
	return g_gpuFuncs.freeze(mode, f);
}

static void wrap_spu_adpcm(xa_decode_t *xap)
{
	g_spuFuncs.playADPCMchannel(xap);
}

static long stub_spu_freeze(uint32_t mode, SPUFreeze_t *f)
{
	(void)mode; (void)f;
	return 0;
}

int LoadPlugins(void)
{
	long ret;

	/* CD-ROM: built-in ISO/BIN+CUE/PBP/ECM reader */
	cdrIsoInit();

	/* GPU: statically linked P.E.Op.S. Soft GPU (dfxvideo) */
	pcsxr_video_get_funcs(&g_gpuFuncs);
	GPU_init = g_gpuFuncs.init;
	GPU_shutdown = g_gpuFuncs.shutdown;
	GPU_open = g_gpuFuncs.open;
	GPU_close = g_gpuFuncs.close;
	GPU_readStatus = g_gpuFuncs.readStatus;
	GPU_readData = g_gpuFuncs.readData;
	GPU_readDataMem = g_gpuFuncs.readDataMem;
	GPU_writeStatus = g_gpuFuncs.writeStatus;
	GPU_writeData = g_gpuFuncs.writeData;
	GPU_writeDataMem = g_gpuFuncs.writeDataMem;
	GPU_dmaChain = g_gpuFuncs.dmaChain;
	GPU_updateLace = g_gpuFuncs.updateLace;
	GPU_freeze = wrap_gpu_freeze;
	GPU_hSync = g_gpuFuncs.hSync;
	GPU_vBlank = g_gpuFuncs.vBlank;
	GPU_displayText = g_gpuFuncs.displayText;
	GPU_cursor = g_gpuFuncs.cursor;
	GPU_visualVibration = g_gpuFuncs.visualVibration;
	GPU_makeSnapshot = g_gpuFuncs.makeSnapshot;
	GPU_getScreenPic = stub_getScreenPic_wrap;
	GPU_showScreenPic = stub_showScreenPic_wrap;
	GPU_configure = stub_ret0;
	GPU_test = stub_ret0;
	GPU_about = stub_void;
	GPU_toggleDebug = stub_void;
	GPU_keypressed = stub_keypressed;
	GPU_clearDynarec = stub_clearDynarec;
	GPU_addVertex = stub_addVertex;
	GPU_setSpeed = stub_setSpeed;
	GPU_pgxpMemory = stub_pgxpMemory;
	GPU_pgxpCacheVertex = stub_pgxpCacheVertex;

	/* SPU: statically linked P.E.Op.S. SPU (dfsound, synchronous) */
	pcsxr_audio_get_funcs(&g_spuFuncs);
	SPU_init = g_spuFuncs.init;
	SPU_shutdown = g_spuFuncs.shutdown;
	SPU_open = g_spuFuncs.open;
	SPU_close = g_spuFuncs.close;
	SPU_configure = stub_ret0;
	SPU_about = stub_void;
	SPU_test = stub_ret0;
	SPU_writeRegister = g_spuFuncs.writeRegister;
	SPU_readRegister = g_spuFuncs.readRegister;
	SPU_writeDMA = g_spuFuncs.writeDMA;
	SPU_readDMA = g_spuFuncs.readDMA;
	SPU_writeDMAMem = g_spuFuncs.writeDMAMem;
	SPU_readDMAMem = g_spuFuncs.readDMAMem;
	SPU_playADPCMchannel = wrap_spu_adpcm;
	SPU_playCDDAchannel = g_spuFuncs.playCDDAchannel;
	SPU_freeze = stub_spu_freeze;
	SPU_registerCallback = g_spuFuncs.registerCallback;
	SPU_async = g_spuFuncs.async;

	/* PAD1 & PAD2: deterministic PS1 controller driver */
	pcsxr_pad_bind_plugins();

	Config.UseNet = FALSE;

	ret = CDR_init();
	if (ret < 0) return -1;
	ret = GPU_init();
	if (ret < 0) return -1;
	ret = SPU_init();
	if (ret < 0) return -1;
	ret = PAD1_init(1);
	if (ret < 0) return -1;
	ret = PAD2_init(2);
	if (ret < 0) return -1;

	return 0;
}

void ReleasePlugins(void)
{
	if (CDR_shutdown) CDR_shutdown();
	if (GPU_shutdown) GPU_shutdown();
	if (SPU_shutdown) SPU_shutdown();
	if (PAD1_shutdown) PAD1_shutdown();
	if (PAD2_shutdown) PAD2_shutdown();
}

int OpenPlugins(void)
{
	unsigned long gpuDisp = 0;

	if (!pcsxr_is_exe_boot)
	{
		if (CDR_open() < 0)
			return -1;
	}
	if (SPU_open() < 0)
		return -1;
	SPU_registerCallback(SPUirq);
	if (GPU_open(&gpuDisp, "PCSXR", NULL) < 0)
		return -1;
	GPU_pgxpMemory(0, PGXP_GetMem());
	if (PAD1_open(&gpuDisp) < 0)
		return -1;
	if (PAD2_open(&gpuDisp) < 0)
		return -1;
	return 0;
}

void ClosePlugins(void)
{
	if (CDR_close) CDR_close();
	if (GPU_close) GPU_close();
	if (SPU_close) SPU_close();
	if (PAD1_close) PAD1_close();
	if (PAD2_close) PAD2_close();
}

/* ---- System interface (libpcsxcore/system.h) ---- */
int SysInit(void)
{
	if (EmuInit() == -1)
		return -1;
	LoadMcds(Config.Mcd1, Config.Mcd2);
	return 0;
}

void SysReset(void)
{
	EmuReset();
}

void SysClose(void)
{
	EmuShutdown();
	ReleasePlugins();
}

void SysPrintf(const char *fmt, ...)
{
	if (!pcsxr_verbose_log)
		return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

void SysMessage(const char *fmt, ...)
{
	if (!pcsxr_verbose_log)
		return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

void *SysLoadLibrary(const char *lib) { (void)lib; return NULL; }
void *SysLoadSym(void *lib, const char *sym) { (void)lib; (void)sym; return NULL; }
const char *SysLibError(void) { return "dynamic plugins disabled"; }
void SysCloseLibrary(void *lib) { (void)lib; }

void SysUpdate(void)
{
	pcsxr_frame_done = 1;
}

void SysRunGui(void) {}

/* ---- Debug stubs (replaces libpcsxcore/debug.c and socket.c) ---- */
void StartDebugger(void) {}
void StopDebugger(void) {}
void PauseDebugger(void) {}
void ResumeDebugger(void) {}
void ProcessDebug(void) {}
void DebugVSync(void) {}
void DebugCheckBP(u32 address, enum breakpoint_types type)
{
	(void)address;
	(void)type;
}
