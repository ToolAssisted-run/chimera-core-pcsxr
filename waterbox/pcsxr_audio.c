/* pcsxr_audio.c - headless deterministic audio backend for P.E.Op.S. SPU (dfsound).
 *
 * Forces synchronous iUseTimer = 2 (driven purely by SPUasync CPU cycles from
 * psxcounters.c with zero OS threads and zero wall-clock pitch adjustments) and
 * collects the mixed 44100 Hz stereo int16_t stream into an ECL_INVISIBLE
 * per-frame output buffer.
 */
#include <emulibc.h>
#include <stdint.h>
#include <string.h>

#include "stdafx.h"
#include "externals.h"
#include "pcsxr_bridge.h"

ECL_INVISIBLE static int16_t g_soundBuffer[PCSXR_AUDIO_MAX_SAMPLES * 2];
ECL_INVISIBLE static int g_soundFrames = 0;

static int g_cfgReverb = 2;
static int g_cfgInterpolation = 2;
static int g_cfgSpuIrqWait = 1;

/* ---- Forward declarations of dfsound exports ---- */
extern long SPUinit(void);
extern long SPUshutdown(void);
extern long SPUopen(void);
extern long SPUclose(void);
extern void SPUwriteRegister(unsigned long reg, unsigned short val);
extern unsigned short SPUreadRegister(unsigned long reg);
extern void SPUwriteDMA(unsigned short val);
extern unsigned short SPUreadDMA(void);
extern void SPUwriteDMAMem(unsigned short *pusPSXMem, int iSize);
extern void SPUreadDMAMem(unsigned short *pusPSXMem, int iSize);
extern void SPUplayADPCMchannel(xa_decode_t *xap);
extern void SPUplayCDDAchannel(short *pcm, int nbytes);
extern void SPUregisterCallback(void (*callback)(void));
extern void SPUasync(unsigned long cycle);

static void wrap_playADPCMchannel(void *xap)
{
	SPUplayADPCMchannel((xa_decode_t *)xap);
}

static void wrap_async(uint32_t cycle)
{
	SPUasync((unsigned long)cycle);
}

void pcsxr_audio_get_funcs(struct pcsxr_spu_funcs *out)
{
	out->init = SPUinit;
	out->shutdown = SPUshutdown;
	out->open = SPUopen;
	out->close = SPUclose;
	out->writeRegister = SPUwriteRegister;
	out->readRegister = SPUreadRegister;
	out->writeDMA = SPUwriteDMA;
	out->readDMA = SPUreadDMA;
	out->writeDMAMem = SPUwriteDMAMem;
	out->readDMAMem = SPUreadDMAMem;
	out->playADPCMchannel = wrap_playADPCMchannel;
	out->playCDDAchannel = SPUplayCDDAchannel;
	out->registerCallback = SPUregisterCallback;
	out->async = wrap_async;
}

void pcsxr_audio_configure(int reverb_mode, int interpolation_mode, int spu_irq_wait)
{
	if (reverb_mode < 0) reverb_mode = 0;
	if (reverb_mode > 2) reverb_mode = 2;
	if (interpolation_mode < 0) interpolation_mode = 0;
	if (interpolation_mode > 3) interpolation_mode = 3;
	g_cfgReverb = reverb_mode;
	g_cfgInterpolation = interpolation_mode;
	g_cfgSpuIrqWait = spu_irq_wait != 0 ? 1 : 0;
}

void pcsxr_audio_begin_frame(void)
{
	g_soundFrames = 0;
}

int16_t *pcsxr_audio_get_buffer(void) { return g_soundBuffer; }
int pcsxr_audio_get_sample_count(void) { return g_soundFrames; }
uint8_t *pcsxr_audio_get_ram(void) { return (uint8_t *)spuMem; }

/* ---- dfsound config and OS audio backend hooks ---- */
void SPU_ReadConfig(void)
{
	iVolume = 2;
	iXAPitch = 0;
	iUseTimer = 2; /* synchronous SPUasync only, never spawn a thread */
	iSPUIRQWait = g_cfgSpuIrqWait;
	iUseReverb = g_cfgReverb;
	iUseInterpolation = g_cfgInterpolation;
	iDisStereo = 0;
	iFreqResponse = 0;
	iDebugMode = 0;
	iRecordMode = 0;
}

void SetupSound(void) {}
void RemoveSound(void) {}

unsigned long SoundGetBytesBuffered(void)
{
	return 0;
}

void SoundFeedStreamData(unsigned char *pSound, long lBytes)
{
	if (pSound == NULL || lBytes <= 0)
		return;
	int frames = (int)(lBytes / 4); /* stereo 16-bit = 4 bytes per frame */
	int room = PCSXR_AUDIO_MAX_SAMPLES - g_soundFrames;
	if (frames > room)
		frames = room;
	if (frames > 0)
	{
		memcpy(g_soundBuffer + (size_t)g_soundFrames * 2, pSound, (size_t)frames * 4);
		g_soundFrames += frames;
	}
}
