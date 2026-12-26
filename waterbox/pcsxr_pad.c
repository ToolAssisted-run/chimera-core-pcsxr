/* pcsxr_pad.c - deterministic PlayStation controller ports 1 and 2.
 *
 * Implements Standard Digital (0x41) and DualShock (0x73/0x41 with config
 * commands 0x42..0x4D) controllers directly on the PCSX-Reloaded PAD plugin
 * interface. Every SIO poll raises InputWasRead and invokes Chimera's optional
 * input-poll callback.
 */
#include <emulibc.h>
#include <stdint.h>
#include <string.h>

#include "psxcommon.h"
#include "plugins.h"
#include "pcsxr_bridge.h"

/* Button wire offsets within each 17-button player block */
#define P_UP       0
#define P_DOWN     1
#define P_LEFT     2
#define P_RIGHT    3
#define P_START    4
#define P_SELECT   5
#define P_SQUARE   6
#define P_CROSS    7
#define P_CIRCLE   8
#define P_TRIANGLE 9
#define P_L1       10
#define P_R1       11
#define P_L2       12
#define P_R2       13
#define P_L3       14
#define P_R3       15
#define P_ANALOG   16

typedef struct {
	int type;           /* PCSXR_PAD_NONE / DIGITAL / DUALSHOCK */
	uint8_t analogMode; /* DualShock: 1 = analog (0x73), 0 = digital (0x41) */
	uint8_t analogLock; /* DualShock: 1 = locked by cmd 0x44 */
	uint8_t configMode; /* DualShock: 1 = in config mode (0xF3) */
	uint8_t prevAnalogBtn;
	uint8_t cmd;
	uint8_t resp[16];
	int respLen;
	int respPos;
} pad_port_state;

static uint8_t g_buttons[PCSXR_BTN_COUNT];
static int32_t g_axes[PCSXR_AXIS_COUNT];
static pad_port_state g_ports[2];
static int g_inputWasRead;

/* Host input-poll callback: invisible (not part of savestate). */
ECL_INVISIBLE static uintptr_t (*g_inputPollCb)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

void pcsxr_pad_configure(int port1_type, int port2_type)
{
	memset(g_ports, 0, sizeof g_ports);
	g_ports[0].type = port1_type;
	g_ports[1].type = port2_type;
	/* Start DualShock in analog mode (Red LED) if DualShock is selected,
	 * matching user expectations when picking DualShock. Analog button can
	 * still toggle between digital (0x41) and analog (0x73) unless locked. */
	g_ports[0].analogMode = (port1_type == PCSXR_PAD_DUALSHOCK) ? 1 : 0;
	g_ports[1].analogMode = (port2_type == PCSXR_PAD_DUALSHOCK) ? 1 : 0;
	for (int i = 0; i < PCSXR_AXIS_COUNT; i++)
		g_axes[i] = 128;
}

void pcsxr_pad_reset(void)
{
	for (int p = 0; p < 2; p++)
	{
		g_ports[p].analogMode = (g_ports[p].type == PCSXR_PAD_DUALSHOCK) ? 1 : 0;
		g_ports[p].analogLock = 0;
		g_ports[p].configMode = 0;
		g_ports[p].prevAnalogBtn = 0;
		g_ports[p].cmd = 0;
		g_ports[p].respLen = 0;
		g_ports[p].respPos = 0;
	}
}

void pcsxr_pad_begin_frame(void)
{
	g_inputWasRead = 0;
	for (int p = 0; p < 2; p++)
	{
		int base = p == 0 ? PCSXR_BTN_P1_BASE : PCSXR_BTN_P2_BASE;
		uint8_t cur = g_buttons[base + P_ANALOG];
		if (g_ports[p].type == PCSXR_PAD_DUALSHOCK && cur && !g_ports[p].prevAnalogBtn && !g_ports[p].analogLock)
			g_ports[p].analogMode = !g_ports[p].analogMode;
		g_ports[p].prevAnalogBtn = cur;
	}
}

void pcsxr_pad_set_button(int32_t index, int32_t state)
{
	if (index >= 0 && index < PCSXR_BTN_COUNT)
		g_buttons[index] = state != 0 ? 1 : 0;
}

void pcsxr_pad_set_axis(int32_t index, int32_t value)
{
	if (index >= 0 && index < PCSXR_AXIS_COUNT)
	{
		if (value < 0) value = 0;
		if (value > 255) value = 255;
		g_axes[index] = value;
	}
}

int pcsxr_pad_get_button(int32_t index)
{
	if (index >= 0 && index < PCSXR_BTN_COUNT)
		return g_buttons[index];
	return 0;
}

int pcsxr_pad_input_was_read(void)
{
	return g_inputWasRead;
}

void pcsxr_pad_set_poll_callback(uint64_t fn)
{
	g_inputPollCb = (uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))(uintptr_t)fn;
}

static uint16_t encode_buttons(int port)
{
	const uint8_t *b = &g_buttons[port == 0 ? PCSXR_BTN_P1_BASE : PCSXR_BTN_P2_BASE];
	uint16_t bits = 0xFFFFu; /* active low */
	if (b[P_SELECT])   bits &= ~(1u << 0);
	if (b[P_L3])       bits &= ~(1u << 1);
	if (b[P_R3])       bits &= ~(1u << 2);
	if (b[P_START])    bits &= ~(1u << 3);
	if (b[P_UP])       bits &= ~(1u << 4);
	if (b[P_RIGHT])    bits &= ~(1u << 5);
	if (b[P_DOWN])     bits &= ~(1u << 6);
	if (b[P_LEFT])     bits &= ~(1u << 7);
	if (b[P_L2])       bits &= ~(1u << 8);
	if (b[P_R2])       bits &= ~(1u << 9);
	if (b[P_L1])       bits &= ~(1u << 10);
	if (b[P_R1])       bits &= ~(1u << 11);
	if (b[P_TRIANGLE]) bits &= ~(1u << 12);
	if (b[P_CIRCLE])   bits &= ~(1u << 13);
	if (b[P_CROSS])    bits &= ~(1u << 14);
	if (b[P_SQUARE])   bits &= ~(1u << 15);
	return bits;
}

static unsigned char port_start_poll(int port)
{
	pad_port_state *ps = &g_ports[port];
	ps->cmd = 0;
	ps->respLen = 0;
	ps->respPos = 0;
	if (ps->type == PCSXR_PAD_NONE)
		return 0xFF;
	g_inputWasRead = 1;
	if (g_inputPollCb != NULL)
		g_inputPollCb(0, 0, 0, 0, 0, 0);
	return 0xFF;
}

static unsigned char port_poll(int port, unsigned char value)
{
	pad_port_state *ps = &g_ports[port];
	if (ps->type == PCSXR_PAD_NONE)
		return 0xFF;

	if (ps->respPos == 0)
	{
		ps->cmd = value;
		uint16_t btns = encode_buttons(port);
		int abase = port * PCSXR_AXES_PER_PORT;
		uint8_t lx = (uint8_t)g_axes[abase + 0];
		uint8_t ly = (uint8_t)g_axes[abase + 1];
		uint8_t rx = (uint8_t)g_axes[abase + 2];
		uint8_t ry = (uint8_t)g_axes[abase + 3];

		if (ps->type == PCSXR_PAD_DIGITAL)
		{
			if (value == 0x42)
			{
				ps->resp[0] = 0x41;
				ps->resp[1] = 0x5A;
				ps->resp[2] = (uint8_t)(btns & 0xFF);
				ps->resp[3] = (uint8_t)(btns >> 8);
				ps->respLen = 4;
			}
			else
			{
				ps->resp[0] = 0xFF;
				ps->respLen = 1;
			}
		}
		else /* PCSXR_PAD_DUALSHOCK */
		{
			uint8_t id = ps->configMode ? 0xF3 : (ps->analogMode ? 0x73 : 0x41);
			switch (value)
			{
			case 0x42: /* Poll */
				ps->resp[0] = id;
				ps->resp[1] = 0x5A;
				ps->resp[2] = (uint8_t)(btns & 0xFF);
				ps->resp[3] = (uint8_t)(btns >> 8);
				if (ps->analogMode || ps->configMode)
				{
					ps->resp[4] = rx;
					ps->resp[5] = ry;
					ps->resp[6] = lx;
					ps->resp[7] = ly;
					ps->respLen = 8;
				}
				else
				{
					ps->respLen = 4;
				}
				break;
			case 0x43: /* Enter/Exit Config Mode */
				ps->resp[0] = id;
				ps->resp[1] = 0x5A;
				if (ps->configMode)
				{
					memset(&ps->resp[2], 0x00, 6);
					ps->respLen = 8;
				}
				else
				{
					ps->resp[2] = (uint8_t)(btns & 0xFF);
					ps->resp[3] = (uint8_t)(btns >> 8);
					if (ps->analogMode)
					{
						ps->resp[4] = rx;
						ps->resp[5] = ry;
						ps->resp[6] = lx;
						ps->resp[7] = ly;
						ps->respLen = 8;
					}
					else
					{
						ps->respLen = 4;
					}
				}
				break;
			case 0x44: /* Set Analog/Digital Mode (config mode only) */
				if (ps->configMode)
				{
					ps->resp[0] = 0xF3;
					ps->resp[1] = 0x5A;
					memset(&ps->resp[2], 0x00, 6);
					ps->respLen = 8;
				}
				else
				{
					ps->resp[0] = 0xFF;
					ps->respLen = 1;
				}
				break;
			case 0x45: /* Query Model (DualShock 1) */
				if (ps->configMode)
				{
					ps->resp[0] = 0xF3;
					ps->resp[1] = 0x5A;
					ps->resp[2] = 0x01;
					ps->resp[3] = 0x02;
					ps->resp[4] = ps->analogMode ? 0x01 : 0x00;
					ps->resp[5] = 0x02;
					ps->resp[6] = 0x01;
					ps->resp[7] = 0x00;
					ps->respLen = 8;
				}
				else
				{
					ps->resp[0] = 0xFF;
					ps->respLen = 1;
				}
				break;
			case 0x46:
			case 0x47:
			case 0x4C:
			case 0x4D:
				if (ps->configMode)
				{
					ps->resp[0] = 0xF3;
					ps->resp[1] = 0x5A;
					memset(&ps->resp[2], 0x00, 6);
					if (value == 0x47) { ps->resp[4] = 0x02; ps->resp[6] = 0x01; }
					if (value == 0x4D) { memset(&ps->resp[2], 0xFF, 6); }
					ps->respLen = 8;
				}
				else
				{
					ps->resp[0] = 0xFF;
					ps->respLen = 1;
				}
				break;
			default:
				ps->resp[0] = 0xFF;
				ps->respLen = 1;
				break;
			}
		}
		return ps->resp[ps->respPos++];
	}

	/* Handle parameter bytes of DualShock config commands */
	if (ps->type == PCSXR_PAD_DUALSHOCK)
	{
		if (ps->cmd == 0x43 && ps->respPos == 2)
			ps->configMode = (value == 0x01) ? 1 : 0;
		else if (ps->cmd == 0x44 && ps->configMode)
		{
			if (ps->respPos == 2) ps->analogMode = (value == 0x01) ? 1 : 0;
			else if (ps->respPos == 3) ps->analogLock = (value == 0x03) ? 1 : 0;
		}
		else if (ps->cmd == 0x46 && ps->configMode && ps->respPos == 2)
		{
			if (value == 0x00) { ps->resp[4] = 0x01; ps->resp[5] = 0x02; ps->resp[6] = 0x00; ps->resp[7] = 0x0A; }
			else               { ps->resp[4] = 0x01; ps->resp[5] = 0x01; ps->resp[6] = 0x01; ps->resp[7] = 0x14; }
		}
		else if (ps->cmd == 0x4C && ps->configMode && ps->respPos == 2)
		{
			ps->resp[5] = (value == 0x00) ? 0x04 : 0x07;
		}
	}

	if (ps->respPos < ps->respLen)
		return ps->resp[ps->respPos++];
	return 0xFF;
}

static long pad_init(long flags) { (void)flags; return 0; }
static long pad_shutdown(void) { return 0; }
static long pad_open(unsigned long *disp) { (void)disp; return 0; }
static long pad_close(void) { return 0; }
static long pad_configure(void) { return 0; }
static long pad_test(void) { return 0; }
static void pad_about(void) {}
static long pad_query(void) { return PSE_PAD_USE_PORT1 | PSE_PAD_USE_PORT2; }
static long pad_keypressed(void) { return 0; }
static void pad_register_vib(void (*cb)(uint32_t, uint32_t)) { (void)cb; }
static void pad_register_cur(void (*cb)(int, int, int)) { (void)cb; }

static long pad_read_port(int port, PadDataS *pad)
{
	if (!pad) return -1;
	memset(pad, 0, sizeof *pad);
	pad->controllerType = g_ports[port].type == PCSXR_PAD_DUALSHOCK
		? PSE_PAD_TYPE_ANALOGPAD : PSE_PAD_TYPE_STANDARD;
	pad->buttonStatus = encode_buttons(port);
	int abase = port * PCSXR_AXES_PER_PORT;
	pad->leftJoyX = (unsigned char)g_axes[abase + 0];
	pad->leftJoyY = (unsigned char)g_axes[abase + 1];
	pad->rightJoyX = (unsigned char)g_axes[abase + 2];
	pad->rightJoyY = (unsigned char)g_axes[abase + 3];
	return 0;
}

static long pad1_read_port1(PadDataS *pad) { return pad_read_port(0, pad); }
static long pad2_read_port2(PadDataS *pad) { return pad_read_port(1, pad); }
static unsigned char pad1_start_poll(int pad) { (void)pad; return port_start_poll(0); }
static unsigned char pad1_poll(unsigned char v) { return port_poll(0, v); }
static unsigned char pad2_start_poll(int pad) { (void)pad; return port_start_poll(1); }
static unsigned char pad2_poll(unsigned char v) { return port_poll(1, v); }

void pcsxr_pad_bind_plugins(void)
{
	PAD1_init = pad_init;
	PAD1_shutdown = pad_shutdown;
	PAD1_open = pad_open;
	PAD1_close = pad_close;
	PAD1_configure = pad_configure;
	PAD1_test = pad_test;
	PAD1_about = pad_about;
	PAD1_query = pad_query;
	PAD1_readPort1 = pad1_read_port1;
	PAD1_keypressed = pad_keypressed;
	PAD1_startPoll = pad1_start_poll;
	PAD1_poll = pad1_poll;
	PAD1_setSensitive = NULL;
	PAD1_registerVibration = pad_register_vib;
	PAD1_registerCursor = pad_register_cur;

	PAD2_init = pad_init;
	PAD2_shutdown = pad_shutdown;
	PAD2_open = pad_open;
	PAD2_close = pad_close;
	PAD2_configure = pad_configure;
	PAD2_test = pad_test;
	PAD2_about = pad_about;
	PAD2_query = pad_query;
	PAD2_readPort2 = pad2_read_port2;
	PAD2_keypressed = pad_keypressed;
	PAD2_startPoll = pad2_start_poll;
	PAD2_poll = pad2_poll;
	PAD2_setSensitive = NULL;
	PAD2_registerVibration = pad_register_vib;
	PAD2_registerCursor = pad_register_cur;
}
