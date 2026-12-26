/* gate-harness.h - shared replay-and-digest loop for run-native and run-wbx.
 *
 * Drives both builds over the exact same frame schedule, input pattern, and
 * optional turbo / rerecord / host-stall checks, digesting video, audio, lag,
 * and every memory domain per frame so native and sandboxed outputs diff directly.
 */
#ifndef GATE_HARNESS_H
#define GATE_HARNESS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GATE_BTN_COUNT 38

struct gate_core
{
	int (*init)(void);
	const char *(*load_error)(void);
	void (*set_button)(int32_t index, int32_t state);
	void (*set_axis)(int32_t index, int32_t value);
	void (*frame)(uint64_t packed);
	const uint32_t *(*video)(int *w, int *h);
	const int16_t *(*audio)(int *n);
	int (*input_was_read)(void);
	int (*domain_count)(void);
	const char *(*domain_name)(int i);
	const uint8_t *(*domain_ptr)(int i);
	int64_t (*domain_size)(int i);
	int (*vsync_numerator)(void);
	int (*vsync_denominator)(void);
	int32_t (*savedata_count)(void);
	const char *(*savedata_name)(int32_t i);
	int64_t (*savedata_size)(int32_t i);
	const uint8_t *(*savedata_buffer)(int32_t i);
	void (*pre_frame)(void);
	void (*set_rendering)(int on);
};

struct gate_opts
{
	long frames;
	const char *screenshotPath;
	int exercise;
	struct { const char *domain; const char *path; } dumps[8];
	int dumpCount;
	const char *savedataDir;
	int turbo;
	long turboSettle;
	long stallMs;
	long stallFrame;
	struct { long first, count; int index; } press[8];
	int presses;
};

static uint64_t gate_fnv(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = (const uint8_t *)p;
	if (!h) h = 1469598103934665603ULL;
	for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; }
	return h;
}

static void gate_exercise_pad(long frame, uint8_t *buttons)
{
	uint64_t x = (uint64_t)frame * 6364136223846793005ULL + 1442695040888963407ULL;
	x ^= x >> 33;
	/* Exercise P1 standard buttons (0..13), avoiding contradictory D-pad pairs */
	for (int k = 0; k < 14; k++)
		buttons[k] = (uint8_t)((x >> k) & 1);
	if (buttons[0] && buttons[1]) buttons[1] = 0;
	if (buttons[2] && buttons[3]) buttons[3] = 0;
}

static int gate_write_tga(const char *path, const uint32_t *bgra, int w, int h)
{
	FILE *f = fopen(path, "wb");
	if (!f) return 0;
	uint8_t hdr[18] = { 0 };
	hdr[2] = 2;
	hdr[12] = (uint8_t)(w & 0xff); hdr[13] = (uint8_t)((w >> 8) & 0xff);
	hdr[14] = (uint8_t)(h & 0xff); hdr[15] = (uint8_t)((h >> 8) & 0xff);
	hdr[16] = 32;
	hdr[17] = 0x20; /* top-left origin */
	fwrite(hdr, 1, 18, f);
	fwrite(bgra, 4, (size_t)w * (size_t)h, f);
	fclose(f);
	return 1;
}

static int gate_run(const struct gate_core *c, const struct gate_opts *o)
{
	if (c->init() != 1)
	{
		fprintf(stderr, "Init failed: %s\n", c->load_error ? c->load_error() : "?");
		return 1;
	}

	const long frames = o->frames;
	const long tail = frames / 2;
	const long hashFrom = tail + o->turboSettle;
	uint64_t vh = 0, th = 0, ah = 0;
	long lag = 0;
	long totalAudio = 0;
	uint8_t buttons[GATE_BTN_COUNT];

	for (long f = 0; f < frames; f++)
	{
		if (o->stallMs > 0 && f == o->stallFrame)
			usleep((useconds_t)(o->stallMs * 1000));

		memset(buttons, 0, sizeof buttons);
		if (o->exercise)
			gate_exercise_pad(f, buttons);

		for (int pi = 0; pi < o->presses; pi++)
			if (f >= o->press[pi].first && f < o->press[pi].first + o->press[pi].count
				&& o->press[pi].index >= 0 && o->press[pi].index < GATE_BTN_COUNT)
				buttons[o->press[pi].index] = 1;

		if (o->turbo && c->set_rendering)
			c->set_rendering(f >= tail);

		if (c->pre_frame)
			c->pre_frame();

		uint64_t packed = 0;
		for (int i = 0; i < GATE_BTN_COUNT; i++)
		{
			c->set_button(i, buttons[i]);
			if (buttons[i])
				packed |= (1ULL << i);
		}

		c->frame(packed);

		int w = 0, h = 0, n = 0;
		const uint32_t *video = c->video(&w, &h);
		const int16_t *audio = c->audio(&n);
		totalAudio += n;
		vh = gate_fnv(vh, &w, sizeof w);
		vh = gate_fnv(vh, &h, sizeof h);
		vh = gate_fnv(vh, video, (size_t)w * (size_t)h * 4);
		if (f >= hashFrom)
		{
			th = gate_fnv(th, &w, sizeof w);
			th = gate_fnv(th, &h, sizeof h);
			th = gate_fnv(th, video, (size_t)w * (size_t)h * 4);
		}
		ah = gate_fnv(ah, audio, (size_t)n * 2 * sizeof(int16_t));
		if (!c->input_was_read())
			lag++;

		if (o->screenshotPath && f == frames - 1)
			gate_write_tga(o->screenshotPath, video, w, h);
	}

	printf("frames=%ld\n", frames);
	printf("vsync=%d/%d\n", c->vsync_numerator(), c->vsync_denominator());
	printf("audioSamples=%ld\n", totalAudio);
	printf("videoHash=%016llx\n", (unsigned long long)vh);
	printf("tailVideoHash=%016llx\n", (unsigned long long)th);
	printf("audioHash=%016llx\n", (unsigned long long)ah);
	printf("lagFrames=%ld\n", lag);
	int nd = c->domain_count();
	for (int i = 0; i < nd; i++)
	{
		uint64_t dh = gate_fnv(0, c->domain_ptr(i), (size_t)c->domain_size(i));
		printf("domain[%s]=%016llx\n", c->domain_name(i), (unsigned long long)dh);
	}

	if (o->savedataDir)
	{
		int32_t count = c->savedata_count();
		printf("savedataFiles=%d\n", count);
		for (int32_t i = 0; i < count; i++)
		{
			char path[4096];
			snprintf(path, sizeof path, "%s/%s", o->savedataDir, c->savedata_name(i));
			FILE *f = fopen(path, "wb");
			if (!f) { perror(path); return 1; }
			fwrite(c->savedata_buffer(i), 1, (size_t)c->savedata_size(i), f);
			fclose(f);
		}
	}

	for (int d = 0; d < o->dumpCount; d++)
	{
		int found = 0;
		for (int i = 0; i < nd; i++)
		{
			if (strcmp(c->domain_name(i), o->dumps[d].domain) != 0)
				continue;
			FILE *f = fopen(o->dumps[d].path, "wb");
			if (!f) { perror(o->dumps[d].path); return 1; }
			fwrite(c->domain_ptr(i), 1, (size_t)c->domain_size(i), f);
			fclose(f);
			found = 1;
			break;
		}
		if (!found)
		{
			fprintf(stderr, "no such domain to dump: %s\n", o->dumps[d].domain);
			return 1;
		}
	}
	return 0;
}

static int gate_parse_opts(int argc, char **argv, int first, struct gate_opts *o)
{
	memset(o, 0, sizeof *o);
	o->frames = 120;
	o->stallFrame = 30;
	for (int i = first; i < argc; i++)
	{
		if (!strcmp(argv[i], "--frames") && i + 1 < argc) o->frames = strtol(argv[++i], 0, 0);
		else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) o->screenshotPath = argv[++i];
		else if (!strcmp(argv[i], "--exercise")) o->exercise = 1;
		else if (!strcmp(argv[i], "--press") && i + 1 < argc)
		{
			long pfirst = 0, pcount = 0; int pindex = -1;
			if (o->presses >= 8) { fprintf(stderr, "too many --press\n"); return 0; }
			if (sscanf(argv[++i], "%ld:%ld:%d", &pfirst, &pcount, &pindex) != 3)
			{
				fprintf(stderr, "--press wants <frame>:<count>:<wire index>\n");
				return 0;
			}
			o->press[o->presses].first = pfirst;
			o->press[o->presses].count = pcount;
			o->press[o->presses].index = pindex;
			o->presses++;
		}
		else if (!strcmp(argv[i], "--dump-domain") && i + 2 < argc)
		{
			if (o->dumpCount >= 8) { fprintf(stderr, "too many --dump-domain\n"); return 0; }
			o->dumps[o->dumpCount].domain = argv[++i];
			o->dumps[o->dumpCount].path = argv[++i];
			o->dumpCount++;
		}
		else if (!strcmp(argv[i], "--savedata-out") && i + 1 < argc) o->savedataDir = argv[++i];
		else if (!strcmp(argv[i], "--turbo")) o->turbo = 1;
		else if (!strcmp(argv[i], "--turbo-settle") && i + 1 < argc) o->turboSettle = strtol(argv[++i], 0, 0);
		else if (!strcmp(argv[i], "--stall-ms") && i + 1 < argc) o->stallMs = strtol(argv[++i], 0, 0);
		else if (!strcmp(argv[i], "--rerecord")) ; /* run-wbx's */
		else if (!strcmp(argv[i], "--save-state") && i + 1 < argc) i++; /* run-wbx's */
		else if (!strcmp(argv[i], "--load-state") && i + 1 < argc) i++; /* run-wbx's */
		else { fprintf(stderr, "unknown argument %s\n", argv[i]); return 0; }
	}
	return 1;
}

#endif /* GATE_HARNESS_H */
