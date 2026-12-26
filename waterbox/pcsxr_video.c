/* pcsxr_video.c - headless display backend for P.E.Op.S. Soft GPU (dfxvideo).
 *
 * P.E.Op.S. Soft GPU rasterizes every PS1 primitive directly into the 1 MiB
 * PlayStation VRAM array (psxVuw, 1024x512 16-bit words). Here we supply the
 * headless display hooks (no X11, no wall-clock frame limiter) and convert the
 * active PSXDisplay rectangle from psxVuw into an ECL_INVISIBLE BGRA8888 output
 * buffer when rendering is enabled.
 */
#include <emulibc.h>
#include <stdint.h>
#include <string.h>

#include "externals.h"
#include "gpu.h"
#include "draw.h"
#include "fps.h"
#include "pcsxr_bridge.h"

/* ---- Globals normally provided by dfxvideo/draw.c, fps.c, key.c, menu.c, zn.c ---- */
char *pCaptionText = NULL;
int iResX = 640;
int iResY = 480;
int32_t GlobalTextAddrX = 0, GlobalTextAddrY = 0, GlobalTextTP = 0;
int32_t GlobalTextREST = 0, GlobalTextABR = 0, GlobalTextPAGE = 0;
short ly0 = 0, lx0 = 0, ly1 = 0, lx1 = 0, ly2 = 0, lx2 = 0, ly3 = 0, lx3 = 0;
long lLowerpart = 0;
BOOL bIsFirstFrame = TRUE;
int iWinSize = 0;
BOOL bCheckMask = FALSE;
unsigned short sSetMask = 0;
unsigned long lSetMask = 0;
BOOL bDeviceOK = TRUE;
int iUseGammaVal = 2048;
int iMaintainAspect = 0;
int iDesktopCol = 32;
int iUseNoStretchBlt = 0;
int iShowFPS = 0;
int iFastFwd = 0;
int iDebugMode = 0;
int iFVDisplay = 0;
PSXPoint_t ptCursorPoint[8];
unsigned short usCursorActive = 0;

uint32_t dwCoreFlags = 0;
unsigned long ulKeybits = 0;
char *pConfigFile = NULL;

int UseFrameLimit = 0;
int UseFrameSkip = 0;
float fFrameRate = 60.0f;
int iFrameLimit = 0;
float fFrameRateHz = 60.0f;
float fps_skip = 0.0f;
float fps_cur = 60.0f;

uint32_t dwGPUVersion = 0;
int iGPUHeight = 512;
int iGPUHeightMask = 511;
int GlobalTextIL = 0;
int iTileCheat = 0;

/* ---- Chimera output buffer (pure output: invisible so turbo states match) ---- */
ECL_INVISIBLE static uint32_t g_videoOut[PCSXR_VID_MAX_W * PCSXR_VID_MAX_H];
ECL_INVISIBLE static int g_renderEnabled = 1;

/* Dimensions stay in visible guest memory and are updated every frame whether
 * drawing is enabled or not, so width/height travel cleanly in savestates. */
static int g_vwidth = 320;
static int g_vheight = 240;
static int g_cfgDither = 1;

/* ---- Forward declarations of dfxvideo/gpu.c exports ---- */
extern long GPUinit(void);
extern long GPUshutdown(void);
extern long GPUopen(unsigned long *disp, char *CapText, char *CfgFile);
extern long GPUclose(void);
extern uint32_t GPUreadStatus(void);
extern uint32_t GPUreadData(void);
extern void GPUreadDataMem(uint32_t *pMem, int iSize);
extern void GPUwriteStatus(uint32_t gdata);
extern void GPUwriteData(uint32_t gdata);
extern void GPUwriteDataMem(uint32_t *pMem, int iSize);
extern long GPUdmaChain(uint32_t *baseAddrL, uint32_t addr);
extern void GPUupdateLace(void);
extern long GPUfreeze(uint32_t ulGetFreezeData, void *pF);
extern void GPUhSync(int val);
extern void GPUvBlank(int val);
extern void GPUdisplayText(char *pText);
extern void GPUcursor(int iPlayer, int x, int y);
extern void GPUvisualVibration(uint32_t iSmall, uint32_t iBig);
extern void GPUmakeSnapshot(void);
extern void GPUgetScreenPic(unsigned char *pMem);
extern void GPUshowScreenPic(unsigned char *pMem);

void pcsxr_video_get_funcs(struct pcsxr_gpu_funcs *out)
{
	out->init = GPUinit;
	out->shutdown = GPUshutdown;
	out->open = GPUopen;
	out->close = GPUclose;
	out->readStatus = GPUreadStatus;
	out->readData = GPUreadData;
	out->readDataMem = GPUreadDataMem;
	out->writeStatus = GPUwriteStatus;
	out->writeData = GPUwriteData;
	out->writeDataMem = GPUwriteDataMem;
	out->dmaChain = GPUdmaChain;
	out->updateLace = GPUupdateLace;
	out->freeze = GPUfreeze;
	out->hSync = GPUhSync;
	out->vBlank = GPUvBlank;
	out->displayText = GPUdisplayText;
	out->cursor = GPUcursor;
	out->visualVibration = GPUvisualVibration;
	out->makeSnapshot = GPUmakeSnapshot;
	out->getScreenPic = GPUgetScreenPic;
	out->showScreenPic = GPUshowScreenPic;
}

void pcsxr_video_configure(int dither_mode)
{
	if (dither_mode < 0) dither_mode = 0;
	if (dither_mode > 2) dither_mode = 2;
	g_cfgDither = dither_mode;
	iUseDither = dither_mode;
}

void pcsxr_video_set_rendering(int enabled)
{
	g_renderEnabled = enabled != 0;
}

static void convert_vram_to_bgra(int pal_mode)
{
	int w = PSXDisplay.DisplayMode.x;
	int h = PSXDisplay.DisplayMode.y;

	if (w <= 0) w = 320;
	if (h <= 0) h = pal_mode ? 256 : 240;
	if (w > PCSXR_VID_MAX_W) w = PCSXR_VID_MAX_W;
	if (h > PCSXR_VID_MAX_H) h = PCSXR_VID_MAX_H;

	g_vwidth = w;
	g_vheight = h;

	if (!g_renderEnabled)
		return;

	if (PSXDisplay.Disabled || psxVuw == NULL)
	{
		size_t total = (size_t)w * (size_t)h;
		for (size_t i = 0; i < total; i++)
			g_videoOut[i] = 0xFF000000u;
		return;
	}

	const int start_x = PSXDisplay.DisplayPosition.x & 1023;
	const int start_y = PSXDisplay.DisplayPosition.y & 511;

	if (PSXDisplay.RGB24)
	{
		for (int y = 0; y < h; y++)
		{
			const int vy = (start_y + y) & 511;
			const uint8_t *row = (const uint8_t *)&psxVuw[vy * 1024];
			uint32_t *dst = g_videoOut + (size_t)y * (size_t)w;
			int byte_off = start_x * 2;
			for (int x = 0; x < w; x++)
			{
				const int off = (byte_off + x * 3) & 2047;
				const uint32_t r = row[off];
				const uint32_t g = row[(off + 1) & 2047];
				const uint32_t b = row[(off + 2) & 2047];
				dst[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
			}
		}
	}
	else
	{
		for (int y = 0; y < h; y++)
		{
			const int vy = (start_y + y) & 511;
			const uint16_t *row = &psxVuw[vy * 1024];
			uint32_t *dst = g_videoOut + (size_t)y * (size_t)w;
			for (int x = 0; x < w; x++)
			{
				const uint16_t c = row[(start_x + x) & 1023];
				const uint32_t r5 = (uint32_t)(c & 0x1Fu);
				const uint32_t g5 = (uint32_t)((c >> 5) & 0x1Fu);
				const uint32_t b5 = (uint32_t)((c >> 10) & 0x1Fu);
				const uint32_t r = (r5 << 3) | (r5 >> 2);
				const uint32_t g = (g5 << 3) | (g5 >> 2);
				const uint32_t b = (b5 << 3) | (b5 >> 2);
				dst[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
			}
		}
	}
}

void pcsxr_video_present(int pal_mode)
{
	convert_vram_to_bgra(pal_mode);
}

uint32_t *pcsxr_video_get_bgra(void) { return g_videoOut; }
int pcsxr_video_get_width(void) { return g_vwidth; }
int pcsxr_video_get_height(void) { return g_vheight; }
uint8_t *pcsxr_video_get_vram(void) { return (uint8_t *)psxVub; }

/* ---- dfxvideo display/config/fps/menu/key stubs ---- */
void GPU_ReadConfig(void)
{
	iResX = 640;
	iResY = 480;
	iColDepth = 32;
	iWindowMode = 1;
	iUseDither = g_cfgDither;
	UseFrameLimit = 0;
	UseFrameSkip = 0;
	iFrameLimit = 0;
	iUseFixes = 0;
	dwCfgFixes = 0;
	dwActFixes = 0;
	iFastFwd = 0;
	iShowFPS = 0;
}

unsigned long ulInitDisplay(void)
{
	bIsFirstFrame = FALSE;
	bDeviceOK = TRUE;
	return 1;
}

void CloseDisplay(void) {}

void DoBufferSwap(void)
{
	bIsFirstFrame = FALSE;
	convert_vram_to_bgra(PSXDisplay.PAL != 0);
}

void DoClearScreenBuffer(void) {}

void DoClearFrontBuffer(void)
{
	if (!g_renderEnabled)
		return;
	size_t total = (size_t)g_vwidth * (size_t)g_vheight;
	for (size_t i = 0; i < total; i++)
		g_videoOut[i] = 0xFF000000u;
}

void CreatePic(unsigned char *pMem) { (void)pMem; }
void DestroyPic(void) {}
void DisplayPic(void) {}
void ShowGpuPic(void) {}
void ShowTextGpuPic(void) {}

void BuildDispMenu(int iInc) { (void)iInc; }
void ReleaseKeyHandler(void) {}

void FrameCap(void) {}
void FrameSkip(void) {}
void calcfps(void) {}
void PCFrameCap(void) {}
void PCcalcfps(void) {}
void SetAutoFrameCap(void) {}
void SetFPSHandler(void) {}
void InitFPS(void) {}
void CheckFrameRate(void) {}
void SoftDlgProc(void) {}
void AboutDlgProc(void) {}
