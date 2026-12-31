project('chimera-core-boxedwine', ['c', 'cpp'],
  default_options: ['cpp_std=c++20', 'c_std=gnu11', 'warning_level=0', 'optimization=2'])

fs = import('fs')
mb_dir = get_option('minibox_dir')
mesa_dir = get_option('mesa_guest_dir')
is_guest = get_option('guest_build')

bw = 'extern/boxedwine'

inc_dirs = include_directories(
  'waterbox',
  'waterbox/sdl-shim',
  bw / 'include',
  bw / 'source/emulation/softmmu',
  bw / 'source/emulation/cpu/common',
  bw / 'source/emulation/cpu/normal',
  bw / 'source/io',
  bw / 'source/kernel',
  bw / 'source/sdl',
  bw / 'source/util',
  bw / 'source/x11',
  bw / 'lib/zlib',
  bw / 'lib/zlib/contrib/minizip',
  bw / 'lib/libudfread/src',
  bw / 'lib/simde',
  bw / 'lib/softfloat/source/include',
  bw / 'lib/softfloat/source/8086-SSE',
  bw / 'lib/asmjit',
)

common_defs = [
  '-DCHIMERA_CORE=1',
  '-DBOXEDWINE_DISABLE_UI=1',
  '-DBOXEDWINE_ZLIB=1',
  '-DBOXEDWINE_64=1',
  '-DBOXEDWINE_JIT=1',
  '-DBOXEDWINE_JIT_X64=1',
  '-DASMJIT_STATIC=1',
  '-DASMJIT_NO_AARCH64=1',
  '-DASMJIT_NO_JIT=1',
  '-DASMJIT_NO_SHM_OPEN=1',
  '-DSOFTFLOAT_FAST_INT64',
  '-DSOFTFLOAT_FAST_DIV32TO16',
  '-DSOFTFLOAT_FAST_DIV64TO32',
  '-DSIMDE_NO_NATIVE',
  '-DSTBI_NO_THREAD_LOCALS',
  '-DHAVE_UNISTD_H=1',
  '-DHAVE_FCNTL_H=1',
  '-D_FILE_OFFSET_BITS=64',
]

cpp_flags = common_defs + ['-w']
c_flags = common_defs + ['-w']

zlib_srcs = files(
  bw / 'lib/zlib/adler32.c',
  bw / 'lib/zlib/compress.c',
  bw / 'lib/zlib/crc32.c',
  bw / 'lib/zlib/deflate.c',
  bw / 'lib/zlib/infback.c',
  bw / 'lib/zlib/inffast.c',
  bw / 'lib/zlib/inflate.c',
  bw / 'lib/zlib/inftrees.c',
  bw / 'lib/zlib/trees.c',
  bw / 'lib/zlib/uncompr.c',
  bw / 'lib/zlib/zutil.c',
  bw / 'lib/zlib/contrib/minizip/ioapi.c',
  bw / 'lib/zlib/contrib/minizip/mztools.c',
  bw / 'lib/zlib/contrib/minizip/unzip.c',
  bw / 'lib/zlib/contrib/minizip/zip.c',
  bw / 'lib/libudfread/src/udfread.c',
  bw / 'lib/libudfread/src/ecma167.c',
  bw / 'lib/libudfread/src/default_blockinput.c',
)

soft_list = run_command('python3', '-c',
  'import glob,sys; print(chr(10).join(sorted(glob.glob(sys.argv[1]+"/*.c")+glob.glob(sys.argv[1]+"/8086-SSE/*.c"))))',
  meson.project_source_root() / bw / 'lib/softfloat/source',
  check: true).stdout().strip().split('\n')

bw_cpp_list = run_command('python3', '-c', '''
import glob, os, sys
root = sys.argv[1]
dirs = [
  "source/emulation/cpu/common",
  "source/emulation/cpu/normal",
  "source/emulation/cpu/jit",
  "source/emulation/softmmu",
  "source/io",
  "source/kernel",
  "source/kernel/devs",
  "source/kernel/loader",
  "source/kernel/proc",
  "source/kernel/sys",
  "source/util",
  "source/x11",
  "lib/asmjit/asmjit/core",
  "lib/asmjit/asmjit/support",
  "lib/asmjit/asmjit/x86",
]
exclude = {
  "devfb.cpp",
  "knativesocket.cpp",
  "kbrowsersocket.cpp",
  "networkutils.cpp",
  "normalPlatformMultiThreaded.cpp",
  "pixelMatch.cpp",
  "player.cpp",
  "recorder.cpp",
  "jitallocator.cpp",
  "jitruntime.cpp",
  "virtmem.cpp",
}
out = [
  os.path.join(root, "source/sdl/startupArgs.cpp"),
  os.path.join(root, "source/emulation/cpu/decoder.cpp"),
  os.path.join(root, "source/emulation/cpu/x32/jitX86CodeGen.cpp"),
]
for d in dirs:
  for f in sorted(glob.glob(os.path.join(root, d, "*.cpp"))):
    if os.path.basename(f) not in exclude:
      out.append(f)
print(chr(10).join(out))
''', meson.project_source_root() / bw, check: true).stdout().strip().split('\n')

extra_link_args = []
extra_objs = []
mesa_inc = []
extra_core_srcs = []
has_gl_common = false
has_gl_bridge = false

if is_guest and mesa_dir != ''
  cpp_flags += ['-DBOXEDWINE_OPENGL_OSMESA=1', '-DCHIMERA_STATIC_OSMESA=1', '-DGLH=<SDL3/SDL_opengl.h>', '-I' + (mesa_dir / 'include')]
  has_gl_common = true
  bw_cpp_list += [
    meson.project_source_root() / bw / 'source/opengl/osmesa/osmesa.cpp',
  ]
endif

if is_guest and mb_dir != ''
  glad_hdr = mb_dir / '../../extern/glad/include/glad/gl.h'
  glad_src = mb_dir / '../../extern/glad/src/gl.c'
  if fs.exists(glad_hdr) and fs.exists(glad_src)
    has_gl_bridge = true
    if not has_gl_common
      cpp_flags += ['-DGLH=<SDL3/SDL_opengl.h>']
      has_gl_common = true
    endif
    c_flags += ['-I' + (mb_dir / '../../extern/glad/include')]
    cpp_flags += [
      '-DBOXEDWINE_OPENGL_CHIMERA=1',
      '-I' + (mb_dir / 'source/gl'),
      '-I' + (mb_dir / '../../extern/glad/include'),
    ]
    gl_bridge_gen = custom_target('gl-bridge-gen',
      output: ['gl-bridge-ops.h', 'gl-bridge-guest.cpp'],
      command: [
        'python3',
        mb_dir / 'source/gl/gen-gl-bridge.py',
        glad_hdr,
        mb_dir / 'source/gl/gl-entry-points.txt',
        '@OUTDIR@',
      ],
    )
    glad_c_copy = custom_target('glad-gl-c',
      output: ['glad-gl.c'],
      command: ['cp', glad_src, '@OUTPUT@'],
    )
    extra_core_srcs += [files('waterbox/chimera-gl-bridge.cpp'), gl_bridge_gen, glad_c_copy]
  endif
endif

if has_gl_common
  bw_cpp_list += [
    meson.project_source_root() / bw / 'source/opengl/glcommon.cpp',
    meson.project_source_root() / bw / 'source/opengl/gles.cpp',
    meson.project_source_root() / bw / 'source/opengl/glext.cpp',
    meson.project_source_root() / bw / 'source/opengl/glfunctions_ext1.cpp',
    meson.project_source_root() / bw / 'source/opengl/glfunctions_ext2.cpp',
    meson.project_source_root() / bw / 'source/opengl/glfunctions_ext3.cpp',
    meson.project_source_root() / bw / 'source/opengl/glMarshal.cpp',
    meson.project_source_root() / bw / 'source/opengl/glMarshalSize.cpp',
    meson.project_source_root() / bw / 'source/opengl/glMarshalVertex.cpp',
  ]
endif

core_lib = static_library('boxedwine-core',
  zlib_srcs,
  files(soft_list),
  files(bw_cpp_list),
  files('waterbox/chimera-platform.cpp', 'waterbox/cinterface.cpp'),
  extra_core_srcs,
  include_directories: inc_dirs,
  c_args: c_flags,
  cpp_args: cpp_flags,
)

if is_guest
  mbc = mb_dir / 'build/meson-cpp'
  sr = mbc / 'guest-sysroot'
  guest_cpp_flags = cpp_flags + ['-I' + (mb_dir / 'source/guest/include'), '-I' + (mb_dir / 'extern/emulibc')]

  exports = [
    'Init', 'GetLoadError', 'SetButton', 'SetAxis', 'SetRenderingEnabled', 'SetGpuBridge',
    'FrameAdvance', 'IsRunning', 'InputWasRead', 'GetFrameCount',
    'GetExecutedTicks', 'GetMachineTimeNs',
    'GetVideoBgra', 'GetVideoWidth', 'GetVideoHeight', 'GetVsyncNumerator', 'GetVsyncDenominator',
    'GetAudio', 'GetAudioSampleCount',
    'GetSaveDataFileCount', 'GetSaveDataFileName', 'GetSaveDataFileSize', 'GetSaveDataFileBuffer',
    'GetMemoryDomainCount', 'GetMemoryDomainName', 'GetMemoryDomainPtr',
    'GetMemoryDomainSize', 'GetMemoryDomainWritable',
    'WindowRequest', 'WindowRequestBuffer',
    'pthread_once', 'pthread_cond_wait', 'pthread_cond_broadcast', 'pthread_key_create',
  ]
  link_args = [
    '-static', '-no-pie',
    '-Wl,--eh-frame-hdr,-O2,--no-relax,-z,stack-size=8388608',
    '-T', mb_dir / 'source/guest/linkscript.T',
    mbc / 'source/guest/cxxglue.c.o',
    mbc / 'source/guest/emulibc.c.o',
  ]
  foreach e : exports
    link_args += ['-Wl,-u,' + e]
  endforeach
  if mesa_dir != ''
    mesa_target = run_command('sh', '-c', 'find "$1/build-guest2/src/gallium/targets/osmesa" -name target.c.o | head -1', '--', mesa_dir, check: true).stdout().strip()
    mesa_libs = run_command('sh', '-c', 'find "$1/build-guest2" -name "*.a" | sort', '--', mesa_dir, check: true).stdout().strip().split('\n')
    # Mesa declares pthread_mutexattr_* weak; force them linked so recursive
    # mutex creation does not call address zero.
    link_args += [mesa_target, '-Wl,--start-group'] + mesa_libs + ['-Wl,--end-group',
      '-Wl,-u,pthread_mutexattr_init', '-Wl,-u,pthread_mutexattr_settype',
      '-Wl,-u,pthread_mutexattr_destroy']
  endif
  link_args += ['-L' + sr / 'lib', '-lstdc++', '-lgcc', '-lgcc_eh', '-lc', '-lm']

  executable('core.wbx',
    files('waterbox/guest-syscalls.cpp'),
    include_directories: inc_dirs,
    cpp_args: guest_cpp_flags,
    link_with: [core_lib],
    link_args: link_args,
  )
else
  executable('run-native',
    files('waterbox/run-native.cpp'),
    link_with: [core_lib],
    cpp_args: cpp_flags,
    link_args: ['-lpthread', '-lm', '-ldl'],
  )
  if mb_dir != ''
    mblib = mb_dir / 'build/meson-linux/source/host'
    executable('run-wbx',
      files('waterbox/run-wbx.c'),
      c_args: ['-O2', '-Wall', '-I' + (mb_dir / 'source/host')],
      link_args: [mblib / 'libminiboxhost.so', '-ldl'],
      build_rpath: mblib,
    )
  endif
endif
