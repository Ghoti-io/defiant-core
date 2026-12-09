SUITE := ghoti.io
PROJECT := defiant-core

BUILD ?= release
# The version of this library. MINOR_VERSION carries the minor and the patch as
# one dotted string; the two are split out below for the places that need three
# separate integers.
MAJOR_VERSION := 0
MINOR_VERSION := 0.0
VERSION_MINOR_ONLY := $(word 1,$(subst ., ,$(MINOR_VERSION)))
VERSION_PATCH_ONLY := $(or $(word 2,$(subst ., ,$(MINOR_VERSION))),0)
# Substituted into the .pc file; an empty Version: field makes every
# pkg-config version constraint fail.
VERSION := $(MAJOR_VERSION).$(MINOR_VERSION)

# Names this build everywhere: the .pc file, the install directory, the soname
# and the symbol token. It defaults to the major version, so an ordinary build
# of 1.x is "-1" and two majors cannot be loaded into one process by mistake.
# Override it for a build that wants its own identity:  make BRANCH=-dev
BRANCH ?= -$(MAJOR_VERSION)

# What the library reports as its version. The branch is appended only when it
# is not the default, so an ordinary build says "1.2.3" and an overridden one
# says "1.2.3-dev". Computed before BUILD=debug rewrites BRANCH below.
ifeq ($(BRANCH),-$(MAJOR_VERSION))
VERSION_STRING := $(VERSION)
else
VERSION_STRING := $(VERSION)$(BRANCH)
endif

# If BUILD is debug, append -debug.
#
# "override" because BRANCH may have come from the command line, and a
# command-line variable otherwise wins over a plain assignment here: without it
# `make BRANCH=-dev BUILD=debug` produced a debug build carrying the release
# token, whose symbols collide with the release build's.
ifeq ($(BUILD),debug)
    override BRANCH := $(BRANCH)-debug
    override VERSION_STRING := $(VERSION_STRING)-debug
endif

# The optimisation level, decided here rather than written into CFLAGS.
#
# Two reasons this block is *here*, above the platform rewrite below, rather
# than next to CFLAGS where it is used. `BUILD := linux/$(BUILD)` further down
# is a plain assignment, so a command-line `BUILD=debug` overrides it and BUILD
# stays "debug", while an environment `BUILD=debug` does not and it becomes
# "linux/debug". Testing BUILD up here, before anything rewrites it, is true in
# both cases.
#
# Until 2026-09-23 this library compiled its release build at -O0 and its debug
# build at -O0 as well, because the debug block above renamed the artifact and
# changed nothing about how anything was compiled. So `make BUILD=debug`
# produced a differently-named copy of the release build, and the release build
# was never optimised. Neither was decided; the -O0 is older than the
# repository and was copied in from a project where the production build
# doubled as the debugging build.
ifeq ($(BUILD),debug)
OPT_CFLAGS := -O0
else
OPT_CFLAGS := -O2
endif

BASE_NAME := lib$(SUITE)-$(PROJECT)$(BRANCH).so
# The symbol namespace token, from BRANCH, so that the token inside every
# exported symbol is the same one that names the .pc file, the install directory
# and the shared library.
LIBVER_SYMBOL := $(shell echo "ghotiio_$(PROJECT)$(BRANCH)" | sed 's/[.-]/_/g')

BASE_NAME_PREFIX := lib$(SUITE)-$(PROJECT)$(BRANCH)
SO_NAME := $(BASE_NAME).$(MAJOR_VERSION)
STATIC_TARGET := $(BASE_NAME_PREFIX).a
ENV_VARS :=

# PC_INSTALL_PATH names where this project's own .pc file is installed.
# PKG_CONFIG_PATH is the environment's and is never assigned here: make exports
# an inherited variable with whatever value the makefile last gave it, so
# overwriting it handed every sub-make a different PKG_CONFIG_PATH from the
# parent's. The sub-make then derived different flags, found the flag stamp
# changed, and rebuilt everything - which check-rebuild reports as a settled
# tree that will not settle. It showed first under MSYS2, whose login shell
# exports PKG_CONFIG_PATH, and happens on Linux whenever the exported value is
# not exactly the install location. cutil made the same change.
PKG_CONFIG_PATH_ENV := $(PKG_CONFIG_PATH)

# `override` on each of those: BUILD may arrive on the command line, and a
# command-line variable beats a plain makefile assignment, so without it
# `make BUILD=debug` skips the rewrite and builds into ./build/debug --
# outside the platform tree, and a different tree from the one plain `make`
# uses. The platform segment exists to keep linux/mac/win builds apart.

# Detect OS
UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S), Linux)
	OS_NAME := Linux
	LIB_EXTENSION := so
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG := -Wl,-soname,$(SO_NAME)
	TARGET := $(SO_NAME).$(MINOR_VERSION)
	EXE_EXTENSION :=
	# Additional Linux-specific variables
	PC_INSTALL_PATH := /usr/local/share/pkgconfig
	INCLUDE_INSTALL_PATH := /usr/local/include
	LIB_INSTALL_PATH := /usr/local/lib
	PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
	override BUILD := linux/$(BUILD)

else ifeq ($(UNAME_S), Darwin)
	OS_NAME := Mac
	LIB_EXTENSION := dylib
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG := -Wl,-install_name,$(BASE_NAME_PREFIX).dylib
	TARGET := $(BASE_NAME_PREFIX).dylib
	EXE_EXTENSION :=
	# Additional macOS-specific variables
	PC_INSTALL_PATH := /usr/local/share/pkgconfig
	INCLUDE_INSTALL_PATH := /usr/local/include
	LIB_INSTALL_PATH := /usr/local/lib
	PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
	override BUILD := mac/$(BUILD)

else ifeq ($(findstring MINGW32_NT,$(UNAME_S)),MINGW32_NT)  # 32-bit Windows
	OS_NAME := Windows
	LIB_EXTENSION := dll
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG = -Wl,--out-implib,$(APP_DIR)/$(BASE_NAME_PREFIX).dll.a
	TARGET := $(BASE_NAME_PREFIX).dll
	EXE_EXTENSION := .exe
	# Additional Windows-specific variables
	# This is the path to the pkg-config files on MSYS2
	PC_INSTALL_PATH := /mingw32/lib/pkgconfig
	INCLUDE_INSTALL_PATH := /mingw32/include
	LIB_INSTALL_PATH := /mingw32/lib
	BIN_INSTALL_PATH := /mingw32/bin
	# Windows paths for .pc so gcc invoked by mingw can resolve -I/-L (cygpath for MSYS2)
	PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
	PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
	override BUILD := win32/$(BUILD)

# TODO(windows): the Windows branches in this file were adapted from image's
# and have never been run, nor has GDEFCORE_API's dllexport/dllimport switching.
else ifeq ($(findstring MINGW64_NT,$(UNAME_S)),MINGW64_NT)  # 64-bit Windows
	OS_NAME := Windows
	LIB_EXTENSION := dll
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG = -Wl,--out-implib,$(APP_DIR)/$(BASE_NAME_PREFIX).dll.a
	TARGET := $(BASE_NAME_PREFIX).dll
	EXE_EXTENSION := .exe
	# Additional Windows-specific variables
	# This is the path to the pkg-config files on MSYS2
	PC_INSTALL_PATH := /mingw64/lib/pkgconfig
	INCLUDE_INSTALL_PATH := /mingw64/include
	LIB_INSTALL_PATH := /mingw64/lib
	BIN_INSTALL_PATH := /mingw64/bin
	# Windows paths for .pc so gcc invoked by mingw can resolve -I/-L (cygpath for MSYS2)
	PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
	PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
	override BUILD := win64/$(BUILD)

else
    $(error Unsupported OS: $(UNAME_S))

endif

# ---------------------------------------------------------------------------
# Installation prefix
#
# Defaults to the system location chosen above. Override it to install
# somewhere else - the suite's bootstrap installs every library into a local
# prefix so that each build resolves its dependencies through pkg-config,
# exactly as a consumer would, rather than through a second code path that
# only in-tree builds exercise.
#
#     make install PREFIX=/path/to/prefix
# ---------------------------------------------------------------------------
ifdef PREFIX
INCLUDE_INSTALL_PATH := $(PREFIX)/include
LIB_INSTALL_PATH := $(PREFIX)/lib
BIN_INSTALL_PATH := $(PREFIX)/bin
PC_INSTALL_PATH := $(PREFIX)/share/pkgconfig
ifeq ($(OS_NAME), Windows)
PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
else
PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
endif
# A non-system prefix has no /etc/ld.so.conf.d, and writing to it would need
# root anyway. Everything built here carries an rpath to the prefix instead.
LDCONF_INSTALL_PATH :=
endif

# Dependencies are looked up along the inherited PKG_CONFIG_PATH as well as the
# install location chosen above, so that exporting PKG_CONFIG_PATH works as the
# errors below say it does. The inherited value comes first: it is an explicit
# request for this build, where the install location may be only a default.
PKG_CONFIG_LOOKUP_PATH := $(if $(PKG_CONFIG_PATH_ENV),$(PKG_CONFIG_PATH_ENV):)$(PC_INSTALL_PATH)


CXX := g++
CXXFLAGS := -pedantic-errors -Wall -Wextra -Werror -Wno-error=unused-function -Wfatal-errors -std=c++20 -O1 -g $(EXTRA_CXXFLAGS)
CC := cc
# -Wfloat-conversion is not in -Wall or -Wextra and catches what the
# sanitizer cannot: an *implicit* float-to-integer conversion, typically a
# double handed to an integer parameter, where no cast appears in the source
# at all and a grep for "(int32_t)" finds nothing. Ghoti.io Tang had exactly
# that - a float literal passed into a pool keyed by an unsigned integer, so
# 1.5 and 1.0 shared a key. The two instruments do not overlap: an explicit
# cast silences this warning and is caught at runtime by float-cast-overflow
# instead, and an implicit conversion of an in-range value is a wrong answer
# that no sanitizer reports. This library is clean under it today, so the
# flag costs nothing and fails the build the moment that stops being true.
# -Wstrict-aliasing=1 is a stronger level than the one -Wall turns on, and
# -fstrict-aliasing is what arms it. Both halves were measured here.
#
# No sanitizer reports a strict-aliasing violation. On a minimal pair gcc
# actually miscompiles - two stores through different pointer types, then a
# reload - ASan and UBSan built with this library's own flags ran the
# miscompiled answer at -O2 and -O3 and printed nothing, exit 0. So this
# compile-time check is the only instrument the suite has for the class, and
# the runtime gates are not a second opinion on it.
#
# -Wall's level 3 reported nothing here. Level 1 reported eleven type-punned
# stores in obj_load.c: `(void **)&obj->faces` and its siblings wrote a
# `void *` through an lvalue whose declared type was a struct pointer. The
# fix was to return the buffer and let the assignment convert it. Level 1 is
# the noisiest level and the library is clean under it, so it costs nothing
# and fails the build the moment that stops being true.
#
# -fstrict-aliasing is named explicitly because the warning is silent without
# it and gcc only enables it from -O2. Without this the check would be live in
# the release tree and *silently inert* in every other tree that CFLAGS
# reaches: the coverage tree, which appends its own -O0, `BUILD=debug`, and a
# sanitizer tree if it is ever pinned to -O1. Measured: the warning fires at
# `-O0 -fstrict-aliasing`, and not at `-O0` or at `-O1`, so an optimised tree
# is not automatically a checked one. Planting a violation was seen to fail
# all four trees CFLAGS reaches - release, asan, coverage and debug - and the
# last two are the -O0 ones, which is the evidence for that half.
#
# Building the debug tree needs one flag, because BRANCH becomes `-debug` and
# CUTIL_PC is derived from it, so pkg-config is asked for a
# ghoti.io-cutil-debug that only a whole-suite debug bootstrap installs.
# Override the name and a debug build runs against the ordinary release
# prefix:
#
#   make BUILD=debug CUTIL_PC=ghoti.io-cutil-$(MAJOR_VERSION) test
#
# 262 tests pass there at -O0.
#
# Naming the flag does turn the aliasing *assumption* on where gcc had it off,
# which is a real change and not only a warning: `gcc -Q --help=optimizers`
# reports -fstrict-aliasing disabled at -O0 and -O1 and enabled from -O2. On
# this library it buys the optimiser nothing - all 9 objects are
# instruction-identical with the flag and with -fno-strict-aliasing, at both
# -O0 and -O1. That zero is a real zero rather than a measurement that could
# not see: the same comparison at -O2 does report a difference in obj_load.o.
#
# Compare the *disassembly*, not the object file. Debug info records the
# command line, so the flag changes every object whether or not it changes
# any code. On these 9 objects at -O1, the three comparisons disagree:
#
#   whole-object md5 differ   9 of 9    <- the confound; means nothing
#   strip-debug md5 differ    0 of 9
#   objdump -d text differ    0 of 9    <- what the numbers above are
#
# So here this changes what is checked and not what is built. That is
# measured rather than given, and a library adding this flag runs the
# comparison on its own code instead of inheriting the result: the same
# measurement elsewhere in the suite found objects that do change at -O1.
#
# `-Wall` is not neutral here: it sets -Wstrict-aliasing to 3 on its own, and
# level 3 is silent on the plain type-punned dereference that level 1
# rejects. So a library at -O2 with `-Wall -Werror` and no level named has
# the aliasing *optimisation* armed and no warning behind it - which reads,
# from the flag list, exactly like a library that is covered.
#
# The level cannot be read off the flag list by eye. `gcc -Q --help=warnings`
# with the real flags is the direct read, and on gcc 14.2 the precedence is
# not "the last level named wins". Each row below was confirmed twice, by -Q
# and by compiling a planted `*(int *)f = 7` at -O2 and counting the
# diagnostic, with `=1` alone warning and `=0` alone silent as the controls:
#
#                                           -Q   warns on the plant
#   -Wall                                    3   no
#   -Wall -Wstrict-aliasing                  3   -     bare, no level
#   -Wall -Wstrict-aliasing=1                1   yes
#   -Wstrict-aliasing=1 -Wall                1   yes   order does not matter
#   -Wall -Wstrict-aliasing=1 ...=3          3   no    between two explicit
#                                                      levels, it does
#   -Wstrict-aliasing=1 -Wno-strict-aliasing 0   -
#
# An explicit level beats -Wall's implicit 3 from either side, so this line's
# ordering is not load-bearing. What does beat it is another explicit level
# later on the command line, and $(EXTRA_CFLAGS) is last: `make
# EXTRA_CFLAGS=-Wstrict-aliasing=3` disarms this with every flag still
# present. Measured here, all four trees - release, debug, ASan, and
# LIB_CFLAGS - report level 1.
#
# The fuzz tree does not read CFLAGS - it builds with clang on a command line
# of its own, at -O1 and with -w, so it reports nothing and is not a warning
# gate - and clang implements nothing for -Wstrict-aliasing in any case,
# accepting the option silently and reporting nothing where gcc reports one.
# FUZZ_SAN names -fstrict-aliasing separately so its codegen assumption is
# stated rather than inherited from a compiler default; see the comment there
# for why that is a no-op on clang and kept anyway.
CFLAGS := -pedantic-errors -Wall -Wextra -Werror -Wfloat-conversion -fstrict-aliasing -Wstrict-aliasing=1 -Wno-error=unused-function -Wfatal-errors -std=c17 $(OPT_CFLAGS) -g $(EXTRA_CFLAGS)
# Library-specific compile flags (export symbols on Windows, PIC on Linux)
# GDEFCORE_BUILD enables DLL export on Windows (checked by GDEFCORE_API macro)
# GDEFCORE_TEST_BUILD enables export of internal functions for testing (checked by GDEFCORE_INTERNAL_API macro)
# No -DGDEFCORE_TEST_BUILD: the shipped library exports its public API and nothing
# else. Tests reach the internals by linking the static archive, which a static
# link can do even for hidden symbols.
ifeq ($(OS_NAME), Windows)
# Everything built here but the library itself links the static archive, so
# the headers must not say dllimport to it: an archive has no __imp_ thunks.
# The library's own objects also get GDEFCORE_BUILD, which the header tests first.
# See GDEFCORE_API in macros.h.
CFLAGS += -DGDEFCORE_STATIC
CXXFLAGS += -DGDEFCORE_STATIC
# MinGW-w64 against msvcrt.dll (MSYS2's MINGW64, as opposed to UCRT64) has no
# per-thread locale: its _configthreadlocale() refuses and does nothing. The
# LC_NUMERIC pin can only be process-wide there, and src/core/number.c refuses
# to build without the opt-in, so it is given here, where the trade is
# recorded. CXXFLAGS too, so the locale tests know which arm they are testing.
# _UCRT is defined by MinGW's own headers, hence -include rather than asking
# for the compiler's predefines.
GDEFCORE_CRT_IS_UCRT := $(shell $(CC) -dM -E -include stdio.h -x c /dev/null 2>/dev/null | grep -c '^\#define _UCRT\b')
ifeq ($(GDEFCORE_CRT_IS_UCRT),0)
CFLAGS += -DGDEFCORE_ALLOW_PROCESS_WIDE_LOCALE
CXXFLAGS += -DGDEFCORE_ALLOW_PROCESS_WIDE_LOCALE
endif
endif
LIB_CFLAGS := $(CFLAGS) -fvisibility=hidden -DGDEFCORE_BUILD $(EXTRA_CFLAGS)
LDFLAGS := -L /usr/lib -lstdc++ -lm -pthread $(EXTRA_LDFLAGS)
ifdef PREFIX
# So that a library, a test or an example finds its Ghoti.io dependencies in the
# prefix at run time without LD_LIBRARY_PATH.
LDFLAGS += -Wl,-rpath,$(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Windows)
# Windows has no rpath: a program finds its DLLs through PATH. Putting the
# prefix's bin/ on it for everything make runs is the equivalent, so that a
# test or an example finds its dependencies without the caller arranging it.
# Without this they die before main() with 0xC0000135 and make reports 127.
export PATH := $(BIN_INSTALL_PATH):$(PATH)
endif
endif

BUILD_DIR := ./build/$(BUILD)
OBJ_DIR := $(BUILD_DIR)/objects
FLAGS_STAMP := $(OBJ_DIR)/.flags
EXAMPLE_STAMP := $(OBJ_DIR)/.flags-example
GEN_DIR := $(BUILD_DIR)/generated
APP_DIR := $(BUILD_DIR)/apps


# Add OS-specific flags
ifeq ($(UNAME_S), Linux)
	LIB_CFLAGS += -fPIC

else ifeq ($(UNAME_S), Darwin)

else ifeq ($(findstring MINGW32_NT,$(UNAME_S)),MINGW32_NT)  # 32-bit Windows

else ifeq ($(findstring MINGW64_NT,$(UNAME_S)),MINGW64_NT)  # 64-bit Windows

else
	$(error Unsupported OS: $(UNAME_S))

endif

# The standard include directories for the project.
INCLUDE := -I include/ -I $(GEN_DIR)/

# Goals that compile and link nothing.  A missing sibling library must not stop
# them: `make docs` needs doxygen and the tracked sources, not cutil, and it
# was failing at parse time - before doxygen was ever reached - on any machine
# where the suite is not installed.  Every other goal still gets the hard
# error below, which is the point of having no fallback.
# The oracle goals are here too: they compile and link nothing, and a machine
# that can build the reference image is not necessarily one with the suite
# installed. Failing at parse time on a missing cutil - before a container was
# reached - is what put the same list on archive's Makefile.
DEPLESS_GOALS := docs docs-pdf clean fuzz-clean cloc help \
	oracle-build oracle-version
ifeq ($(filter-out $(DEPLESS_GOALS),$(or $(MAKECMDGOALS),all)),)
SKIP_DEP_CHECK := 1
endif

# ghoti.io-cutil, for the allocator vtable, the growable array, and the
# overflow-checked size math. Prefer pkg-config; fall back to a sibling
# checkout. The name must carry $(BRANCH): cutil installs its .pc as
# ghoti.io-cutil-dev.pc, so asking for "ghoti.io-cutil" never matches.
CUTIL_PC ?= ghoti.io-cutil$(BRANCH)
CUTIL_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(CUTIL_PC) 2>/dev/null)
CUTIL_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(CUTIL_PC) 2>/dev/null)
# An empty answer means pkg-config could not find it. There is no second
# resolution path to fall back to, so this is a hard error naming the fix.
ifeq ($(strip $(CUTIL_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-cutil was not found by pkg-config. Run suite/install.sh from a checkout of the suite to build and install it into a local prefix, then pass the same PREFIX here - or point PKG_CONFIG_PATH at the directory holding its .pc file. There is deliberately no sibling-checkout fallback: a second resolution path that only in-tree builds exercise is one that silently rots.)
endif
endif
INCLUDE += $(CUTIL_CFLAGS)

# defiant-storage is the port this library calls. It keeps the writer queue.
# The same rule as cutil: pkg-config, the branch in the name, no sibling fallback.
STOR_PC ?= ghoti.io-defiant-storage$(BRANCH)
STOR_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(STOR_PC) 2>/dev/null)
STOR_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(STOR_PC) 2>/dev/null)
ifeq ($(strip $(STOR_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-defiant-storage was not found by pkg-config. Install defiant-storage into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. There is deliberately no sibling-checkout fallback.)
endif
endif
INCLUDE += $(STOR_CFLAGS)

# security draws the 16 public-id bytes. Same pkg-config rule as cutil.
SEC_PC ?= ghoti.io-security$(BRANCH)
SEC_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(SEC_PC) 2>/dev/null)
SEC_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(SEC_PC) 2>/dev/null)
ifeq ($(strip $(SEC_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-security was not found by pkg-config. Install security into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. There is deliberately no sibling-checkout fallback.)
endif
endif
INCLUDE += $(SEC_CFLAGS)

# TOML bootstrap settings. Same pkg-config rule as cutil.
TEXT_PC ?= ghoti.io-text$(BRANCH)
TEXT_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(TEXT_PC) 2>/dev/null)
TEXT_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(TEXT_PC) 2>/dev/null)
ifeq ($(strip $(TEXT_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-text was not found by pkg-config. Install text into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. There is deliberately no sibling-checkout fallback.)
endif
endif
INCLUDE += $(TEXT_CFLAGS)

# ECMAScript patterns on form fields. Same pkg-config rule as text.
REGEX_PC ?= ghoti.io-regex$(BRANCH)
REGEX_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(REGEX_PC) 2>/dev/null)
REGEX_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(REGEX_PC) 2>/dev/null)
ifeq ($(strip $(REGEX_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-regex was not found by pkg-config. Install regex into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. There is deliberately no sibling-checkout fallback.)
endif
endif
INCLUDE += $(REGEX_CFLAGS)

# Tang runs the templates. Same pkg-config rule as regex.
LTANG_PC ?= ghoti.io-lang-tang$(BRANCH)
LTANG_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(LTANG_PC) 2>/dev/null)
LTANG_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(LTANG_PC) 2>/dev/null)
ifeq ($(strip $(LTANG_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-lang-tang was not found by pkg-config. Install lang-tang into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. There is deliberately no sibling-checkout fallback.)
endif
endif
INCLUDE += $(LTANG_CFLAGS)

# The kit archive. Same pkg-config rule as lang-tang.
ARC_PC ?= ghoti.io-archive$(BRANCH)
ARC_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(ARC_PC) 2>/dev/null)
ARC_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(ARC_PC) 2>/dev/null)
ifeq ($(strip $(ARC_CFLAGS)),)
ifndef SKIP_DEP_CHECK
$(error ghoti.io-archive was not found by pkg-config. Install archive into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. There is deliberately no sibling-checkout fallback.)
endif
endif
INCLUDE += $(ARC_CFLAGS)

# The memory backend is a test double, not a link dependency of the library.
# The tests need it, so a goal other than building or installing the library
# fails here naming the fix, rather than later as a missing header.
LIBRARY_GOALS := all install uninstall debug install-debug uninstall-debug check-symbols
MEM_PC ?= ghoti.io-defiant-storage-memory$(BRANCH)
MEM_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(MEM_PC) 2>/dev/null)
MEM_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(MEM_PC) 2>/dev/null)
ifeq ($(strip $(MEM_CFLAGS)),)
ifndef SKIP_DEP_CHECK
ifneq ($(filter-out $(LIBRARY_GOALS),$(or $(MAKECMDGOALS),all)),)
$(error ghoti.io-defiant-storage-memory was not found by pkg-config, and the tests need it. Install defiant-storage-memory into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. The library itself does not need it: `make all` and `make install` build without it.)
endif
endif
endif
INCLUDE += $(MEM_CFLAGS)

# So is the SQLite backend: the list tests run the same lists against it and
# against memory, because a list is compiled into a storage query and each
# backend answers that query its own way.
SQL_PC ?= ghoti.io-defiant-storage-sqlite$(BRANCH)
SQL_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(SQL_PC) 2>/dev/null)
SQL_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(SQL_PC) 2>/dev/null)
ifeq ($(strip $(SQL_CFLAGS)),)
ifndef SKIP_DEP_CHECK
ifneq ($(filter-out $(LIBRARY_GOALS),$(or $(MAKECMDGOALS),all)),)
$(error ghoti.io-defiant-storage-sqlite was not found by pkg-config, and the tests need it. Install defiant-storage-sqlite into the same prefix as cutil and point PKG_CONFIG_PATH at its .pc directory. The library itself does not need it: `make all` and `make install` build without it.)
endif
endif
endif
INCLUDE += $(SQL_CFLAGS)

# And the Postgres backend, where it is: its key store is the third the
# subject suite runs on (make test-keystore-postgres, story S5b). It needs
# libpq, which only defiant-storage-postgres's derived image has, so here it
# is optional. Found, the tests are built with it; not found, the Postgres arm
# is not built and that target says where it runs.
PG_PC ?= ghoti.io-defiant-storage-postgres$(BRANCH)
PG_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(PG_PC) 2>/dev/null)
PG_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(PG_PC) 2>/dev/null)
ifneq ($(strip $(PG_LIBS)),)
INCLUDE += $(PG_CFLAGS) -DGDEFCORE_TEST_HAVE_PG
# The scale test's Postgres arm reads the server's own plans on a connection
# of its own (story S10), so it also needs libpq's headers, which the derived
# image has and a developer host does not (a host may hold the backend in its
# prefix and only libpq's runtime). Found, the tests link libpq; not found,
# that arm says what it needs.
PQ_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags libpq 2>/dev/null)
PQ_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs libpq 2>/dev/null)
ifneq ($(strip $(PQ_LIBS)),)
PG_LIBS += $(PQ_LIBS)
INCLUDE += $(PQ_CFLAGS) -DGDEFCORE_TEST_HAVE_PQ
endif
endif

# A private PREFIX does not hold cutil, defiant-storage or security. Test
# binaries need those -L directories at run time. They stay off LDFLAGS: an
# rpath there is recorded in the installed library and names this build machine.
# First occurrence wins. Alphabetical sort put an older copy of the same
# soname ahead of the one pkg-config compiled against.
DEP_LIB_DIRS := $(shell printf '%s\n' $(patsubst -L%,%,$(filter -L%,$(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS) $(PG_LIBS))) | awk '!seen[$$0]++')
empty :=
space := $(empty) $(empty)
DEP_LD_PATH := $(subst $(space),:,$(strip $(DEP_LIB_DIRS)))

# Automatically collect all .c source files under the src directory.
SOURCES := $(shell find src -type f -name '*.c')

# Convert each source file path to an object file path.
LIBOBJECTS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SOURCES))

TESTFLAGS := `PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs --cflags gtest`
# The compile half of the same answer. Without it a test object found gtest's
# headers only where the host compiler looks by default, which is true of a
# distribution's libgtest-dev and of no cross compiler: suite/tools/xarch's
# first run of this library (story S10) built it for s390x and SPARC64 and
# compiled no test program. As -isystem, which is how the host compiler treats
# a distribution's /usr/include copy, so gtest's own templates are not held to
# this library's warnings.
TEST_COMPILE_FLAGS := `PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags gtest | sed 's/\(^\| \)-I/\1-isystem /g'`

# The checks `make test` runs besides the tests themselves. Named in a
# variable so that a build which cannot satisfy them can clear it: the
# coverage target does, because --coverage links the gcov runtime, whose
# mangle_path check-symbols is right to reject in a shipping library and
# wrong to reject in an instrumented one. Spelled as text's TEST_GATES is.
TEST_GATES ?= check-symbols check-aliasing check-seams check-prefix check-labels check-noveto check-access check-account check-inst check-subject check-keystore check-keystores check-form check-render check-erasure check-oracle check-readpaths check-routes check-tenant check-renderkey check-wait check-contexts check-bus check-defects check-safeout check-templates check-tpermission check-menu check-menuedit check-layout check-assets check-region check-tangtypes check-structure check-layoutedit check-view check-upload check-settings check-message check-manifest check-conditions check-grants check-admin check-can check-revisions check-paths check-listplan check-relations check-groups check-personal check-callbacks check-suspend check-sweep check-restore check-migration check-scale check-model check-sizes check-sanitizer-build

# Valgrind flags (exclude "still reachable" as it's not a leak)
# --suppressions: see tests/valgrind.supp. It holds allocations that are
# demonstrably glibc's rather than ours, each with the evidence that its
# frames are narrow enough not to hide a leak of our own.
VALGRIND_FLAGS := --leak-check=full --show-leak-kinds=definite,indirect,possible --track-origins=yes --error-exitcode=1 --fair-sched=yes --suppressions=tests/valgrind.supp

####################################################################
# Test discovery
####################################################################

# Optional shared test helper (if present).
TEST_HELPER_SRC := $(wildcard tests/test_helpers.cpp)
TEST_HELPER_OBJ := $(patsubst tests/%.cpp,$(OBJ_DIR)/tests/%.o,$(TEST_HELPER_SRC))

# The static archive, not -l: a static link resolves hidden symbols, so the
# tests can exercise internals the shared library does not export.
# --whole-archive because anything registering itself from a constructor is
# otherwise dropped - a plain archive link only pulls in object files that
# something references by name.
MODELLIBRARY := -Wl,--whole-archive $(APP_DIR)/$(STATIC_TARGET) -Wl,--no-whole-archive $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS)

# Windows has no fopencookie, so FailingSink (tests/test_helpers.h) serves its
# failures from a wrapper around the library's fprintf instead of from the
# stream. MinGW's headers spell fprintf __mingw_fprintf in C.
ifeq ($(OS_NAME), Windows)
TEST_LDFLAGS := -Wl,--wrap=__mingw_fprintf
else
TEST_LDFLAGS :=
endif
TEST_LDFLAGS += $(foreach d,$(DEP_LIB_DIRS),-Wl,-rpath,$(d))

# The example module is a test artifact: one .so the native loader opens, and
# the same translation unit compiled into the module test as the guest.
# Release tests link the static archive, so this .so links the shared library
# and the two copies of an alter must keep the same layout. ASan tests link
# the sanitized shared library only, and this .so links that one copy.
EXAMPLE_LINK := -L$(APP_DIR) -l$(SUITE)-$(PROJECT)$(BRANCH) -Wl,-rpath,$(abspath $(APP_DIR))
# Recursive: ASAN_APP_DIR is defined with the sanitizer tree, below this line.
ASAN_EXAMPLE_LINK = -L$(ASAN_APP_DIR) -l$(SUITE)-$(PROJECT)$(BRANCH)-asan -Wl,-rpath,$(abspath $(ASAN_APP_DIR))
MODULE_EXAMPLE_DEF := -DGDEFCORE_MODULE_EXAMPLE=\"$(abspath $(APP_DIR))/libgdefcore-module-example.$(LIB_EXTENSION)\"
EFFECTIVE_DEF := -DGDEFCORE_EFFECTIVE_CONFIG=\"$(abspath $(APP_DIR))/examples/effective-config$(EXE_EXTENSION)\"
EXAMPLE_RPATH := $(foreach d,$(DEP_LIB_DIRS),-Wl,-rpath,$(d))
ASAN_MODULE_EXAMPLE_DEF = -DGDEFCORE_MODULE_EXAMPLE=\"$(abspath $(ASAN_APP_DIR))/libgdefcore-module-example.$(LIB_EXTENSION)\"
# The bank module (tests/module_bank.c): Tang types a module defines, built as
# the example module is, a .so for the native loader and a guest in the test.
MODULE_BANK_DEF := -DGDEFCORE_MODULE_BANK=\"$(abspath $(APP_DIR))/libgdefcore-module-bank.$(LIB_EXTENSION)\"
ASAN_MODULE_BANK_DEF = -DGDEFCORE_MODULE_BANK=\"$(abspath $(ASAN_APP_DIR))/libgdefcore-module-bank.$(LIB_EXTENSION)\"

# Discover test sources and compute an executable name for each, as
# "path|name" pairs. test_foo.cpp -> testFoo.
TEST_PAIRS := $(shell find tests -type f -name 'test_*.cpp' 2>/dev/null | sort | grep -v test_helpers | while read f; do \
	echo "$$f|$$(basename "$$f" .cpp | sed 's/test_/test/; s/^test\([a-z]\)/test\U\1/')"; done)
TEST_SOURCES := $(foreach pair,$(TEST_PAIRS),$(word 1,$(subst |, ,$(pair))))
TEST_NAMES := $(foreach pair,$(TEST_PAIRS),$(word 2,$(subst |, ,$(pair))))
TEST_EXECUTABLES := $(addprefix $(APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))

# Automatically collect all example .c files.
EXAMPLE_SOURCES := $(shell find examples -type f -name '*.c' 2>/dev/null)
EXAMPLES := $(patsubst examples/%.c,$(APP_DIR)/examples/%$(EXE_EXTENSION),$(EXAMPLE_SOURCES))

# Where the test fixtures live. Tests run from build/.../apps, so the path is
# baked in at compile time.
MODEL_ROOT := $(CURDIR)
TEST_DATA := $(CURDIR)/tests/data

# The plant gates build in a scratch copy of this tree that starts from the
# finished build, so the copy has to compile with the flags this tree did or
# every object is stale and the library is compiled again for every plant. The
# one path that is baked into the objects of every test is handed to the copy
# as a make argument. The example module and the example program are named by
# path in two test objects only, and those objects have a stamp of their own
# (EXAMPLE_STAMP), so a copy compiles those two and nothing else for them. The
# helpers are defiant-storage's, installed with its conformance suites
# (plant-lib.sh).
STOR_CONFORMANCE := $(strip $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --variable=conformance_dir $(STOR_PC) 2>/dev/null))
PLANT_PATHS = TEST_DATA=$(TEST_DATA)
PLANT_LIB = $(STOR_CONFORMANCE)/plant-lib.sh

all: $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET) ## Build shared + static libraries

####################################################################
# Dependency Inclusion
####################################################################

TEST_DEPFILES := $(foreach pair,$(TEST_PAIRS),$(OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d)
# The ASan tree needs these as much as the release tree does, and did not
# have them. A header change therefore left its objects stale: adding a
# field to GDEFCORE_Limits and running `make test-asan` reported
# "AddressSanitizer: unknown-crash ... in gdefcore_limits_default", which reads
# as a defect in the library and was a struct written by new code into a
# buffer sized by old code. A clean rebuild passed. That failure mode is
# worse than a stale result, because the report names a source line and
# accuses working code.
DEPFILES := $(LIBOBJECTS:.o=.d) $(TEST_HELPER_OBJ:.o=.d) $(TEST_DEPFILES)
-include $(DEPFILES)

####################################################################
# Object Files
####################################################################

####################################################################
# Generated version header
####################################################################

LIBVER_GEN := $(GEN_DIR)/ghoti.io/$(PROJECT)/libver_gen.h
# EVERY rule that compiles a translation unit carries `| $(LIBVER_GEN)`, not
# just the release library's. Each one reaches this generated header -
# macros.h includes namespace.h includes libver.h includes libver_gen.h - so
# a rule without it works only on a tree where something else already
# generated the file. That is the worst shape a build defect takes: it passes
# for everyone who has built before and fails for everyone who has not, and
# under -j it is a race rather than a clean failure.
#
# Every rule that compiles an object needs it, and copying a Makefile copies
# its defects. This is that: the release rule had it and
# the ASan, fuzz and test rules did not, so `make test` passed on any warm
# tree while `make clean && make test-asan` failed on all of them.

# libver_gen.h is regenerated on every build and rewritten only when its content
# changes, so a variable given on the command line - make MAJOR_VERSION=2, or
# make BRANCH=-dev - takes effect. Keying the rule on the Makefile's timestamp
# alone left the previous token and version baked into the build, and nothing
# said so.
# Where the manifest is. A tree laid out some other way (the cross build's
# scratch directory) names it.
LIBRARIES_TXT ?= ../../suite/libraries.txt

.PHONY: force-libver
force-libver:

$(LIBVER_GEN): force-libver
	@if [ -z "$(LIBVER_SYMBOL)" ]; then \
		printf "### LIBVER_SYMBOL is empty ###\n" >&2; \
		printf "Every exported symbol would lose its version namespace.\n" >&2; \
		exit 1; \
	fi
	@mkdir -p $(@D)
	@printf '%s\n' \
		'// Generated by the Makefile. Do not edit.' \
		'#ifndef GHOTI_IO_GDEFCORE_LIBVER_GEN_H' \
		'#define GHOTI_IO_GDEFCORE_LIBVER_GEN_H' \
		'' \
		'/** The symbol namespace for this build, from the Makefile'"'"'s BRANCH. */' \
		'#define GHOTIIO_DEFCORE_NAME $(LIBVER_SYMBOL)' \
		'' \
		'/** Human-readable version of this build. */' \
		'#define GHOTIIO_DEFCORE_VERSION "$(VERSION_STRING)"' \
		'' \
		'/** The same version as three integers. */' \
		'#define GHOTIIO_DEFCORE_VERSION_MAJOR $(MAJOR_VERSION)' \
		'#define GHOTIIO_DEFCORE_VERSION_MINOR $(VERSION_MINOR_ONLY)' \
		'#define GHOTIIO_DEFCORE_VERSION_PATCH $(VERSION_PATCH_ONLY)' \
		'' \
		'#endif // GHOTI_IO_GDEFCORE_LIBVER_GEN_H' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

$(OBJ_DIR)/%.o: src/%.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@printf "\n### Compiling $@ ###\n"
	@mkdir -p $(@D)
	$(CC) $(LIB_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

####################################################################
# Shared Library
####################################################################

$(APP_DIR)/$(TARGET): $(LIBOBJECTS)
	@printf "\n### Compiling Model Library ###\n"
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -shared -o $@ $^ $(LDFLAGS) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(OS_SPECIFIC_LIBRARY_NAME_FLAG)

ifeq ($(OS_NAME), Linux)
	@ln -f -s $(TARGET) $(APP_DIR)/$(SO_NAME)
	@ln -f -s $(SO_NAME) $(APP_DIR)/$(BASE_NAME)
endif

####################################################################
# Static Library
####################################################################

$(APP_DIR)/$(STATIC_TARGET): $(LIBOBJECTS)
	@printf "\n### Archiving Static Model Library ###\n"
	@mkdir -p $(@D)
	@rm -f $@
	ar rcs $@ $^

####################################################################
# Unit Tests
####################################################################

ifneq ($(TEST_HELPER_SRC),)
$(TEST_HELPER_OBJ): $(TEST_HELPER_SRC) $(FLAGS_STAMP)
	@printf "\n### Compiling Test Helper ###\n"
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@
endif

# Test sources live in tests/ and tests/unit/; the object name comes from the
# basename either way, so the executable name matches.
$(OBJ_DIR)/tests/%.o: tests/%.cpp $(FLAGS_STAMP) | $(LIBVER_GEN)
	@printf "\n### Compiling Test: $* ###\n"
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) $(TEST_COMPILE_FLAGS) -Itests -DGDEFCORE_TEST_DATA=\"$(TEST_DATA)\" $(TEST_OBJ_DEFS) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(FLAGS_STAMP) | $(LIBVER_GEN)
	@printf "\n### Compiling Test: $* ###\n"
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) $(TEST_COMPILE_FLAGS) -Itests -DGDEFCORE_TEST_DATA=\"$(TEST_DATA)\" $(TEST_OBJ_DEFS) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

# test_module.cpp names the example module by path and test_inst.cpp names the
# example program by path; no other test is compiled with either, and both
# paths are the build directory's own (absolute), so a copy of the tree
# compiles these two for its own paths and keeps every other test object.
$(OBJ_DIR)/tests/test_module.o: TEST_OBJ_DEFS = $(MODULE_EXAMPLE_DEF)
$(OBJ_DIR)/tests/test_module.o: $(EXAMPLE_STAMP)
$(OBJ_DIR)/tests/test_inst.o: TEST_OBJ_DEFS = $(EFFECTIVE_DEF)
$(OBJ_DIR)/tests/test_tangtypes.o: TEST_OBJ_DEFS = $(MODULE_BANK_DEF)
$(OBJ_DIR)/tests/test_tangtypes.o: $(EXAMPLE_STAMP)
$(OBJ_DIR)/tests/test_inst.o: $(EXAMPLE_STAMP)

# Build rule for one test executable. $1 = source path, $2 = executable name.
# Tests compile to .o first and link separately, so a library change relinks
# without recompiling every test.
#
# The archive is a normal prerequisite because that is what the link line
# uses, and a change to the library therefore relinks the tests. Naming only
# the shared library here - which is what this rule used to do - left nothing
# in the chain that builds the archive, so `make test` failed outright on a
# clean tree and raced under -j. The .so is order-only: it is not linked, but
# check-symbols and the test run both want it built.
define test-executable-rule
TEST_OBJ_$1 := $(OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(APP_DIR)/$2$(EXE_EXTENSION): $$(TEST_OBJ_$1) $(TEST_HELPER_OBJ) \
		$(APP_DIR)/$(STATIC_TARGET) | $(APP_DIR)/$(TARGET)
	@printf "\n### Linking Test: $2 ###\n"
	@mkdir -p $$(@D)
	$(CXX) $(CXXFLAGS) -o $$@ $$(TEST_OBJ_$1) $(TEST_HELPER_OBJ) $(LDFLAGS) $(TEST_LDFLAGS) $(MODELLIBRARY) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS) $(PG_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

# TODO(windows): the example is a .so here. A DLL name is untested.
# The tree's own library is linked, and its directory put in the runpath,
# ahead of LDFLAGS: a prefix holding an older installed copy would otherwise
# be searched first, and a module calling a function newer than that copy
# fails to open.
$(APP_DIR)/libgdefcore-module-example.$(LIB_EXTENSION): tests/module_example.c \
		$(APP_DIR)/$(TARGET) $(FLAGS_STAMP) $(EXAMPLE_STAMP)
	@printf "\n### Linking example module ###\n"
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -fPIC -shared $(INCLUDE) -o $@ $< $(EXAMPLE_LINK) $(LDFLAGS)

$(APP_DIR)/testModule$(EXE_EXTENSION): $(APP_DIR)/libgdefcore-module-example.$(LIB_EXTENSION)

$(APP_DIR)/libgdefcore-module-bank.$(LIB_EXTENSION): tests/module_bank.c \
		$(APP_DIR)/$(TARGET) $(FLAGS_STAMP) $(EXAMPLE_STAMP)
	@printf "\n### Linking bank module ###\n"
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -fPIC -shared $(INCLUDE) -o $@ $< $(EXAMPLE_LINK) $(LDFLAGS) $(LTANG_LIBS)

$(APP_DIR)/testTangtypes$(EXE_EXTENSION): $(APP_DIR)/libgdefcore-module-bank.$(LIB_EXTENSION)
$(APP_DIR)/testInst$(EXE_EXTENSION): $(APP_DIR)/examples/effective-config$(EXE_EXTENSION)

####################################################################
# Examples
####################################################################

# Links the archive, so it depends on the archive; see test-executable-rule.
$(APP_DIR)/examples/%$(EXE_EXTENSION): examples/%.c $(APP_DIR)/$(STATIC_TARGET) \
		$(FLAGS_STAMP) | $(APP_DIR)/$(TARGET)
	@printf "\n### Compiling Example: $* ###\n"
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ $< $(LDFLAGS) $(EXAMPLE_RPATH) $(MODELLIBRARY) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS)

####################################################################
# Commands
####################################################################

# General commands
.PHONY: clean cloc docs docs-pdf examples coverage check-symbols check-lists check-aliasing check-mtl-survey check-sanitizer-build
.PHONY: oracle-build oracle-version
# Release build commands
.PHONY: all install test test-quiet test-asan test-valgrind test-valgrind-quiet test-watch uninstall watch
# Debug build commands
.PHONY: all-debug install-debug test-debug test-valgrind-debug test-watch-debug uninstall-debug watch-debug
# Fuzz commands
.PHONY: fuzz fuzz-clean

watch: ## Watch the file directory for changes and compile the target
	@while true; do \
		make --no-print-directory all; \
		printf "\033[0;32m\n"; \
		printf "#########################\n"; \
		printf "# Waiting for changes.. #\n"; \
		printf "#########################\n"; \
		printf "\033[0m\n"; \
		inotifywait -qr -e modify -e create -e delete -e move src include tests Makefile --exclude '/\.'; \
		done

test-watch: ## Watch the file directory for changes and run the unit tests
	@while true; do \
		make --no-print-directory all; \
		make --no-print-directory test; \
		printf "\033[0;32m\n"; \
		printf "#########################\n"; \
		printf "# Waiting for changes.. #\n"; \
		printf "#########################\n"; \
		printf "\033[0m\n"; \
		inotifywait -qr -e modify -e create -e delete -e move src include tests Makefile --exclude '/\.'; \
		done

examples: ## Build all examples
examples: $(APP_DIR)/$(TARGET) $(EXAMPLES)
	@printf "\033[0;32m\n"
	@printf "############################\n"
	@printf "### Examples built       ###\n"
	@printf "############################\n"
	@printf "\033[0m\n"
	@printf "Examples are available in: $(APP_DIR)/examples/\n"
	@printf "\n"
	@printf "\033[0;33mTo run examples:\033[0m\n"
ifeq ($(OS_NAME), Linux)
	@printf "  Linux: Set LD_LIBRARY_PATH to include the library directory:\n"
	@printf "    export LD_LIBRARY_PATH=\"$(TEST_LD_PATH)\"\n"
	@printf "    $(APP_DIR)/examples/<example>\n"
else ifeq ($(OS_NAME), Mac)
	@printf "  macOS: Set DYLD_LIBRARY_PATH to include the library directory:\n"
	@printf "    export DYLD_LIBRARY_PATH=\"$(TEST_LD_PATH)\"\n"
	@printf "    $(APP_DIR)/examples/<example>\n"
else ifeq ($(OS_NAME), Windows)
	@printf "  Windows (MSYS2): The DLL must be in the same directory or in PATH.\n"
	@printf "    cd $(APP_DIR) && ./examples/<example>$(EXE_EXTENSION)\n"
endif
	@printf "\n"

# So the tests can load the model library and its dependency on cutil. cutil's
# build tree has no release/debug component, so only the leading OS component
# of BUILD applies to it.
TEST_LD_PATH := $(APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE):$(DEP_LD_PATH)

####################################################################
# Symbol namespace check
####################################################################

check-aliasing: ## Fail if the strict-aliasing warning is not actually armed
# CFLAGS names -fstrict-aliasing and -Wstrict-aliasing=1, and neither spelling
# tells you the level that results. -Wall sets the level to 3 on its own, an
# explicit level beats it from either side, and a later explicit level beats
# that - so the resolved level depends on the whole command line, and
# $(EXTRA_CFLAGS) sits at the end of it. `make EXTRA_CFLAGS=-Wstrict-aliasing=3`
# builds this library with the aliasing optimisation armed and the warning
# silent, every flag still present and every comment about them still true.
# The CFLAGS comment has the measured precedence table.
#
# So ask the compiler instead of the flag list: compile a violation with the
# real $(CFLAGS) and require the diagnostic. That reads the level the command
# line resolves to, which no review of the spelling can do. The design is the
# chron session's.
#
# The probe pins the level at exactly 1. Measured on it: level 1 reports it,
# and levels 0, 2 and 3 are all silent.
#
# ---- Do not simplify the probe. Its shape is what makes it discriminating.
#
# Diagnostics at -O2, counted across five violation shapes:
#
#                                                      L0  L1  L2  L3
#   cast of a pointer PARAMETER      <- this probe       0   1   0   0
#   struct-to-struct cast of a parameter                 0   1   0   0
#   a void * stored through a typed lvalue               0   1   1   0
#   *(int *)&local, *(long *)&s->member                  0   2   2   2
#   laundered through a `void * v = p` variable          0   0   0   0
#
# Written the obvious way, `*(int *)&local`, this gate would pass with the
# warning at level 3 and certify nothing - row four is reported at every
# level from 1 up. A later tidy-up that "simplifies" the probe therefore
# silently removes the only thing it measures. The chron session hit this as
# a live near-miss in their own control. Measured here rather than argued:
# with the probe rewritten as `*(int *)&l`, `make
# EXTRA_CFLAGS=-Wstrict-aliasing=3 check-aliasing` exits 0 - the one case the
# gate exists to catch, passing green.
#
# Two axes decide those rows, and they matter if this library ever moves off
# level 1. Isolated pairwise at -O2:
#
#                                              L0  L1  L2  L3
#   *(int *)&g          known object, direct    0   1   1   1
#   int * p = (int *)&g known object, via var   0   1   1   0
#   *(int *)d           PARAMETER, direct       0   1   0   0
#   int * p = (int *)d  parameter, via var      0   1   0   0   <- this probe
#
# Taking the address of an object the compiler can see is what level 2 needs;
# routing the cast through a separate pointer variable is what defeats level
# 3. It is not about storage class - a local is a known object too.
#
# So this probe certifies level 1 and **would be vacuous at level 2**: green,
# asserting nothing. A gate meant to certify "1 or 2, but not 3" needs the
# second row - a known object through a variable. The first row is no use as a
# probe at all, since it fires at every level from 1 up. Change the probe if
# the level ever changes, or the gate silently stops measuring. Axes isolated
# by the chron and image sessions, reproduced here.
#
# Two further limits bound what a green run may be said to mean.
# Level 3 is not blind in general - it catches row four - so this library's
# seven-of-nine sibling libraries sitting at 3 are not uninstrumented, they
# are blind to rows one to three. Row three is the shape obj_load.c actually
# had, eleven times. And nothing catches row five at any level, including 1:
# a clean run here is not evidence about punning laundered through a void *
# variable, which is the spelling real code reaches for most readily.
# Enumerated by the chron session, reproduced here.
#
# So a silent probe has three different causes and they want opposite fixes,
# which is why the failure branch *measures* the cause rather than naming the
# likeliest one. A gate whose diagnosis is one step off sends the next reader
# after something that is not wrong, and they will trust it because the gate
# was right to fire - chron's earlier version blamed a regression that had not
# happened, and this one's first version told a clang user their level was
# wrong when it was 1 and correct:
#
#   $(CC) reports no level at all   a compiler that accepts the option and
#                                   implements nothing. clang does this, so
#                                   under clang there is no instrument here -
#                                   and no sanitizer covers the class either.
#   $(CC) reports 0, 2 or 3         the level is wrong; the flags are present.
#                                   3 is also what -Wall implies, so it is an
#                                   override or a removal and this cannot say
#                                   which - it says so rather than guessing.
#   $(CC) reports 1                 the level is right and it still did not
#                                   fire, which nothing here explains. Suspect
#                                   the probe or the compiler, not CFLAGS.
#
# Reading the level needs its own guard: an empty answer is not a level. clang
# exits 1 and prints nothing, and a flag string gcc rejects produces the same
# empty output from a zero-length variable - so the exit status and a
# non-empty level are both checked before the number is believed. That trap
# is the chron session's, hit twice in one hour from opposite directions.
#
# The clean file is the control and it does two jobs. It must compile *and* be
# silent: if both files failed for an unrelated reason - a bad -I, a missing
# header - the probe's grep would find nothing, and a gate that only asked
# "no diagnostic on the clean one" would pass while measuring nothing.
	@mkdir -p $(BUILD_DIR)
	@printf 'int gdefcore_alias_probe(float * f);\nint gdefcore_alias_probe(float * f) { int * i = (int *)f; *i = 7; return *i; }\n' > $(BUILD_DIR)/alias_probe.c
	@printf 'int gdefcore_alias_clean(int * i);\nint gdefcore_alias_clean(int * i) { *i = 7; return *i; }\n' > $(BUILD_DIR)/alias_clean.c
	@probe=$$($(CC) $(CFLAGS) -Wno-error -c $(BUILD_DIR)/alias_probe.c -o $(BUILD_DIR)/alias_probe.o 2>&1); \
	ctl=$$($(CC) $(CFLAGS) -Wno-error -c $(BUILD_DIR)/alias_clean.c -o $(BUILD_DIR)/alias_clean.o 2>&1); ctlrc=$$?; \
	if [ $$ctlrc -ne 0 ]; then \
		printf '\033[0;31mcheck-aliasing: the control file did not compile, so this gate is measuring nothing:\033[0m\n%s\n' "$$ctl" >&2; \
		exit 1; \
	fi; \
	if printf '%s' "$$ctl" | grep -q 'strict-aliasing'; then \
		printf '\033[0;31mcheck-aliasing: the control file drew a strict-aliasing diagnostic, so the probe proves nothing:\033[0m\n%s\n' "$$ctl" >&2; \
		exit 1; \
	fi; \
	if printf '%s' "$$probe" | grep -q 'strict-aliasing'; then \
		printf 'check-aliasing: the planted violation is reported; the warning is armed at the level CFLAGS resolves to\n'; \
		exit 0; \
	fi; \
	qout=$$($(CC) -Q --help=warnings $(CFLAGS) 2>/dev/null); qrc=$$?; \
	level=$$(printf '%s' "$$qout" | awk '/-Wstrict-aliasing=</{print $$2}'); \
	if [ $$qrc -ne 0 ] || [ -z "$$level" ]; then \
		printf '\033[0;31mcheck-aliasing: the planted violation drew no diagnostic, and $(CC) reports no -Wstrict-aliasing level at all. That is a compiler which accepts the option and implements nothing - clang does exactly this - so the flags are intact and there is no aliasing instrument behind them. No sanitizer covers this class at any -O, so under this compiler the library has none.\033[0m\n' >&2; \
	elif [ "$$level" = 1 ]; then \
		printf '\033[0;31mcheck-aliasing: $(CC) reports -Wstrict-aliasing=1 and the planted violation still drew no diagnostic. The level is right and the warning did not fire, which neither the flags nor the level explains - suspect the probe or the compiler version before touching CFLAGS.\033[0m\n' >&2; \
	else \
		printf '\033[0;31mcheck-aliasing: CFLAGS resolves to -Wstrict-aliasing=%s, and only level 1 reports the planted store - 0, 2 and 3 are all silent on it. The level is wrong; the flags are not missing. Note that 3 is also what -Wall implies, so it means either an explicit override later on the command line or ALIASING flags that stopped being passed, and this cannot tell which.\033[0m\n' "$$level" >&2; \
	fi; \
	exit 1
check-lists: ## Fail if a map or array is missing from a list that names it
# Every map in GDEFCORE_Mtl_Material is named in a free list, a defaults list, a
# dump list and the fuzzer's comparison; every owned array in GDEFCORE_Obj is
# named in a steal and a free. Nothing but this makes them agree. The dump
# and the fuzzer are why it is a gate rather than a comment: the fuzzer
# compares a parse against a reparse, so a map missing from BOTH the dumper
# and the comparison is missing symmetrically - the round trip agrees and the
# map is gone. Neither list can check the other.
	@python3 tools/check-lists.py

check-mtl-survey: ## Fail if a pinned 3ds Max MTL uses a map spelling the loader skips
# The files are not in the repository. fetch.sh is idempotent when the
# sha256 already matches, and install.sh runs it too because the script
# lives at tools/*/fetch.sh. The self-test plants map_Kn, which the corpus
# does not contain, so a classifier that accepts every token still fails.
	@sh tools/corpus/fetch.sh
	@python3 tools/corpus/survey.py --self-test
	@python3 tools/corpus/survey.py

check-symbols: ## Fail if any exported symbol lacks the version namespace
check-symbols: $(APP_DIR)/$(TARGET)
ifeq ($(OS_NAME), Linux)
	@leaked=$$(nm -D --defined-only $(APP_DIR)/$(TARGET) \
		| awk '$$2 ~ /^[TDBR]$$/ {print $$3}' \
		| grep -v '^$(LIBVER_SYMBOL)_' | grep -v '^_' || true); \
	if [ -n "$$leaked" ]; then \
		printf "\033[0;31m\n### Exported symbols missing the $(LIBVER_SYMBOL)_ namespace ###\033[0m\n" >&2; \
		printf "%s\n" "$$leaked" >&2; \
		printf "\nEach needs a '#define <name> GHOTIIO_DEFCORE(<name>)' line in namespace.h.\n" >&2; \
		exit 1; \
	fi
	@unexported=$$(find include -name '*.h' -exec awk '/^#if DOXYGEN/{d=1} d==0 && /^[a-z_][A-Za-z0-9_ ]*\**[[:space:]]*gdefcore_[a-z0-9_]+[[:space:]]*\(/{print FILENAME": "$$0} /^#endif/{d=0}' {} + \
		| grep -vE 'typedef|static inline' || true); \
	if [ -n "$$unexported" ]; then \
		printf "\033[0;31m\n### Public declarations without GDEFCORE_API ###\033[0m\n" >&2; \
		printf "%s\n" "$$unexported" >&2; \
		printf "\nThese are hidden in the shared library. The tests link the archive and\n" >&2; \
		printf "would not notice; a consumer gets an undefined reference.\n" >&2; \
		exit 1; \
	fi
	@split=$$(nm -D --undefined-only $(APP_DIR)/$(TARGET) \
		| awk '{print $$2}' | grep '^$(LIBVER_SYMBOL)_' || true); \
	if [ -n "$$split" ]; then \
		printf "\033[0;31m\n### Renamed but undefined - a split symbol ###\033[0m\n" >&2; \
		printf "%s\n" "$$split" >&2; \
		printf "\nA translation unit referenced the namespaced name while the one that\n" >&2; \
		printf "defines it did not see the rename - usually an internal header that\n" >&2; \
		printf "declares or defines something without including macros.h first.\n" >&2; \
		exit 1; \
	fi
	@nomacros=$$(find include src -name '*.h' \
		! -name 'libver.h' ! -name 'libver_gen.h' ! -name 'namespace.h' ! -name 'macros.h' \
		-exec grep -L '#include <ghoti.io/defiant-core/macros.h>' {} + || true); \
	if [ -n "$$nomacros" ]; then \
		printf "\033[0;31m\n### Headers that do not include macros.h ###\033[0m\n" >&2; \
		printf "%s\n" "$$nomacros" >&2; \
		printf "\nEvery header must include <ghoti.io/defiant-core/macros.h> before it declares\n" >&2; \
		printf "anything, so that the renames in namespace.h are already in effect. A\n" >&2; \
		printf "header that skips it can name a type before that type has been renamed,\n" >&2; \
		printf "producing two different types under one spelling.\n" >&2; \
		exit 1; \
	fi
	@badguards=$$(find include src -name '*.h' -exec awk 'FNR==1{d=0} !d && /^#ifndef/{print $$2; d=1}' {} + \
		| awk '$$1 !~ /^GHOTI_IO_GDEFCORE_/ {print $$1}' || true); \
	if [ -n "$$badguards" ]; then \
		printf "\033[0;31m\n### Include guards with the wrong prefix ###\033[0m\n" >&2; \
		printf "%s\n" "$$badguards" >&2; \
		printf "\nGuards mirror the path: GHOTI_IO_GDEFCORE_<PATH>_H. A guard without the\n" >&2; \
		printf "library token is one rename away from colliding with another library's.\n" >&2; \
		exit 1; \
	fi
	@dupguards=$$(find include src -name '*.h' -exec awk 'FNR==1{d=0} !d && /^#ifndef/{print $$2; d=1}' {} + \
		| sort | uniq -d || true); \
	if [ -n "$$dupguards" ]; then \
		printf "\033[0;31m\n### Headers sharing an include guard ###\033[0m\n" >&2; \
		printf "%s\n" "$$dupguards" >&2; \
		printf "\nTwo headers with one guard means whichever is included second is\n" >&2; \
		printf "silently empty. Guards mirror the path: GHOTI_IO_GDEFCORE_<PATH>_H.\n" >&2; \
		exit 1; \
	fi
	@printf "\033[0;32mEvery exported symbol carries the $(LIBVER_SYMBOL)_ namespace.\033[0m\n"
	@printf "\033[0;32mEvery public declaration carries GDEFCORE_API.\033[0m\n"
	@printf "\033[0;32mEvery header includes macros.h.\033[0m\n"
	@printf "\033[0;32mEvery include guard is unique and correctly prefixed.\033[0m\n"
else
	@printf "check-symbols: skipped (Linux only)\n"
endif

# A gate copies the finished build into its scratch tree (tools/plant-lib.sh),
# so under make -j no gate may start before every test executable is linked.
$(TEST_GATES): | $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES)

test: ## Make and run the unit tests
test: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) $(TEST_GATES)
# `|| exit 1` is what makes this a gate at all. Without it the loop ran every
# binary and discarded every exit status, so `make test` returned 0 whatever
# happened - a failing assertion, a segfault, a sanitizer abort. The failure
# was visible only as "[  FAILED  ]" text in the log, which meant anything
# scoring this target had to read the log, and a crash prints no such line at
# all. Measured before the fix: a deliberate EXPECT_EQ(1, 2) gave exit 0, and
# so did a null dereference. test-asan already had this; test and
# test-valgrind did not.
	@for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		printf "\033[0;30;43m\n"; \
		printf "############################\n"; \
		printf "### Running %s tests ###\n" "$$test_name"; \
		printf "############################"; \
		printf "\033[0m\n\n"; \
		LD_LIBRARY_PATH="$(TEST_LD_PATH)" $$test_exe --gtest_brief=1 || exit 1; \
	done

test-quiet: ## Run tests with minimal output (one line per test suite)
test-quiet: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES)
	@total_tests=0; total_passed=0; total_failed=0; total_time=0; failed_suites=""; \
	printf "\n\033[1;36m%-30s %8s %10s %s\033[0m\n" "Test Suite" "Tests" "Time" "Status"; \
	printf "\033[1;36m%-30s %8s %10s %s\033[0m\n" "------------------------------" "--------" "----------" "------"; \
	for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		output=$$(LD_LIBRARY_PATH="$(TEST_LD_PATH)" $$test_exe --gtest_brief=1 2>&1); \
		exit_code=$$?; \
		num_tests=$$(echo "$$output" | grep -oP '\[\s*=+\s*\]\s*\K\d+(?=\s+tests?)' | head -1); \
		time_ms=$$(echo "$$output" | grep -oP '\(\K\d+(?=\s*ms\s*total\))' | head -1); \
		[ -z "$$num_tests" ] && num_tests=0; \
		[ -z "$$time_ms" ] && time_ms=0; \
		total_tests=$$((total_tests + num_tests)); \
		total_time=$$((total_time + time_ms)); \
		if [ $$exit_code -eq 0 ]; then \
			total_passed=$$((total_passed + num_tests)); \
			printf "%-30s %8d %8dms \033[0;32mPASS\033[0m\n" "$$test_name" "$$num_tests" "$$time_ms"; \
		else \
			failures=$$(echo "$$output" | grep -oP '\[\s*FAILED\s*\]\s*\K\d+' | head -1); \
			[ -z "$$failures" ] && failures=$$num_tests; \
			total_failed=$$((total_failed + failures)); \
			total_passed=$$((total_passed + num_tests - failures)); \
			printf "%-30s %8d %8dms \033[0;31mFAIL\033[0m\n" "$$test_name" "$$num_tests" "$$time_ms"; \
			failed_suites="$$failed_suites\n\033[0;31m=== $$test_name FAILURES ===\033[0m\n$$output\n"; \
		fi; \
	done; \
	printf "\033[1;36m%-30s %8s %10s %s\033[0m\n" "------------------------------" "--------" "----------" "------"; \
	if [ $$total_failed -eq 0 ]; then \
		printf "\033[0;32m%-30s %8d %6dms PASS\033[0m\n\n" "TOTAL" "$$total_tests" "$$total_time"; \
	else \
		printf "\033[0;31m%-30s %8d %6dms FAIL (%d failed)\033[0m\n" "TOTAL" "$$total_tests" "$$total_time" "$$total_failed"; \
		printf "$$failed_suites\n"; \
		exit 1; \
	fi

test-valgrind: ## Run all tests under valgrind (Linux only)
test-valgrind: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES)
# VALGRIND_FLAGS carries --error-exitcode=1, so valgrind reports a leak or an
# invalid access in its status - and the loop used to discard it, along with
# the test binary's own. See the note on `test`.
ifeq ($(OS_NAME), Linux)
	@for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		printf "\033[0;30;43m\n"; \
		printf "############################\n"; \
		printf "### Running %s tests under Valgrind ###\n" "$$test_name"; \
		printf "############################"; \
		printf "\033[0m\n\n"; \
		LD_LIBRARY_PATH="$(TEST_LD_PATH)" valgrind $(VALGRIND_FLAGS) $$test_exe --gtest_brief=1 || exit 1; \
	done
else
	@printf "\033[0;31m\nValgrind is only available on Linux\n\033[0m\n"
	@exit 1
endif

# test-valgrind-quiet passes only when both the tests pass and Valgrind is
# clean, so a FAIL here can mean an assertion failure even with no leaks.
test-valgrind-quiet: ## Run tests under valgrind with minimal output (Linux only)
test-valgrind-quiet: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES)
ifeq ($(OS_NAME), Linux)
	@total_tests=0; total_failed=0; total_time=0; failed_suites=""; \
	printf "\n\033[1;35m%-30s %8s %10s %s\033[0m\n" "Test Suite (Valgrind)" "Tests" "Time" "Status"; \
	printf "\033[1;35m%-30s %8s %10s %s\033[0m\n" "------------------------------" "--------" "----------" "------"; \
	for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		output=$$(LD_LIBRARY_PATH="$(TEST_LD_PATH)" valgrind $(VALGRIND_FLAGS) $$test_exe --gtest_brief=1 2>&1); \
		exit_code=$$?; \
		num_tests=$$(echo "$$output" | grep -oP '\[\s*=+\s*\]\s*\K\d+(?=\s+tests?)' | head -1); \
		time_ms=$$(echo "$$output" | grep -oP '\(\K\d+(?=\s*ms\s*total\))' | head -1); \
		[ -z "$$num_tests" ] && num_tests=0; \
		[ -z "$$time_ms" ] && time_ms=0; \
		total_tests=$$((total_tests + num_tests)); \
		total_time=$$((total_time + time_ms)); \
		has_leak=$$(echo "$$output" | grep -c "are definitely lost\|are indirectly lost\|are possibly lost" || true); \
		if [ $$exit_code -eq 0 ] && [ $$has_leak -eq 0 ]; then \
			printf "%-30s %8d %8dms \033[0;32mPASS\033[0m\n" "$$test_name" "$$num_tests" "$$time_ms"; \
		else \
			if [ $$has_leak -gt 0 ]; then status_msg="LEAK"; else status_msg="FAIL"; fi; \
			total_failed=$$((total_failed + 1)); \
			printf "%-30s %8d %8dms \033[0;31m%s\033[0m\n" "$$test_name" "$$num_tests" "$$time_ms" "$$status_msg"; \
			failed_suites="$$failed_suites\n\033[0;31m=== $$test_name FAILURES ===\033[0m\n$$output\n"; \
		fi; \
	done; \
	printf "\033[1;35m%-30s %8s %10s %s\033[0m\n" "------------------------------" "--------" "----------" "------"; \
	if [ $$total_failed -eq 0 ]; then \
		printf "\033[0;32m%-30s %8d %6dms PASS\033[0m\n\n" "TOTAL" "$$total_tests" "$$total_time"; \
	else \
		printf "\033[0;31m%-30s %8d %6dms FAIL (%d suites)\033[0m\n" "TOTAL" "$$total_tests" "$$total_time" "$$total_failed"; \
		printf "$$failed_suites\n"; \
		exit 1; \
	fi
else
	@printf "\033[0;31m\nValgrind is only available on Linux\n\033[0m\n"
	@exit 1
endif

####################################################################
# Sanitizer build (ASan + UBSan): separate build dir, run the test suite
####################################################################
# -fno-sanitize-recover: without it UBSan PRINTS a diagnostic and carries on,
# so the process still exits 0 and the suite reports clean over undefined
# behaviour it just described. A gate that cannot fail is not a gate.
#
# float-cast-overflow is named separately because GCC does NOT put it in the
# `undefined` group - and so `-fno-sanitize-recover=undefined` does not reach
# it either. Measured: a cast of 1e30 to int under `-fsanitize=undefined
# -fno-sanitize-recover=undefined` printed nothing and exited 0, and with this
# flag it reports. Converting a float that does not fit is undefined
# behaviour, this library does it wherever a numeric option lands in an
# integer field, and neither half of the gate was watching. The same reasoning
# does not extend to float-divide-by-zero, which IEEE defines.
UBSAN_CHECKS := undefined,float-cast-overflow
# The gate's own -O, pinned rather than inherited. ASAN_CFLAGS starts from
# $(CFLAGS), so without this the sanitizer tree silently tracks the release
# level - it is -O2 today because the release build is, and it would become
# -O3 the day that did, with nobody deciding it.
#
# The argument for inheriting is that strict-aliasing and signed-overflow
# assumptions are inert at -O0 and live at -O2, so a UB gate should run at the
# level that ships. That is true about the *optimiser* and says nothing about
# what the *sanitizer sees*, and the two weld into one sentence very easily.
# The text session made that argument, measured it, and withdrew it. Measured
# again here on this library's own ASAN_CFLAGS, one defect per program so
# that halting at the first finding cannot hide a later one:
#
#                          -O1         -O2
#   heap-use-after-free    caught      caught
#   heap-buffer-overflow   caught      caught
#   stack-buffer-overflow  caught      caught
#   use-after-scope        caught      caught
#   signed overflow        caught      caught
#   float-cast overflow    caught      caught
#   strict aliasing        NOT caught  NOT caught
#
# Nothing the sanitizer can see depends on the level, so inheriting never
# bought the coverage the argument implied. The last row is the one that
# decides it: aliasing is the hazard the argument names, and no sanitizer in
# this toolchain reports it at any level - check-aliasing exists because of
# that, and it rejected the planted violation here at compile time, which is
# where that class has to be caught.
#
# use-after-scope was tested because the optimiser can dissolve the scope it
# depends on; it did not differ. That row is the reason to have measured
# rather than copied text's table.
#
# What pinning buys, both specific to this library. FUZZ_SAN is -O1, so the
# gate and the fuzzers now share one codegen and a fuzz artifact reproduces
# under test-asan without a level change in between. And the gate stops
# moving silently when the release level moves.
#
# For a trace that needs reading, `make test-asan BUILD=debug
# CUTIL_PC=ghoti.io-cutil-0` gives -O0. Trace quality is NOT the argument
# here: text measured the reports identical frame for frame and did not claim
# it, and neither does this.
ASAN_UBSAN_FLAGS := -fsanitize=address,$(UBSAN_CHECKS) -fno-sanitize-recover=$(UBSAN_CHECKS) -fno-omit-frame-pointer -g -O1
# The instrumented-coverage tree, kept apart from the release objects for the
# same reason the sanitizer ones are: a plain `make` must never be able to
# find an object built with flags it did not ask for.
COV_BUILD_DIR := ./build/$(BUILD)-cov

ASAN_BUILD_DIR := ./build/$(BUILD)-asan
ASAN_OBJ_DIR := $(ASAN_BUILD_DIR)/objects
ASAN_FLAGS_STAMP := $(ASAN_OBJ_DIR)/.flags
ASAN_APP_DIR := $(ASAN_BUILD_DIR)/apps

ASAN_LIBOBJECTS := $(patsubst src/%.c,$(ASAN_OBJ_DIR)/%.o,$(SOURCES))

# The ASan tree needs header dependencies as much as the release tree does,
# and did not have them. Adding a field to GDEFCORE_Limits and running `make
# test-asan` reported "AddressSanitizer: unknown-crash ... in
# gdefcore_limits_default": a struct written by new code into a buffer sized by
# old code, from objects that no longer matched the header. A clean rebuild
# passed. That is worse than a stale result, because the report names a
# source line and accuses working code.
#
# This sits HERE, after ASAN_LIBOBJECTS, and not with the release DEPFILES
# near the top. `:=` expands immediately, so up there ASAN_LIBOBJECTS is
# still empty and the list came out blank - which looks exactly like a
# working fix, since a no-op build is 0 either way. What tells them apart is
# editing a header and counting: 0 before, and every dependent object after.
ASAN_DEPFILES := $(ASAN_LIBOBJECTS:.o=.d) \
    $(foreach pair,$(TEST_PAIRS),$(ASAN_OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d)
-include $(ASAN_DEPFILES)
ASAN_TARGET := $(BASE_NAME_PREFIX)-asan.$(LIB_EXTENSION)
ASAN_MODELLIBRARY := -L $(ASAN_APP_DIR) -l$(SUITE)-$(PROJECT)$(BRANCH)-asan

ASAN_CFLAGS := $(CFLAGS) $(ASAN_UBSAN_FLAGS) -DGDEFCORE_BUILD -DGDEFCORE_TEST_BUILD
ASAN_CXXFLAGS := $(CXXFLAGS) $(ASAN_UBSAN_FLAGS)
ASAN_LDFLAGS := $(LDFLAGS) $(ASAN_UBSAN_FLAGS)
ifeq ($(UNAME_S), Linux)
	ASAN_CFLAGS += -fPIC
endif

$(ASAN_OBJ_DIR)/%.o: src/%.c $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@printf "\n### Compiling (ASan+UBSan): $< ###\n"
	@mkdir -p $(@D)
	$(CC) $(ASAN_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(ASAN_APP_DIR)/$(ASAN_TARGET): $(ASAN_LIBOBJECTS)
	@printf "\n### Linking ASan+UBSan Model Library ###\n"
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) -shared -o $@ $^ $(ASAN_LDFLAGS) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS)

$(ASAN_OBJ_DIR)/tests/%.o: tests/%.cpp $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@printf "\n### Compiling ASan Test: $* ###\n"
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) $(INCLUDE) $(TEST_COMPILE_FLAGS) -Itests -DGDEFCORE_TEST_DATA=\"$(TEST_DATA)\" $(ASAN_MODULE_EXAMPLE_DEF) $(ASAN_MODULE_BANK_DEF) $(EFFECTIVE_DEF) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(ASAN_OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@printf "\n### Compiling ASan Test: $* ###\n"
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) $(INCLUDE) $(TEST_COMPILE_FLAGS) -Itests -DGDEFCORE_TEST_DATA=\"$(TEST_DATA)\" $(ASAN_MODULE_EXAMPLE_DEF) $(ASAN_MODULE_BANK_DEF) $(EFFECTIVE_DEF) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

define asan-test-executable-rule
ASAN_TEST_OBJ_$1 := $(ASAN_OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(ASAN_APP_DIR)/$2$(EXE_EXTENSION): $$(ASAN_TEST_OBJ_$1) $(ASAN_APP_DIR)/$(ASAN_TARGET)
	@printf "\n### Linking ASan Test: $2 ###\n"
	@mkdir -p $$(@D)
	$(CXX) $(ASAN_CXXFLAGS) -o $$@ $$(ASAN_TEST_OBJ_$1) $(ASAN_LDFLAGS) $(ASAN_MODELLIBRARY) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS) $(PG_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call asan-test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

$(ASAN_APP_DIR)/libgdefcore-module-example.$(LIB_EXTENSION): tests/module_example.c \
		$(ASAN_APP_DIR)/$(ASAN_TARGET) $(ASAN_FLAGS_STAMP)
	@printf "\n### Linking ASan example module ###\n"
	@mkdir -p $(@D)
	$(CC) $(ASAN_CFLAGS) -shared $(INCLUDE) -o $@ $< $(ASAN_EXAMPLE_LINK) $(ASAN_LDFLAGS)

$(ASAN_APP_DIR)/testModule$(EXE_EXTENSION): \
		$(ASAN_APP_DIR)/libgdefcore-module-example.$(LIB_EXTENSION)

$(ASAN_APP_DIR)/libgdefcore-module-bank.$(LIB_EXTENSION): tests/module_bank.c \
		$(ASAN_APP_DIR)/$(ASAN_TARGET) $(ASAN_FLAGS_STAMP)
	@printf "\n### Linking ASan bank module ###\n"
	@mkdir -p $(@D)
	$(CC) $(ASAN_CFLAGS) -shared $(INCLUDE) -o $@ $< $(ASAN_EXAMPLE_LINK) $(ASAN_LDFLAGS) $(LTANG_LIBS)

$(ASAN_APP_DIR)/testTangtypes$(EXE_EXTENSION): \
		$(ASAN_APP_DIR)/libgdefcore-module-bank.$(LIB_EXTENSION)
$(ASAN_APP_DIR)/testInst$(EXE_EXTENSION): $(APP_DIR)/examples/effective-config$(EXE_EXTENSION)

ASAN_TEST_EXECUTABLES := $(addprefix $(ASAN_APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))

# The ASan+UBSan tree is built with its own flags (-O1 and the
# instrumentation), and with -Werror a warning that only those flags raise
# fails test-asan while `make test` passes; that went unseen until someone ran
# test-asan, because nothing else built the tree. So `make test` builds every
# ASan+UBSan test program, the sanitized library objects, the test objects and
# the links, without running them: running is test-asan's job. Linux only,
# where the sanitizer is part of the toolchain.
check-sanitizer-build: ## Fail if the ASan+UBSan test programs stop building
ifeq ($(OS_NAME), Linux)
check-sanitizer-build: $(ASAN_TEST_EXECUTABLES)
	@printf 'The ASan+UBSan test programs build.\n'
else
	@printf 'check-sanitizer-build: skipped (Linux only)\n'
endif

# ASan insists on being the first library loaded. A desktop session that sets
# LD_PRELOAD for its own reasons (libgtk3-nocsd, for instance) puts something
# ahead of it and every sanitized binary refuses to start, so put the runtime
# back in front rather than discarding whatever the user had set.
ASAN_RUNTIME := $(shell $(CC) -print-file-name=libasan.so 2>/dev/null)

test-asan: ## Build with ASan+UBSan and run the test suite
test-asan: $(ASAN_TEST_EXECUTABLES)
	@for test_exe in $(ASAN_TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		printf "\033[0;30;43m\n### Running %s (ASan+UBSan) ###\033[0m\n\n" "$$test_name"; \
		LD_PRELOAD="$(ASAN_RUNTIME)$${LD_PRELOAD:+:$$LD_PRELOAD}" \
		LD_LIBRARY_PATH="$(ASAN_APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE):$(DEP_LD_PATH)" \
			$$test_exe --gtest_brief=1 || exit 1; \
	done
	@printf "\033[0;32m\nASan+UBSan suite clean.\033[0m\n"

####################################################################
# Fuzzing (libFuzzer)
####################################################################
#
# The library is rebuilt with -fsanitize=fuzzer-no-link rather than linking the
# ordinary shared library. That matters: libFuzzer steers its mutations by the
# coverage it observes, and a harness linked against an uninstrumented library
# sees none of the parser's branches, which leaves it generating random input
# rather than exploring the format.
FUZZ_CC ?= clang
FUZZ_CXX ?= clang++
FUZZ_CC_OK := $(shell which $(FUZZ_CC) 2>/dev/null)
# -fstrict-aliasing is named here for the same reason it is named in CFLAGS,
# and it is a no-op today rather than a fix. This line does not read CFLAGS,
# so without it the fuzz tree's aliasing assumption would be whatever the
# fuzzing compiler happens to default to - and that default is not the same
# as gcc's. Measured, clang 19.1.7: the assumption is already on at -O1 and
# -O2 and off at -O0, where gcc has it off until -O2, so naming it changes
# none of the 9 fuzz objects. That zero is controlled: the same comparison on
# an aliasing-sensitive file at clang -O1 does produce different objects.
#
# It stays because the alternative is a tree whose codegen assumption is
# inherited from a compiler default, differs between the two compilers this
# Makefile can use, and is invisible on the command line. The warning half is
# deliberately absent: this line carries -w, so the fuzz tree reports nothing
# and is not a warning gate. Matching the assumption is the point; matching
# the diagnostics is not.
FUZZ_SAN := -fsanitize=address,$(UBSAN_CHECKS) -fno-omit-frame-pointer -g -O1 -fstrict-aliasing
FUZZ_LIB_FLAGS := $(FUZZ_SAN) -fsanitize=fuzzer-no-link
FUZZ_BIN_FLAGS := $(FUZZ_SAN) -fsanitize=fuzzer
FUZZ_DIR := $(BUILD_DIR)/fuzz
FUZZ_OBJ_DIR := $(FUZZ_DIR)/objects
FUZZ_FLAGS_STAMP := $(FUZZ_OBJ_DIR)/.flags
FUZZ_APP_DIR := $(FUZZ_DIR)/apps
FUZZ_OBJECTS := $(patsubst src/%.c,$(FUZZ_OBJ_DIR)/%.o,$(SOURCES))
FUZZ_CORPUS := tests/fuzz/corpus

# A smoke-test length by default; for a real campaign: make fuzz FUZZ_TIME=3600
FUZZ_TIME ?= 60

$(FUZZ_OBJ_DIR)/%.o: src/%.c $(FUZZ_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	@$(FUZZ_CC) $(FUZZ_LIB_FLAGS) -std=c17 -w $(INCLUDE) -c $< -o $@

# $1 = harness basename (fuzz_obj), $2 = target suffix (obj)
define fuzz-rule
fuzz-$2: ## Build the $2 fuzz harness (requires clang)
fuzz-$2: $$(FUZZ_APP_DIR)/$1

$$(FUZZ_APP_DIR)/$1: tests/fuzz/$1.cpp $$(FUZZ_OBJECTS) $$(FUZZ_FLAGS_STAMP)
	@if [ -z "$$(FUZZ_CC_OK)" ]; then \
		echo "fuzzing requires $$(FUZZ_CXX); install clang or set FUZZ_CC/FUZZ_CXX"; \
		exit 1; \
	fi
	@mkdir -p $$(@D) $$(FUZZ_CORPUS)/$2
	@printf "\n### Building fuzz harness: $1 ###\n"
	$$(FUZZ_CXX) $$(FUZZ_BIN_FLAGS) -std=c++20 -w $$(INCLUDE) \
		-o $$@ $$< $$(FUZZ_OBJECTS) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS)

fuzz-run-$2: ## Run the $2 fuzzer for $$(FUZZ_TIME) seconds
fuzz-run-$2: $$(FUZZ_APP_DIR)/$1
	@mkdir -p $$(FUZZ_CORPUS)/$2
	@printf "\n### Fuzzing $2 for $$(FUZZ_TIME)s ###\n"
	@LD_LIBRARY_PATH="$(FUZZ_APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE):$(DEP_LD_PATH)" $$(FUZZ_APP_DIR)/$1 $$(FUZZ_CORPUS)/$2 \
		-max_total_time=$$(FUZZ_TIME) -print_final_stats=1
endef

$(eval $(call fuzz-rule,fuzz_changeset,changeset))
$(eval $(call fuzz-rule,fuzz_obj,obj))
$(eval $(call fuzz-rule,fuzz_mtl,mtl))
$(eval $(call fuzz-rule,fuzz_stl,stl))
$(eval $(call fuzz-rule,fuzz_off,off))

fuzz: ## Build and run every fuzzer for $(FUZZ_TIME) seconds each
fuzz: fuzz-run-obj fuzz-run-mtl fuzz-run-stl fuzz-run-off

fuzz-clean: ## Remove the fuzz build (keeps the corpus)
	-@rm -rf $(FUZZ_DIR)

####################################################################
# Install / uninstall
####################################################################

# Where the loader configuration fragment is written. Kept overridable so a
# staged or user-prefix install has somewhere to write it.
LDCONF_INSTALL_PATH ?= /etc/ld.so.conf.d

# What goes in the .pc Requires: field. Built from the same variables the
# compile uses, so a dependency on another branch cannot be named one way for
# the build and another way for consumers.
PC_REQUIRES := $(CUTIL_PC),$(STOR_PC),$(SEC_PC),$(TEXT_PC),$(REGEX_PC),$(LTANG_PC),$(ARC_PC)

# Where this project's own .pc file is installed.
PKGCONFIG_INSTALL_PATH ?= $(PC_INSTALL_PATH)


install: ## Install the library globally, requires sudo
# Depends on all: install used to copy whatever happened to be in the build
# directory, so it could install a stale artifact or fail outright on a clean
# tree.
install: all $(APP_DIR)/examples/effective-config$(EXE_EXTENSION)
	# Installing the shared library.
	@mkdir -p $(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Linux)
	@cp $(APP_DIR)/$(TARGET) $(LIB_INSTALL_PATH)/$(SUITE)/
	@ln -f -s $(TARGET) $(LIB_INSTALL_PATH)/$(SUITE)/$(SO_NAME)
	@ln -f -s $(SO_NAME) $(LIB_INSTALL_PATH)/$(SUITE)/$(BASE_NAME)
	# Installing the ld configuration file.
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then mkdir -p $(LDCONF_INSTALL_PATH); fi
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then echo "$(LIB_INSTALL_PATH)/$(SUITE)" > $(LDCONF_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).conf; fi
endif
ifeq ($(OS_NAME), Windows)
# The .dll goes in bin/, where the loader finds it once that directory is on
# PATH - Windows has no rpath. The import library goes where the .pc's -L
# points, lib/$(SUITE)/, as the .so does on Linux; in lib/ no -L named it.
	@mkdir -p $(BIN_INSTALL_PATH) $(LIB_INSTALL_PATH)/$(SUITE)
	@cp $(APP_DIR)/$(TARGET).a $(LIB_INSTALL_PATH)/$(SUITE)/
	@cp $(APP_DIR)/$(TARGET) $(BIN_INSTALL_PATH)/
endif
	# Installing the headers.
	# Removed first: this directory is owned entirely by this project and
	# branch, and copying over the top of it would leave headers behind that
	# have since been renamed or deleted.
	@rm -rf $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@mkdir -p $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@if [ -d include/ghoti.io ]; then \
		cp -r include/ghoti.io $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)/ ; \
	fi
	@if [ -d $(GEN_DIR)/ghoti.io ]; then \
		cp -r $(GEN_DIR)/ghoti.io $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)/ ; \
	fi
	# Installing the pkg-config files.
	@mkdir -p $(PKGCONFIG_INSTALL_PATH)
	@cat pkgconfig/$(SUITE)-$(PROJECT).pc | sed 's/(SUITE)/$(SUITE)/g; s/(PROJECT)/$(PROJECT)/g; s/(BRANCH)/$(BRANCH)/g; s/(VERSION)/$(VERSION)/g; s|(PC_LIB_DIR)|$(PC_LIB_DIR)|g; s|(PC_INCLUDE_DIR)|$(PC_INCLUDE_DIR)|g; s|(REQUIRES)|$(PC_REQUIRES)|g' > $(PKGCONFIG_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).pc
ifeq ($(OS_NAME), Linux)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then ldconfig >> /dev/null 2>&1; fi
endif
	@if [ -n "$(BIN_INSTALL_PATH)" ]; then mkdir -p $(BIN_INSTALL_PATH) && cp $(APP_DIR)/examples/effective-config$(EXE_EXTENSION) $(BIN_INSTALL_PATH)/effective-config$(EXE_EXTENSION); fi
	@echo "Ghoti.io $(PROJECT)$(BRANCH) installed"

uninstall: ## Delete the globally-installed files.  Requires sudo.
ifeq ($(OS_NAME), Linux)
	@rm -f $(LIB_INSTALL_PATH)/$(SUITE)/$(BASE_NAME)*
	@rm -f $(LDCONF_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).conf
endif
ifeq ($(OS_NAME), Windows)
	@rm -f $(LIB_INSTALL_PATH)/$(SUITE)/$(TARGET).a
	@rm -f $(BIN_INSTALL_PATH)/$(TARGET)
endif
	@rm -rf $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@if [ -n "$(BIN_INSTALL_PATH)" ]; then rm -f $(BIN_INSTALL_PATH)/effective-config$(EXE_EXTENSION); fi
	@rm -f $(PKGCONFIG_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).pc
	@rmdir --ignore-fail-on-non-empty $(INCLUDE_INSTALL_PATH)/$(SUITE)
	@rmdir --ignore-fail-on-non-empty $(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Linux)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then ldconfig >> /dev/null 2>&1; fi
endif
	@echo "Ghoti.io $(PROJECT)$(BRANCH) has been uninstalled"

debug: ## Build the project in DEBUG mode
	make all BUILD=debug

install-debug: ## Install the DEBUG library globally, requires sudo
	make install BUILD=debug

uninstall-debug: ## Delete the DEBUG globally-installed files.  Requires sudo.
	make uninstall BUILD=debug

test-debug: ## Make and run the Unit tests in DEBUG mode
	make test BUILD=debug

test-valgrind-debug: ## Run all tests under valgrind in DEBUG mode (Linux only)
	make test-valgrind BUILD=debug

watch-debug: ## Watch the file directory for changes and compile the target in DEBUG mode
	make watch BUILD=debug

test-watch-debug: ## Watch the file directory for changes and run the unit tests in DEBUG mode
	make test-watch BUILD=debug

docs: ## Generate the documentation in the ./docs subdirectory
	doxygen

docs-pdf: docs ## Generate the documentation as a pdf, at ./docs/(SUITE)-(PROJECT)(BRANCH).pdf
	cd ./docs/latex/ && make
	mv -f ./docs/latex/refman.pdf ./docs/$(SUITE)-$(PROJECT)$(BRANCH)-docs.pdf

cloc: ## Count the lines of code used in the project
	cloc src include tests Makefile

coverage: ## Build instrumented, run the tests, and report line coverage
# The instrumented build has a tree of its own, the way the sanitizer builds
# do, and that is the whole of the safety here. It used to share the ordinary
# object tree and clean before and after, which works right up until somebody
# runs the instrumented build by hand instead of through this target.
#
# What happens then is worth spelling out, because the obvious check says the
# tree is fine. The --coverage objects stay behind carrying undefined
# __gcov_* references, but the .so built alongside them was linked WITH
# --coverage, so it resolves them and `nm -D --undefined-only` reports it
# clean. Nothing looks wrong. The contamination is latent in the objects: a
# later plain `make` finds them newer than their sources, does not rebuild
# them, and the first time it has any reason to RELINK it produces a .so with
# three undefined gcov symbols. An install puts that in the prefix, and every
# downstream library fails to link.
#
# That happened. It broke a shared install prefix and was
# found by a dependent library failing to link, not by anything here - measured
# afterwards: instrumented object 3 gcov refs, the .so beside it 0, the same
# .so after a relink 3.
#
# So this is no longer a rule to remember. The release tree is not touched at
# all, there is nothing to clean up afterwards, and the hand-rolled shortcut
# that caused it - wanting the .gcov files, which this target used to destroy
# on its way out - no longer needs taking.
#
# The .gcda counters are removed first rather than the objects: gcov merges
# profiles across runs, so a stale one from a previous source revision reports
# against lines that have moved. The objects themselves are make's business.
	@rm -rf $(COV_BUILD_DIR)/objects/*.gcda \
		$(COV_BUILD_DIR)/objects/*/*.gcda 2> /dev/null || true
# check-symbols is cleared because --coverage links the gcov runtime, which
# exports mangle_path. That gate is right to reject the symbol in a shipping
# build and wrong to reject it here. check-mtl-survey does not link the
# library, so it stays.
	@status=0; \
	$(MAKE) --no-print-directory test TEST_GATES= \
		BUILD_DIR=$(COV_BUILD_DIR) \
		EXTRA_CFLAGS="--coverage -O0" \
		EXTRA_LDFLAGS="--coverage" > /dev/null || status=$$?; \
	if [ $$status -eq 0 ]; then \
		tools/coverage.sh $(COV_BUILD_DIR)/objects || status=$$?; \
	else \
		printf "coverage: the instrumented test run failed; no report\n" >&2; \
	fi; \
	exit $$status

clean: ## Remove all contents of the build directories.
	-@rm -rvf $(COV_BUILD_DIR)
	-@rm -rvf $(OBJ_DIR)/*
	-@rm -rvf $(APP_DIR)/*
	-@rm -rvf $(GEN_DIR)/*
	-@rm -rvf $(ASAN_BUILD_DIR)

####################################################################
# Oracles
#
# Blender, f3d, FreeCAD and OpenSCAD live in one image, pinned in
# tools/oracle/containers/IMAGES.
# Not in TEST_GATES: `make test` must stay green on a machine with no engine.
# oracle-version fails closed when it is asked and the image is absent, which
# is the difference between a gate that did not run and a gate that passed.
####################################################################

ORACLE := tools/oracle
ORACLE_RUN := python3 $(ORACLE)/oracle_run.py
ORACLE_IMAGE := localhost/ghoti-model-oracle-readers:4.3.2-3.1.0-1.0.0-2021.01

oracle-build: ## Build the pinned Blender, f3d, FreeCAD and OpenSCAD image
	docker build -t $(ORACLE_IMAGE) \
		-f $(ORACLE)/containers/readers/Containerfile \
		$(ORACLE)/containers/readers

oracle-version: ## Print which references would answer, and fail if none would
	@GHOTI_ORACLE_REQUIRED=1 $(ORACLE_RUN) blender,f3d,freecad,openscad -- true

help: ## Display this help
	@grep -E '^[ a-zA-Z_-]+:.*?## .*$$' Makefile | sort | sed 's/\\([^:]*\\):.*## \\(.*\\)/\\1:\\2/' | awk -F: '{printf "%-20s %s\n", $$1, $$2}' | sed "s/(SUITE)/$(SUITE)/g; s/(PROJECT)/$(PROJECT)/g; s/(BRANCH)/$(BRANCH)/g"


####################################################################
# Flag stamps
####################################################################
# Each build tree carries the flag string it was built with. The stamp is
# rewritten only when that string differs -- written to a scratch file,
# compared, moved into place only on a difference -- so its mtime moves on a
# flag change and on nothing else. The object rules above depend on it.
#
# This replaces listing `Makefile` as a prerequisite, which was too broad (a
# comment-only edit recompiled everything) and too narrow (a command-line
# override such as `make EXTRA_CFLAGS=-O2` changes no file's mtime and so was
# invisible).
#
# These rules sit at the end of the file for two reasons. A rule's target
# expands when make reads the line, so a stamp rule above its own OBJ_DIR
# definition has an empty target: not an error, just a rule that silently does
# not exist. And the first target in a makefile is the default goal, so a stamp
# rule above `all:` makes a bare `make` build the stamp and nothing else.
# Each stamp must record the variables its own recipes expand, not the ones
# they are derived from. The release stamp recorded $(CFLAGS) while the
# library objects compile with $(LIB_CFLAGS); changing a flag that lives only
# in LIB_CFLAGS -- -fvisibility=hidden, -DGDEFCORE_BUILD -- moved no recorded
# string and rebuilt nothing. Measured before the fix: 0 compiles, where
# naming Makefile as a prerequisite had rebuilt all 10. That is strictly
# worse than having no stamp, because a rebuild that does not happen looks
# exactly like a build that was already current.
#
# The compiler belongs in the string too. `make CC=clang` is a command-line
# override that changes every object and no file's mtime, which is precisely
# the case these stamps exist for.
#
# The check is mechanical, and check-lists.py runs it: for each rule guarded
# by a stamp, every $(VAR) its recipe expands must appear in that stamp.
.PHONY: force-flags

$(FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(LIB_CFLAGS) $(CFLAGS) $(CXXFLAGS) $(LDFLAGS) $(INCLUDE) $(TEST_DATA) $(MODELLIBRARY) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS) $(PG_LIBS) $(TESTFLAGS) $(TEST_COMPILE_FLAGS) $(TEST_LDFLAGS) $(OS_SPECIFIC_LIBRARY_NAME_FLAG) $(EXAMPLE_RPATH)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

# What names this tree's own directory: the example module's link line and the
# two paths compiled into test_module.o and test_inst.o. Apart from the main
# stamp so that a copy of the tree (a plant) rebuilds these and not the rest.
$(EXAMPLE_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(EXAMPLE_LINK) $(MODULE_EXAMPLE_DEF) $(MODULE_BANK_DEF) $(EFFECTIVE_DEF)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

$(ASAN_FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(ASAN_CFLAGS) $(ASAN_CXXFLAGS) $(ASAN_LDFLAGS) $(INCLUDE) $(TEST_DATA) $(ASAN_MODELLIBRARY) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS) $(PG_LIBS) $(TESTFLAGS) $(TEST_COMPILE_FLAGS) $(ASAN_EXAMPLE_LINK) $(ASAN_MODULE_EXAMPLE_DEF) $(ASAN_MODULE_BANK_DEF) $(EFFECTIVE_DEF)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

$(FUZZ_FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(FUZZ_CC) $(FUZZ_CXX) $(FUZZ_SAN) $(FUZZ_LIB_FLAGS) $(FUZZ_BIN_FLAGS) $(INCLUDE) $(STOR_LIBS) $(CUTIL_LIBS) $(SEC_LIBS) $(TEXT_LIBS) $(REGEX_LIBS) $(LTANG_LIBS) $(ARC_LIBS) $(MEM_LIBS) $(SQL_LIBS)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

.PHONY: check-seams check-prefix check-labels check-noveto check-access check-account check-inst check-subject check-keystore check-keystores check-form check-render check-erasure check-oracle check-readpaths check-routes check-tenant check-renderkey check-wait check-contexts check-bus check-defects check-safeout check-templates check-tpermission check-menu check-menuedit check-layout check-assets check-region check-tangtypes check-structure check-layoutedit check-view check-upload check-settings check-message check-manifest check-conditions check-grants check-admin check-can check-revisions check-paths check-listplan check-relations check-groups check-personal check-callbacks check-suspend check-sweep check-restore check-migration check-scale check-model check-sizes
check-seams: ## Fail if a subsystem includes another's private header
	@tools/check-seams.sh .
check-prefix: ## Fail if a derived Defiant prefix collides or a dependency is out of order
	@tools/check-prefix.sh $(LIBRARIES_TXT)
check-labels: ## Fail if a public header lacks @stability free
	@tools/check-labels.sh .
check-noveto: ## Fail if the template veto, or the per-kind edit permission, is named anywhere; with a plant
	@tools/check-noveto.sh .
check-access: $(APP_DIR)/testAccess$(EXE_EXTENSION) ## The access-filter gates, each with a plant
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/check-access.sh "$(APP_DIR)/testAccess$(EXE_EXTENSION)"
check-account: $(APP_DIR)/testAccount$(EXE_EXTENSION) ## The session-revocation gate, with a plant
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/check-account.sh "$(APP_DIR)/testAccount$(EXE_EXTENSION)"
check-inst: $(APP_DIR)/testInst$(EXE_EXTENSION) ## The cross-tenant gate, with a plant
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/check-inst.sh "$(APP_DIR)/testInst$(EXE_EXTENSION)"
check-erasure: $(APP_DIR)/testErasure$(EXE_EXTENSION) ## The erasure sweep and the key-in-a-snapshot gate, each with plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-erasure.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-oracle: ## The oracle sweep: hidden and missing entities answer alike, with real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-oracle.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-readpaths: ## Every read path as a principal with no grants; a trapping access-relevant alter; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-readpaths.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-routes: $(APP_DIR)/testRoutes$(EXE_EXTENSION) ## Route patterns: captures, permission with values, default tabs; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-routes.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-tenant: ## Two tenants interleaved through every route and View; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-tenant.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-renderkey: ## Two principals of one role, own output differs, render keys differ; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-renderkey.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-wait: $(APP_DIR)/testMatrix$(EXE_EXTENSION) ## Transaction wait: a wait that keeps its write is caught
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-wait.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-contexts: $(APP_DIR)/testContexts$(EXE_EXTENSION) ## Contexts under fibers, with plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-contexts.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-bus: $(APP_DIR)/testBus$(EXE_EXTENSION) ## Bus as accelerator, with plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-bus.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-defects: $(APP_DIR)/$(TARGET) ## Real-source plants under the revocation and form gates
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-defects.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-safeout: $(APP_DIR)/testSafeout$(EXE_EXTENSION) ## Bound values inert by default, url(), the region paste; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-safeout.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-templates: $(APP_DIR)/testTemplates$(EXE_EXTENSION) ## Template kinds, contracts, validation, lazy contributions; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-templates.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-menu: $(APP_DIR)/testMenu$(EXE_EXTENSION) ## Menus, tabs and breadcrumbs: visibility is the route's own check, an override stores only what changed; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-menu.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-assets: $(APP_DIR)/testAssets$(EXE_EXTENSION) ## Files a module ships: type from kind, names, hash, limits, only while enabled; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-assets.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-region: $(APP_DIR)/testRegion$(EXE_EXTENSION) ## Region descriptors and a layout's Not placed list: the three tiers, the permission, the vet; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-region.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-tangtypes: $(APP_DIR)/testTangtypes$(EXE_EXTENSION) ## A module's Tang types: rendered in both tiers, refused by name at enable, found only from a render, value variables; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-tangtypes.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-upload: $(APP_DIR)/testUpload$(EXE_EXTENSION) ## Staged files: policy before storage, expiry, promotion by a derived count, sweep, shared blobs, access to the bytes; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-upload.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-view: $(APP_DIR)/testView$(EXE_EXTENSION) ## Views as data: a stored list with a condition tree, arguments, columns and formatters, run through the access filter; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-view.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-structure: $(APP_DIR)/testStructure$(EXE_EXTENSION) ## A page template's structure: the document's rules, deterministic output, one changeset, custom templates; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-structure.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-layoutedit: $(APP_DIR)/testLayoutedit$(EXE_EXTENSION) ## Editing a layout one placement at a time: each action, the stale refusal, the sentences; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-layoutedit.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-layout: $(APP_DIR)/testLayout$(EXE_EXTENSION) ## Widget types and layouts chosen through the route trie: unknown regions refused, one order, hooks deny nothing; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-layout.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-settings: $(APP_DIR)/testSettings$(EXE_EXTENSION) ## Settings: nothing stored when unchanged, one permission for a group, a stale form refused, local values outside the tenant's rows, export and import; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-settings.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-menuedit: $(APP_DIR)/testMenuedit$(EXE_EXTENSION) ## Editing menus: one changeset, an override by machine name, stale and cycle refused, undo; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-menuedit.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-message: $(APP_DIR)/testMessage$(EXE_EXTENSION) ## Messages: shown once, to the session they were left and no other, escaped, expiring, sealed; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-message.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-tpermission: $(APP_DIR)/testTpermission$(EXE_EXTENSION) ## Who may edit a template (one permission, conditions on kind and classification), the sample render and the shared cache; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-tpermission.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-subject: $(APP_DIR)/testSubject$(EXE_EXTENSION) ## Erasure survives restore, with a plant
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/check-subject.sh "$(APP_DIR)/testSubject$(EXE_EXTENSION)"
check-keystore: $(APP_DIR)/testSubject$(EXE_EXTENSION) ## Keys and the ledger only in the key store, the erasure order, the backup pair; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-keystore.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
# The subject suite and the erasure sweep on the SQLite key store (`make test`
# runs both on the memory one). The Postgres arm needs a server, so it is a
# target of its own, run in defiant-storage-postgres's derived image through
# that library's tools/pg-test.sh; here it is reported as skipped, never as
# passed.
check-keystores: $(APP_DIR)/testSubject$(EXE_EXTENSION) $(APP_DIR)/testErasure$(EXE_EXTENSION) ## The subject suite and the erasure sweep with the key store on SQLite
	@GDEFCORE_TEST_KEYSTORE=sqlite LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testSubject$(EXE_EXTENSION) --gtest_brief=1
	@GDEFCORE_TEST_KEYSTORE=sqlite LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testErasure$(EXE_EXTENSION) --gtest_brief=1
	@printf '%s\n' "check-keystores: SKIPPED: postgres: the Postgres key store arm is make test-keystore-postgres, in defiant-storage-postgres's image through its tools/pg-test.sh"
.PHONY: test-keystore-postgres
test-keystore-postgres: $(APP_DIR)/testSubject$(EXE_EXTENSION) $(APP_DIR)/testErasure$(EXE_EXTENSION) ## The subject suite and the erasure sweep with the key store on Postgres (a server: defiant-storage-postgres's tools/pg-test.sh)
ifeq ($(strip $(PG_LIBS)),)
	@printf '%s\n' "test-keystore-postgres: ghoti.io-defiant-storage-postgres was not found by pkg-config. It builds only in its derived image (ghoti-build:gcc16 plus libpq-dev, from defiant-storage-postgres's Containerfile): install it into PREFIX there and run this target through that library's tools/pg-test.sh." >&2; exit 1
else
	@GDEFCORE_TEST_KEYSTORE=postgres LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testSubject$(EXE_EXTENSION) --gtest_brief=1
	@GDEFCORE_TEST_KEYSTORE=postgres LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testErasure$(EXE_EXTENSION) --gtest_brief=1
endif
# The compiled list on Postgres (story S6b): the A2 list suite, both sweeps
# included, with every site's store on the Postgres entity port. A server
# again, so the same derived image and tools/pg-test.sh as above.
.PHONY: test-listplan-postgres
test-listplan-postgres: $(APP_DIR)/testListplan$(EXE_EXTENSION) ## The list suite and its sweeps with the store on Postgres (a server: defiant-storage-postgres's tools/pg-test.sh)
ifeq ($(strip $(PG_LIBS)),)
	@printf '%s\n' "test-listplan-postgres: ghoti.io-defiant-storage-postgres was not found by pkg-config. It builds only in its derived image (ghoti-build:gcc16 plus libpq-dev, from defiant-storage-postgres's Containerfile): install it into PREFIX there and run this target through that library's tools/pg-test.sh." >&2; exit 1
else
	@GDEFCORE_TEST_LISTPLAN=postgres LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testListplan$(EXE_EXTENSION) --gtest_brief=1
endif
# The scale test on Postgres (story S10, CAP-S7): list, count and create at
# 10,000 entities against 1,000, by the rows the server's plans read, then the
# dropped-index plant seen red there (tools/check-scale.sh). A server again.
.PHONY: test-scale-postgres
test-scale-postgres: $(APP_DIR)/testScale$(EXE_EXTENSION) ## The scale test and its plant with the store on Postgres (a server: defiant-storage-postgres's tools/pg-test.sh)
ifeq ($(strip $(PG_LIBS)),)
	@printf '%s\n' "test-scale-postgres: ghoti.io-defiant-storage-postgres was not found by pkg-config. It builds only in its derived image (ghoti-build:gcc16 plus libpq-dev, from defiant-storage-postgres's Containerfile): install it into PREFIX there and run this target through that library's tools/pg-test.sh." >&2; exit 1
else
	@GDEFCORE_TEST_SCALE=postgres LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testScale$(EXE_EXTENSION) --gtest_brief=1 --gtest_filter='ScalePostgres.*'
	@GDEFCORE_TEST_SCALE=postgres GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-scale.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
endif
# The purchase-order fixture through core on Postgres (story S10, CAP-S3):
# the GroupsPo and GroupsRender suites with the store on Postgres, then the
# purchase order's plants seen red there (tools/check-groups.sh). A server
# again.
.PHONY: test-groups-postgres
test-groups-postgres: $(APP_DIR)/testGroups$(EXE_EXTENSION) ## The purchase order through core and its plants with the store on Postgres (a server: defiant-storage-postgres's tools/pg-test.sh)
ifeq ($(strip $(PG_LIBS)),)
	@printf '%s\n' "test-groups-postgres: ghoti.io-defiant-storage-postgres was not found by pkg-config. It builds only in its derived image (ghoti-build:gcc16 plus libpq-dev, from defiant-storage-postgres's Containerfile): install it into PREFIX there and run this target through that library's tools/pg-test.sh." >&2; exit 1
else
	@GDEFCORE_TEST_GROUPS=postgres LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testGroups$(EXE_EXTENSION) --gtest_brief=1 --gtest_filter='GroupsPoPostgres.*:GroupsRenderPostgres.*'
	@GDEFCORE_TEST_GROUPS=postgres GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-groups.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
endif
# The restore through core on Postgres (story S8): a tenant taken on memory
# restored into the Postgres entity port. A server again, so the same derived
# image and tools/pg-test.sh as above.
.PHONY: test-restore-postgres
test-restore-postgres: $(APP_DIR)/testRestore$(EXE_EXTENSION) ## The restore through core into Postgres (a server: defiant-storage-postgres's tools/pg-test.sh)
ifeq ($(strip $(PG_LIBS)),)
	@printf '%s\n' "test-restore-postgres: ghoti.io-defiant-storage-postgres was not found by pkg-config. It builds only in its derived image (ghoti-build:gcc16 plus libpq-dev, from defiant-storage-postgres's Containerfile): install it into PREFIX there and run this target through that library's tools/pg-test.sh." >&2; exit 1
else
	@GDEFCORE_TEST_RESTORE=postgres LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(APP_DIR)/testRestore$(EXE_EXTENSION) --gtest_brief=1
endif
# Every struct that begins with a size member is in tests/size_structs.h and
# run by its home test; nothing in src/ reads one by a prefix of its size. The
# script is defiant-storage's, installed with its conformance suites, and
# plants each defect it looks for.
check-sizes: ## Every size-member struct is listed and probed, no size prefix is read in src; real-source plants
	@$(STOR_CONFORMANCE)/check-size-structs.sh . tests/size_structs.h

check-form: $(APP_DIR)/testForm$(EXE_EXTENSION) ## A signed submit stores a draft, with a plant
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/check-form.sh "$(APP_DIR)/testForm$(EXE_EXTENSION)"
check-render: $(APP_DIR)/testRender$(EXE_EXTENSION) ## A tiny scope returns a prefix, with a plant
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/check-render.sh "$(APP_DIR)/testRender$(EXE_EXTENSION)"
check-manifest: $(APP_DIR)/testModule$(EXE_EXTENSION) ## Manifest tables: routes, links, settings, variables, enable order; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-manifest.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-conditions: $(APP_DIR)/testCondition$(EXE_EXTENSION) ## Conditions as data: the language, the evaluator, grants that carry one; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-conditions.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-grants: $(APP_DIR)/testGrants$(EXE_EXTENSION) $(APP_DIR)/testOracle$(EXE_EXTENSION) ## Grants under conditions, module grants, the matrix and its ratings; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-grants.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-admin: $(APP_DIR)/testAdmin$(EXE_EXTENSION) ## The admin area's permissions, the first administrator's grants and the matrix; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-admin.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-can: $(APP_DIR)/testCan$(EXE_EXTENSION) $(APP_DIR)/testOracle$(EXE_EXTENSION) ## One can(), memoized, shared by the write, the route, the tab and the editor; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-can.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-revisions: $(APP_DIR)/testRevisions$(EXE_EXTENSION) ## The entity record: published flag, active revision, version, creator; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-revisions.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-paths: $(APP_DIR)/testEntrypaths$(EXE_EXTENSION) ## The entry paths: protection on the path, conditions on the stored entity; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-paths.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-listplan: $(APP_DIR)/testListplan$(EXE_EXTENSION) ## The compiled list equals the evaluated list; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-listplan.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-relations: $(APP_DIR)/testRelations$(EXE_EXTENSION) ## Relations declared by modules, read as the system; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-relations.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)

check-groups: $(APP_DIR)/testGroups$(EXE_EXTENSION) ## Nested groups, multiples and order (story S6d); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-groups.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-personal: $(APP_DIR)/testPersonal$(EXE_EXTENSION) ## Personal data names its subject and decrypts in the read path (story S7); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-personal.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-callbacks: $(APP_DIR)/testCallbacks$(EXE_EXTENSION) ## Access callbacks: field and operation scope, fail closed, batched, cacheable, governed fields, the locked indicator (story A6); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-callbacks.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-suspend: $(APP_DIR)/testSuspend$(EXE_EXTENSION) ## Suspended grants, the union of the sources and the source named in a decision (story A7); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-suspend.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-sweep: $(APP_DIR)/testSweep$(EXE_EXTENSION) ## The conditional access sweep: a gated canary across every derived output, before and after each change of condition (story A7); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-sweep.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-restore: $(APP_DIR)/testRestore$(EXE_EXTENSION) $(APP_DIR)/testPersonal$(EXE_EXTENSION) ## A backup pair restored through core in AD-23's order, across backends (story S8); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-restore.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-migration: $(APP_DIR)/testRestore$(EXE_EXTENSION) ## Every write carries its component's schema version; a restore and a live upgrade migrate by the same steps (story S11); real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-migration.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-scale: $(APP_DIR)/testScale$(EXE_EXTENSION) ## List, count and create at 10,000 entities on SQLite cost what they did at 1,000 (CAP-S7); real-source plant
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-scale.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
check-model: $(APP_DIR)/testModel$(EXE_EXTENSION) ## The access model is read once per config epoch and never used for another epoch, catalog or principal; real-source plants
	@GHOTI_PLANT_LIB=$(PLANT_LIB) tools/check-model.sh "$(MAKE)" "$(BUILD_DIR)" $(if $(PREFIX),PREFIX=$(PREFIX)) $(PLANT_PATHS)
