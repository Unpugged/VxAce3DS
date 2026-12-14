# mruby build configuration for VxAce3DS.
#
# Builds two things:
#   host : mrbc.exe (and mruby.exe for testing scripts on PC), using MSVC. The converter
#          uses mrbc to precompile game scripts to bytecode.
#   3ds  : libmruby.a for the 3DS runtime, using devkitARM.
#
# Run through runtime/build_mruby.cmd, which sets up MSVC and the paths below.

DEVKITPRO_WIN = (ENV['DEVKITPRO_WIN'] || 'C:/Modding/3ds/devkitPro').tr('\\', '/')

# Gems both builds share, roughly "what RGSS3 scripts use from Ruby 1.9's core".
RGSS_GEMS = %w[
  mruby-compar-ext mruby-enum-ext mruby-string-ext mruby-numeric-ext mruby-array-ext
  mruby-hash-ext mruby-range-ext mruby-proc-ext mruby-symbol-ext mruby-object-ext
  mruby-regexp mruby-objectspace mruby-fiber mruby-enumerator mruby-enum-lazy
  mruby-toplevel-ext mruby-kernel-ext mruby-class-ext mruby-catch mruby-error
  mruby-pack mruby-sprintf mruby-time mruby-struct mruby-random
  mruby-math mruby-rational mruby-bigint
  mruby-metaprog mruby-method mruby-compiler mruby-eval mruby-binding mruby-proc-binding
  mruby-encoding mruby-exit
]

MRuby::Build.new('host') do |conf|
  conf.toolchain :visualcpp
  RGSS_GEMS.each { |g| conf.gem core: g }
  conf.gem core: 'mruby-bin-mrbc'
  conf.gem core: 'mruby-bin-mruby'
  conf.gem core: 'mruby-io'      # PC-side testing only
end

MRuby::CrossBuild.new('3ds') do |conf|
  conf.toolchain :gcc

  bin  = "#{DEVKITPRO_WIN}/devkitARM/bin"
  arch = %w[-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mno-unaligned-access]

  conf.cc do |cc|
    cc.command = "#{bin}/arm-none-eabi-gcc.exe"
    # Profile-guided optimization, as in the Makefile (see tools/pgo.md).
    opt = case ENV['PGO'] || 'use'
          when 'gen' then %w[-O3 -fprofile-arcs -fprofile-update=single -fprofile-info-section=vx_gcov_info]
          when 'use' then %w[-O3 -fprofile-use -fprofile-partial-training -Wno-missing-profile -Wno-coverage-mismatch]
          else %w[-O2]
          end
    cc.flags = [%w[-std=gnu99 -g -Wall -mword-relocations -ffunction-sections -fdata-sections], opt, arch]
    cc.include_paths << "#{DEVKITPRO_WIN}/libctru/include"
    # Lookup caches: mruby's defaults (256 methods, 64 constants, 256 instance variables) are far
    # too small for a full RGSS3 game, and every method miss scans whole method tables. These
    # change mrb_state's layout: keep them in step with MRUBY_DEFINES in the Makefile.
    cc.defines += %w[__3DS__ MRB_UTF8_STRING MRB_SYMBOL_MAX=0
                     MRB_METHOD_CACHE_SIZE=4096 MRB_CONST_CACHE_SIZE=1024 MRB_IV_CACHE_SIZE=4096
                     MRB_STR_LENGTH_MAX=0 MRB_ARY_LENGTH_MAX=0]   # no limit, as in CRuby: save files pass 1 MB
  end

  conf.cxx do |cxx|
    cxx.command = "#{bin}/arm-none-eabi-g++.exe"
    cxx.flags = conf.cc.flags.dup
    cxx.include_paths = conf.cc.include_paths.dup
    cxx.defines = conf.cc.defines.dup
  end

  conf.archiver do |ar|
    ar.command = "#{bin}/arm-none-eabi-ar.exe"
  end

  conf.linker do |linker|
    linker.command = "#{bin}/arm-none-eabi-gcc.exe"
    linker.flags = arch
    linker.libraries = %w[m]
  end

  conf.bins = []
  conf.build_mrbtest_lib_only
  conf.disable_cxx_exception

  RGSS_GEMS.each { |g| conf.gem core: g }
  # Not yet: mruby-io / mruby-dir (File, Dir) are replaced by RomFS/SD-aware versions in the
  # runtime; mruby-task has no 3DS port yet (see "Possible Issues and Upgrades.txt", R1).
end
