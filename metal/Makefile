# NamiOS Adreno Metal driver (metal/): core library and host tests.
#
#   make test            build and run the tests on this machine (macOS or Linux, any C++17 compiler), against the
#                        fake GPU (include/hakios-metal/fake_gpu.hpp), which runs the command streams it is given
#   make tsan            the same under ThreadSanitizer (out/host-thread/)
#   make asan            the same under AddressSanitizer (out/host-address/)
#   make clean

CXX       ?= c++
CXXFLAGS  ?= -O2 -g
# `override`: a CXXFLAGS given on the command line replaces the variable, and the flags below used to go with it
# (make test CXXFLAGS=-O1 then found no headers)
override CXXFLAGS += -std=c++17 -Wall -Wextra -Werror -Iinclude
SAN       ?=
ifneq ($(SAN),)
override CXXFLAGS += -fsanitize=$(SAN) -fno-omit-frame-pointer
endif
HOSTOUT   = out/host$(if $(SAN),-$(SAN))
.DEFAULT_GOAL := test

# The host tools that make shader kernels into fixtures (tools/kernels.mk), and the link of Mesa's compiler libraries
# (tools/compiler.mk). `make test MESA=1` puts the compiler into the test binary (against MESA_SRC/MESA_BUILD, a Mesa
# host build with hakios's AIR front end in it) and compiler_test compares it with the fixture; without MESA=1 the
# tests build on any C++17 and compileAir() is a refusal by name. Included here, before the rules, so that HOSTOUT and
# the flags are settled when the rules are read.
# the hakios tree (HAKIOS=), named before the fragments: compiler.mk reads the iOS Mesa build's -D set from
# $(HAKIOS)/xnu-deps/build/mesa at parse time, which an unset HAKIOS would turn into a silent empty set
# (in the kernel's tree, hakios-metal/: that tree; beside it, HAKIOS= or the workspace of old)
HAKIOS    ?= $(if $(wildcard ../xnu/apply.sh),..,../workspace)
# (redfin: both fragments only where a Mesa build is there, or MESA= asks: their fixture rules would otherwise send a
# plain `make test` after ir3_compiler whenever a checkout leaves a fixture older than its .ll)
ifneq ($(strip $(MESA))$(wildcard $(abspath $(HAKIOS))/xnu-deps/build/mesa-host/build/build.ninja),)
-include tools/kernels.mk
-include tools/compiler.mk
endif
ifneq ($(strip $(MESA)),)
override CXXFLAGS += -DHAKIOS_METAL_MESA $(HAKIOS_METAL_MESA_CXXFLAGS)
HOSTLIBS  += $(HAKIOS_METAL_MESA_LIBS)
HOSTOUT   = out/host-mesa$(if $(SAN),-$(SAN))
endif
# the SDK as hakios lays it out: theos, or on macOS xnu-deps/theos-mac
SDK       ?= $(abspath $(firstword $(wildcard $(THEOS)/sdks/iPhoneOS16.5.sdk $(HAKIOS)/xnu-deps/theos-mac/sdks/iPhoneOS16.5.sdk $(HOME)/theos/sdks/iPhoneOS16.5.sdk)))
ifeq ($(shell uname),Darwin)
IOS_CXX   ?= xcrun clang++ -arch arm64 -isysroot $(SDK) -miphoneos-version-min=16.0
IOS_AR    ?= ar rcs
else
# On Linux the cross compiler is hakios's wrapper around clang and the cctools linker (xnu-deps/host/bin, laid out by
# xnu-deps/setup.sh), and the archive must be in the form Apple's ld reads: with GNU ar's symbol table the probe failed
# to link against every symbol of the library.
IOS_CXX   ?= $(abspath $(HAKIOS))/xnu-deps/host/bin/xnu-clang++ -arch arm64 -isysroot $(SDK) -miphoneos-version-min=16.0
IOS_AR    ?= llvm-ar --format=darwin rcs
endif

CORE      = core/pm4.cpp core/gpu.cpp core/command.cpp core/compute.cpp core/texture.cpp core/texture_codecs.cpp core/render_encode.cpp core/render.cpp core/reuse.cpp core/link.cpp core/compiler_cache.cpp core/compiler.cpp core/metallib.cpp core/framecap.cpp core/c_api_resources.cpp core/c_api.cpp
HOST      = $(CORE) core/fake_gpu.cpp
TESTS     = $(wildcard tests/*_test.cpp) tests/main.cpp

.PHONY: test tsan asan clean sweep drawbench

# (and the front end's archive: a test binary linked before the front end changed passed or failed for the old one)
$(HOSTOUT)/tests: $(HOST) $(TESTS) $(wildcard include/hakios-metal/*.hpp) $(wildcard tests/fixtures/*.hpp) tests/test.hpp \
		$(if $(strip $(MESA)),$(MESA_BUILD)/src/compiler/air/libair.a)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -pthread -o $@ $(HOST) $(TESTS) $(HOSTLIBS)

# the metallib sweep (tools/sweep.cpp): every function of the libraries given through the compiler, the refusals counted;
# `make sweep MESA=1` builds $(HOSTOUT)/sweep, then run it on the libraries where they lie
$(HOSTOUT)/sweep: tools/sweep.cpp $(HOST) $(wildcard include/hakios-metal/*.hpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -pthread -o $@ tools/sweep.cpp $(HOST) $(HOSTLIBS)

sweep: $(HOSTOUT)/sweep

# (redfin hm-perf) the draw path's CPU on a CoreAnimation-shaped frame (tools/drawbench.cpp; not a test)
$(HOSTOUT)/drawbench: tools/drawbench.cpp $(HOST) $(wildcard include/hakios-metal/*.hpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -pthread -o $@ tools/drawbench.cpp $(HOST) $(HOSTLIBS)

drawbench: $(HOSTOUT)/drawbench

# (redfin hm-cache) the stage cache's host tool (tools/hm-seed.cpp): `make MESA=1 out/host-mesa/hm-seed`, with
# CXXFLAGS='-O2 -g -DHAKIOS_METAL_MESA_ID=\"...\"' as phone/hmetal/build.sh makes it, so that its key is the phone's
$(HOSTOUT)/hm-seed: tools/hm-seed.cpp $(HOST) $(wildcard include/hakios-metal/*.hpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -pthread -o $@ tools/hm-seed.cpp $(HOST) $(HOSTLIBS)

# (with the compiler in, compiler_test compiles every tools/kernels/*.ll against its fixture: their bitcode must be there)
# (redfin) run the host suite as A620 (Pixel 5)
CHIP      ?= a620
test: $(HOSTOUT)/tests $(if $(strip $(MESA)),$(KERNEL_BC))
	@for c in $(CHIP); do echo "== $$c"; $(HOSTOUT)/tests --chip $$c > $(HOSTOUT)/test-$$c.log 2>&1; r=$$?; \
		grep -E "^chip:|FAIL|tests, " $(HOSTOUT)/test-$$c.log; [ $$r -eq 0 ] || exit $$r; done

tsan:
	$(MAKE) test SAN=thread

asan:
	$(MAKE) test SAN=address

# a kernel's bitcode as a header, for a probe that compiles it on the phone (our own kernels only: tools/kernels/*.ll)
# (redfin: with the Mesa fragments only, as above: another llvm-as writes other bytes, and a checkout's mtimes are no reason to)
ifneq ($(strip $(MESA))$(wildcard $(abspath $(HAKIOS))/xnu-deps/build/mesa-host/build/build.ninja),)
tests/fixtures/%_bc.hpp: out/host/kernels/%.bc tools/bc-header.py
	python3 -I tools/bc-header.py $< $* > $@
endif

clean:
	rm -rf out
