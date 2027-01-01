#---------------------------------------------------------------------------------
# VxAce3DS runtime. Based on the devkitPro 3DS application template.
#
#   make            -> vxace3ds.3dsx (+ .elf for makerom)
#   make clean
#
# Links mruby automatically once runtime\build_mruby.cmd has produced libmruby.a;
# without it, builds a test shell that only exercises graphics and input.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

TARGET		:=	vxace3ds
BUILD		:=	build
# What both engines share: the PugRpgRuntime repo, next to this one in RpgPug. Its source/*.c and data/* are built like our own.
PUG_DIR		?=	../../PugRpgRuntime
ifeq ($(BUILD),$(notdir $(CURDIR)))
else ifeq ($(wildcard $(PUG_DIR)/source/heap.c),)
$(error "PugRpgRuntime is missing at $(PUG_DIR). In RpgPug: git submodule update --init --recursive (or set PUG_DIR)")
endif
SOURCES		:=	source source/rgss
DATA		:=	data
INCLUDES	:=	source third_party/stb third_party/minimp3
GRAPHICS	:=	gfx
GFXBUILD	:=	$(BUILD)
ROMFS		:=	romfs

APP_TITLE		:=	VxAce3DS
APP_DESCRIPTION	:=	RPG Maker VX Ace runtime
APP_AUTHOR		:=	VxAce3DS

#---------------------------------------------------------------------------------
# mruby (optional until built)
#---------------------------------------------------------------------------------
MRUBY_DIR	?=	$(TOPDIR)/third_party/mruby
MRUBY_BUILD	?=	$(MRUBY_DIR)/build/3ds
HAVE_MRUBY	:=	$(if $(wildcard $(MRUBY_BUILD)/lib/libmruby.a),1,)
# Host compiler for the runtime's own Ruby code (source/ruby/*.rb -> bytecode in a C array).
MRBC		?=	$(MRUBY_DIR)/build/host/bin/mrbc.exe

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mno-unaligned-access

# Profile-guided optimization (tools/pgo.md). PGO=use (the default) compiles with the branch counts in pgo/,
# PGO=gen records new ones, PGO=off does neither. mruby_config/3ds.rb does the same for mruby. After
# changing it, delete the objects of both.
PGO		?=	use
ifeq ($(PGO),gen)
OPT		:=	-O3 -fprofile-arcs -fprofile-update=single -fprofile-info-section=vx_gcov_info -DVX_PGO_GEN
else ifeq ($(PGO),use)
OPT		:=	-O3 -fprofile-use -fprofile-partial-training -Wno-missing-profile -Wno-coverage-mismatch
else
OPT		:=	-O2
endif

CFLAGS	:=	-g -Wall $(OPT) -mword-relocations \
			-ffunction-sections \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__
CFLAGS	+=	-DRUNTIME_GIT=\"$(if $(RUNTIME_GIT),$(RUNTIME_GIT),unknown)\"

ifneq ($(HAVE_MRUBY),)
# Must match the defines the gems added to the libmruby build (see their mrbgem.rake), or the
# headers describe a different mruby than the library: e.g. bignums go unrecognised.
MRUBY_DEFINES	:=	-DMRB_UTF8_STRING -DMRB_SYMBOL_MAX=0 -DMRB_METHOD_CACHE_SIZE=4096 -DMRB_CONST_CACHE_SIZE=1024 -DMRB_STR_LENGTH_MAX=0 -DMRB_ARY_LENGTH_MAX=0 -DMRB_VXACE_JIT -DMRB_USE_BIGINT -DMRB_USE_RATIONAL -DHAVE_MRUBY_ENCODING_GEM -DHAVE_MRUBY_REGEXP_GEM
CFLAGS	+=	-DHAVE_MRUBY $(MRUBY_DEFINES) -I$(MRUBY_DIR)/include -I$(MRUBY_BUILD)/include
endif

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++11

# HEAPCHECK=1: a test build that watches the system's list of free memory (PugRpgRuntime's heapcheck.h). Delete build/ after changing it.
ifneq ($(HEAPCHECK),)
CFLAGS	+=	-DHEAPCHECK=$(HEAPCHECK)
HEAPCHECK_WRAP	:=	,--wrap=svcControlMemory
endif

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) -Wl,--wrap=malloc,--wrap=free,--wrap=realloc,--wrap=calloc$(HEAPCHECK_WRAP)

LIBS	:= -lcitro2d -lcitro3d -lctru -lm $(if $(filter gen,$(PGO)),-lgcov)
ifneq ($(HAVE_MRUBY),)
LIBS	:= -L$(MRUBY_BUILD)/lib -lmruby $(LIBS)
endif

LIBDIRS	:= $(CTRULIB)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(GRAPHICS),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir)) \
			$(abspath $(PUG_DIR)/source) $(abspath $(PUG_DIR)/data)

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(sort $(notdir $(wildcard source/*.c $(PUG_DIR)/source/*.c))) $(notdir $(wildcard source/rgss/*.c))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
PICAFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.v.pica)))
SHLISTFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.shlist)))
GFXFILES	:=	$(foreach dir,$(GRAPHICS),$(notdir $(wildcard $(dir)/*.t3s)))
BINFILES	:=	$(sort $(notdir $(wildcard $(DATA)/*.* $(PUG_DIR)/data/*.*)))

ifeq ($(strip $(CPPFILES)),)
	export LD	:=	$(CC)
else
	export LD	:=	$(CXX)
endif

ifeq ($(GFXBUILD),$(BUILD))
export T3XFILES :=  $(GFXFILES:.t3s=.t3x)
else
export ROMFS_T3XFILES	:=	$(patsubst %.t3s, $(GFXBUILD)/%.t3x, $(GFXFILES))
export T3XHFILES		:=	$(patsubst %.t3s, $(BUILD)/%.h, $(GFXFILES))
endif

export OFILES_SOURCES 	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)

ifneq ($(HAVE_MRUBY),)
RUBY_FILES	:=	$(sort $(wildcard source/ruby/*.rb))
PRELUDE_C	:=	$(BUILD)/prelude_rb.c
OFILES_SOURCES	+=	prelude_rb.o
endif

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES)) \
			$(PICAFILES:.v.pica=.shbin.o) $(SHLISTFILES:.shlist=.shbin.o) \
			$(addsuffix .o,$(T3XFILES))

export OFILES := $(OFILES_BIN) $(OFILES_SOURCES)

export HFILES	:=	$(PICAFILES:.v.pica=_shbin.h) $(SHLISTFILES:.shlist=_shbin.h) \
			$(addsuffix .h,$(subst .,_,$(BINFILES))) \
			$(GFXFILES:.t3s=.h)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) -I$(abspath $(PUG_DIR)/source) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export _3DSXDEPS	:=	$(if $(NO_SMDH),,$(OUTPUT).smdh)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.png)
	ifneq (,$(findstring $(TARGET).png,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).png
	else
		ifneq (,$(findstring icon.png,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.png
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_SMDH)),)
	export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
endif

ifneq ($(ROMFS),)
	export _3DSXFLAGS += --romfs=$(CURDIR)/$(ROMFS)
endif

.PHONY: all clean

all: $(BUILD) $(GFXBUILD) $(DEPSDIR) $(ROMFS_T3XFILES) $(T3XHFILES) $(PRELUDE_C)
	@echo "mruby: $(if $(HAVE_MRUBY),linked from $(MRUBY_BUILD),not built yet (test shell only))"
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

ifneq ($(HAVE_MRUBY),)
# Rewritten only when the set of files changes, so deleting one also rebuilds the prelude.
PRELUDE_LIST	:=	$(BUILD)/prelude_files.txt
$(shell mkdir -p $(BUILD); echo '$(RUBY_FILES)' | cmp -s - $(PRELUDE_LIST) || echo '$(RUBY_FILES)' > $(PRELUDE_LIST))
$(PRELUDE_C): $(RUBY_FILES) $(PRELUDE_LIST) | $(BUILD)
	@echo $(notdir $(RUBY_FILES))
	@$(MRBC) -Brgss_prelude -o $@ $(RUBY_FILES)
endif

$(BUILD):
	@mkdir -p $@

ifneq ($(GFXBUILD),$(BUILD))
$(GFXBUILD):
	@mkdir -p $@
endif

ifneq ($(DEPSDIR),$(BUILD))
$(DEPSDIR):
	@mkdir -p $@
endif

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(OUTPUT).smdh $(TARGET).elf $(GFXBUILD)

$(GFXBUILD)/%.t3x	$(BUILD)/%.h	:	%.t3s
	@echo $(notdir $<)
	@tex3ds -i $< -H $(BUILD)/$*.h -d $(DEPSDIR)/$*.d -o $(GFXBUILD)/$*.t3x

#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------

$(OUTPUT).3dsx	:	$(OUTPUT).elf $(_3DSXDEPS)

$(OFILES_SOURCES) : $(HFILES)

$(OUTPUT).elf	:	$(OFILES)

# Relink when libmruby.a is rebuilt (e.g. after an mruby config change).
$(OUTPUT).elf	:	$(if $(HAVE_MRUBY),$(MRUBY_BUILD)/lib/libmruby.a)

%.bin.o	%_bin.h :	%.bin
	@echo $(notdir $<)
	@$(bin2o)

.PRECIOUS	:	%.t3x %.shbin
%.t3x.o	%_t3x.h :	%.t3x
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

%.shbin.o %_shbin.h : %.shbin
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

-include $(DEPSDIR)/*.d

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
