# chimera-core-pcsxr: PCSX-Reloaded (PlayStation) in miniBox's sandbox,
# as a Chimera core.
#
# Native reference build (run-native + run-wbx under build/meson-native):
#     meson setup build/meson-native -Dminibox_dir=<miniBox> && ninja -C build/meson-native
# Guest (core.wbx) build via waterbox/setup-guest.sh:
#     sh waterbox/setup-guest.sh -m <miniBox> && ninja -C build/meson-guest core.wbx
project('chimera-core-pcsxr', 'c',
  default_options: ['c_std=gnu99', 'optimization=2', 'debug=false', 'warning_level=0'])

pcsxr = 'extern/pcsxr'

# Apply the Chimera patch series to the pristine extern/pcsxr submodule (idempotent).
run_command(files('waterbox/apply-patches.sh'), check: true)

mb = get_option('minibox_dir')
if mb == ''
  mb_candidate = meson.current_source_dir() / '../chimera/extern/chimera-common-minibox'
  if import('fs').is_dir(mb_candidate)
    mb = mb_candidate
  else
    error('pass -Dminibox_dir=<miniBox checkout> (or keep one at ../chimera/extern/chimera-common-minibox)')
  endif
endif

enable_dynarec = host_machine.cpu_family() == 'x86_64'

common_c_args = [
  '-DNDEBUG',
  '-DNO_RT_SHM',
  '-DPCSXR_CHIMERA',
  '-DPCSXR_HEADLESS',
  '-DPCSXR_STATIC_PLUGINS',
  '-fcommon',
  '-fno-strict-aliasing',
  '-fgnu89-inline',
  '-Wno-implicit-function-declaration',
  '-fomit-frame-pointer',
]
if not enable_dynarec
  common_c_args += ['-DNOPSXREC']
endif

# On aarch64 the guest builds with -ffp-contract=off; match it in the native
# reference so FMA contraction never diverges between native and sandboxed runs.
if not meson.is_cross_build() and host_machine.cpu_family() == 'aarch64'
  common_c_args += ['-ffp-contract=off']
endif

add_project_arguments(common_c_args, language: 'c')

native_inc = []
native_c_args = []
if not meson.is_cross_build()
  native_inc = [include_directories('waterbox/native-shim')]
  native_c_args = ['-I' + mb / 'source/guest/include', '-I' + mb / 'extern/jsmn']
endif

# 1. Vendored MIT miniz (inflate-only, for .pbp and .cbn/.cbin disc images)
miniz_lib = static_library('miniz',
  files('waterbox/miniz/miniz.c'),
  c_args: [
    '-DMINIZ_NO_STDIO',
    '-DMINIZ_NO_TIME',
    '-DMINIZ_NO_ARCHIVE_APIS',
    '-DMINIZ_NO_DEFLATE_APIS',
  ],
)

# 2. PCSX-Reloaded core (C R3000A interpreter + optional x86-64 dynarec; no socket.c / debug.c)
pcsxcore_inc = include_directories('waterbox', pcsxr / 'libpcsxcore')
pcsxcore_sources = files(
  pcsxr / 'libpcsxcore/psxbios.c',
  pcsxr / 'libpcsxcore/cdrom.c',
  pcsxr / 'libpcsxcore/psxcounters.c',
  pcsxr / 'libpcsxcore/psxdma.c',
  pcsxr / 'libpcsxcore/disr3000a.c',
  pcsxr / 'libpcsxcore/gpu.c',
  pcsxr / 'libpcsxcore/spu.c',
  pcsxr / 'libpcsxcore/sio.c',
  pcsxr / 'libpcsxcore/psxhw.c',
  pcsxr / 'libpcsxcore/mdec.c',
  pcsxr / 'libpcsxcore/psxmem.c',
  pcsxr / 'libpcsxcore/misc.c',
  pcsxr / 'libpcsxcore/plugins.c',
  pcsxr / 'libpcsxcore/decode_xa.c',
  pcsxr / 'libpcsxcore/r3000a.c',
  pcsxr / 'libpcsxcore/psxinterpreter.c',
  pcsxr / 'libpcsxcore/gte.c',
  pcsxr / 'libpcsxcore/psxhle.c',
  pcsxr / 'libpcsxcore/psxcommon.c',
  pcsxr / 'libpcsxcore/cdriso.c',
  pcsxr / 'libpcsxcore/cheat.c',
  pcsxr / 'libpcsxcore/ppf.c',
  pcsxr / 'libpcsxcore/pgxp_cpu.c',
  pcsxr / 'libpcsxcore/pgxp_debug.c',
  pcsxr / 'libpcsxcore/pgxp_gte.c',
  pcsxr / 'libpcsxcore/pgxp_mem.c',
  pcsxr / 'libpcsxcore/pgxp_value.c',
)
if enable_dynarec
  pcsxcore_sources += files(
    pcsxr / 'libpcsxcore/ix86_64/iR3000A-64.c',
    pcsxr / 'libpcsxcore/ix86_64/ix86-64.c',
  )
endif
pcsxcore_lib = static_library('pcsxcore', pcsxcore_sources,
  include_directories: native_inc + [pcsxcore_inc],
  c_args: native_c_args,
)

# 3. P.E.Op.S. Soft GPU plugin (headless, draws to 1 MiB PS1 VRAM)
dfxvideo_inc = include_directories('waterbox', pcsxr / 'plugins/dfxvideo', pcsxr / 'libpcsxcore')
dfxvideo_lib = static_library('dfxvideo',
  files(
    pcsxr / 'plugins/dfxvideo/gpu.c',
    pcsxr / 'plugins/dfxvideo/prim.c',
    pcsxr / 'plugins/dfxvideo/soft.c',
    'waterbox/pcsxr_video.c',
  ),
  include_directories: native_inc + [dfxvideo_inc],
  c_args: native_c_args + [
    '-DReadConfig=GPU_ReadConfig',
    '-DPSEgetLibName=GPU_PSEgetLibName',
    '-DPSEgetLibType=GPU_PSEgetLibType',
    '-DPSEgetLibVersion=GPU_PSEgetLibVersion',
    '-DiDebugMode=GPU_iDebugMode',
  ],
)

# 4. P.E.Op.S. SPU plugin (headless, synchronous iUseTimer=2 via SPUasync)
dfsound_inc = include_directories('waterbox', pcsxr / 'plugins/dfsound', pcsxr / 'libpcsxcore')
dfsound_lib = static_library('dfsound',
  files(
    pcsxr / 'plugins/dfsound/dma.c',
    pcsxr / 'plugins/dfsound/externals.c',
    pcsxr / 'plugins/dfsound/registers.c',
    pcsxr / 'plugins/dfsound/spu.c',
    'waterbox/pcsxr_audio.c',
  ),
  include_directories: native_inc + [dfsound_inc],
  c_args: native_c_args + [
    '-DReadConfig=SPU_ReadConfig',
    '-DPSEgetLibName=SPU_PSEgetLibName',
    '-DPSEgetLibType=SPU_PSEgetLibType',
    '-DPSEgetLibVersion=SPU_PSEgetLibVersion',
  ],
)

adapter_sources = files(
  'waterbox/cinterface.c',
  'waterbox/pcsxr_plugins.c',
  'waterbox/pcsxr_pad.c',
)
core_libs = [pcsxcore_lib, dfxvideo_lib, dfsound_lib, miniz_lib]

if meson.is_cross_build()
  mbdir = meson.get_external_property('minibox_dir')
  mbuild = meson.get_external_property('minibox_build')
  sr = meson.get_external_property('guest_sysroot')

  executable('core', adapter_sources,
    name_suffix: 'wbx',
    include_directories: [pcsxcore_inc],
    link_with: core_libs,
    link_args: [
      '-static', '-no-pie',
      '-Wl,--eh-frame-hdr', '-Wl,-O2', '-Wl,--no-relax',
      '-T', mbdir / 'source/guest/linkscript.T',
      mbuild / 'source/guest/emulibc.c.o',
      '-L' + sr / 'lib', '-lgcc', '-lc',
    ],
  )
else
  m = meson.get_compiler('c').find_library('m', required: false)
  executable('run-native', adapter_sources + files('waterbox/run-native.c'),
    include_directories: native_inc + [pcsxcore_inc],
    c_args: native_c_args,
    link_with: core_libs,
    dependencies: [m],
  )

  mbhost = mb / 'build/meson-linux/source/host'
  executable('run-wbx', files('waterbox/run-wbx.c'),
    c_args: ['-I' + mb / 'source/host'],
    link_args: [mbhost / 'libminiboxhost.so', '-Wl,-rpath,' + mbhost],
  )
endif
