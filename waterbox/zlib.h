/* zlib.h - minimal zlib compatibility shim over vendored MIT miniz.
 *
 * libpcsxcore uses zlib in two places:
 *   1. cdriso.c (uncompress2_internal): raw deflate decompression
 *      (inflateInit2 with windowBits = -15) for .pbp and .cbn/.cbin images.
 *   2. misc.c / *Freeze(): legacy gzip savestates, which Chimera never calls
 *      because miniBox captures whole-machine memory snapshots.
 */
#ifndef PCSXR_CHIMERA_ZLIB_SHIM_H
#define PCSXR_CHIMERA_ZLIB_SHIM_H

#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS

#include "miniz/miniz.h"

typedef void *gzFile;

static inline gzFile gzopen(const char *path, const char *mode)
{
	(void)path;
	(void)mode;
	return NULL;
}

static inline gzFile gzdopen(int fd, const char *mode)
{
	(void)fd;
	(void)mode;
	return NULL;
}

static inline int gzread(gzFile file, void *buf, unsigned len)
{
	(void)file;
	(void)buf;
	(void)len;
	return -1;
}

static inline int gzwrite(gzFile file, const void *buf, unsigned len)
{
	(void)file;
	(void)buf;
	(void)len;
	return -1;
}

static inline int gzclose(gzFile file)
{
	(void)file;
	return 0;
}

static inline long gztell(gzFile file)
{
	(void)file;
	return 0;
}

#endif /* PCSXR_CHIMERA_ZLIB_SHIM_H */
