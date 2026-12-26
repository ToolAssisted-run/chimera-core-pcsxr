/* pcsxr_bridge.h - internal glue between cinterface.c and the statically
 * linked PCSX-Reloaded GPU, SPU, and PAD plugin modules.
 */
#ifndef PCSXR_BRIDGE_H
#define PCSXR_BRIDGE_H

#include <stdint.h>

/* ---- Video (plugins/dfxvideo + waterbox/pcsxr_video.c) ---- */
#define PCSXR_VID_MAX_W 640
#define PCSXR_VID_MAX_H 576

struct pcsxr_gpu_funcs {
	long (*init)(void);
	long (*shutdown)(void);
	long (*open)(unsigned long *, char *, char *);
	long (*close)(void);
	uint32_t (*readStatus)(void);
	uint32_t (*readData)(void);
	void (*readDataMem)(uint32_t *, int);
	void (*writeStatus)(uint32_t);
	void (*writeData)(uint32_t);
	void (*writeDataMem)(uint32_t *, int);
	long (*dmaChain)(uint32_t *, uint32_t);
	void (*updateLace)(void);
	long (*freeze)(uint32_t, void *);
	void (*hSync)(int);
	void (*vBlank)(int);
	void (*displayText)(char *);
	void (*cursor)(int, int, int);
	void (*visualVibration)(uint32_t, uint32_t);
	void (*makeSnapshot)(void);
	void (*getScreenPic)(unsigned char *);
	void (*showScreenPic)(unsigned char *);
};

void pcsxr_video_get_funcs(struct pcsxr_gpu_funcs *out);
void pcsxr_video_configure(int dither_mode);
void pcsxr_video_set_rendering(int enabled);
void pcsxr_video_present(int pal_mode);
uint32_t *pcsxr_video_get_bgra(void);
int pcsxr_video_get_width(void);
int pcsxr_video_get_height(void);
uint8_t *pcsxr_video_get_vram(void);

/* ---- Audio (plugins/dfsound + waterbox/pcsxr_audio.c) ---- */
#define PCSXR_AUDIO_MAX_SAMPLES 4096

struct pcsxr_spu_funcs {
	long (*init)(void);
	long (*shutdown)(void);
	long (*open)(void);
	long (*close)(void);
	void (*writeRegister)(unsigned long, unsigned short);
	unsigned short (*readRegister)(unsigned long);
	void (*writeDMA)(unsigned short);
	unsigned short (*readDMA)(void);
	void (*writeDMAMem)(unsigned short *, int);
	void (*readDMAMem)(unsigned short *, int);
	void (*playADPCMchannel)(void *);
	void (*playCDDAchannel)(short *, int);
	void (*registerCallback)(void (*callback)(void));
	void (*async)(uint32_t);
};

void pcsxr_audio_get_funcs(struct pcsxr_spu_funcs *out);
void pcsxr_audio_configure(int reverb_mode, int interpolation_mode, int spu_irq_wait);
void pcsxr_audio_begin_frame(void);
int16_t *pcsxr_audio_get_buffer(void);
int pcsxr_audio_get_sample_count(void);
uint8_t *pcsxr_audio_get_ram(void);

/* ---- Controllers (waterbox/pcsxr_pad.c) ---- */
#define PCSXR_PAD_NONE      0
#define PCSXR_PAD_DIGITAL   1
#define PCSXR_PAD_DUALSHOCK 2

/* Button wire layout (matches waterbox.config "input.buttons" order):
 *   P1: 0..16   (Up Down Left Right Start Select Square Cross Circle Triangle L1 R1 L2 R2 L3 R3 Analog)
 *   P2: 17..33  (same 17 buttons)
 *   Console: 34 Reset, 35 Previous Disc, 36 Next Disc, 37 Disc Swap
 */
#define PCSXR_BTN_PER_PORT  17
#define PCSXR_BTN_P1_BASE   0
#define PCSXR_BTN_P2_BASE   17
#define PCSXR_BTN_RESET     34
#define PCSXR_BTN_PREV_DISC 35
#define PCSXR_BTN_NEXT_DISC 36
#define PCSXR_BTN_DISC_SWAP 37
#define PCSXR_BTN_COUNT     38

/* Axis wire layout (matches waterbox.config "input.axes" order):
 *   P1: 0 LeftStickX, 1 LeftStickY, 2 RightStickX, 3 RightStickY
 *   P2: 4 LeftStickX, 5 LeftStickY, 6 RightStickX, 7 RightStickY
 */
#define PCSXR_AXES_PER_PORT 4
#define PCSXR_AXIS_COUNT    8

void pcsxr_pad_configure(int port1_type, int port2_type);
void pcsxr_pad_reset(void);
void pcsxr_pad_begin_frame(void);
void pcsxr_pad_set_button(int32_t index, int32_t state);
void pcsxr_pad_set_axis(int32_t index, int32_t value);
int pcsxr_pad_get_button(int32_t index);
int pcsxr_pad_input_was_read(void);
void pcsxr_pad_set_poll_callback(uint64_t fn);
void pcsxr_pad_bind_plugins(void);

/* ---- Frame / Drive / Verbose hooks (waterbox/pcsxr_plugins.c + cinterface.c) ---- */
extern int pcsxr_frame_done;
extern int pcsxr_verbose_log;
extern int pcsxr_is_exe_boot;
void pcsxr_notify_drive_activity(void);
void pcsxr_drive_begin_frame(void);
int pcsxr_drive_was_active(void);

#endif /* PCSXR_BRIDGE_H */
