#ifndef PCSXR_CHIMERA_CONFIG_H
#define PCSXR_CHIMERA_CONFIG_H

#include <limits.h>

#define PACKAGE_VERSION "1.9.95"
#ifndef MAXPATHLEN
#define MAXPATHLEN 4096
#endif

/* Always use the portable C MIPS R3000A interpreter for deterministic
 * execution across x86_64 and aarch64. */
#ifndef NOPSXREC
#define NOPSXREC 1
#endif

/* Disable POSIX shared-memory rewind states (Chimera manages states). */
#ifndef NO_RT_SHM
#define NO_RT_SHM 1
#endif

#ifndef PCSXR_CHIMERA
#define PCSXR_CHIMERA 1
#endif

#ifndef PCSXR_HEADLESS
#define PCSXR_HEADLESS 1
#endif

#ifndef PCSXR_STATIC_PLUGINS
#define PCSXR_STATIC_PLUGINS 1
#endif

#endif /* PCSXR_CHIMERA_CONFIG_H */
