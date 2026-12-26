# metal/transport on the host: the NativeAdreno transport against an in-process fake of our kernel's v2 client,
# through a tiny IOKit/IOSurface shim (shim/). No iOS SDK needed.
#
#   make test      transport_test (the transport's own cases), as the A620
#   make e2e       core's command, compute and render suites with every Gpu on the transport -> fake service ->
#                  FakeGpu packet interpreter (HMETAL_TEST_TRANSPORT), as the A620
#   make all       both
CXX      ?= c++
HERE     := $(abspath .)
METAL     = $(abspath ../..)
CXXFLAGS ?= -O1 -g
override CXXFLAGS += -std=c++17 -Wall -Wextra -Werror -pthread -I$(HERE)/shim -I$(HERE)/.. -I$(HERE) -I$(METAL)/include -I$(METAL)/tests
CHIP     ?= a620
OUT       = out
CORE      = $(addprefix $(METAL)/,core/pm4.cpp core/gpu.cpp core/command.cpp core/compute.cpp core/texture.cpp core/texture_codecs.cpp core/render_encode.cpp core/render.cpp core/reuse.cpp \
	core/link.cpp core/compiler_cache.cpp core/compiler.cpp core/metallib.cpp core/framecap.cpp core/c_api_resources.cpp core/c_api.cpp core/fake_gpu.cpp)
OURS      = ../native_adreno_transport.cpp fake_native_adreno.cpp
DEPS      = $(wildcard ../*.hpp ../*.cpp *.hpp *.cpp shim/*/*.h $(METAL)/include/hakios-metal/*.hpp $(METAL)/core/*.cpp $(METAL)/tests/*.cpp $(METAL)/tests/*.hpp)

.PHONY: all test e2e clean
all: test e2e

$(OUT)/core.a: $(CORE) $(wildcard $(METAL)/include/hakios-metal/*.hpp)
	@mkdir -p $(OUT)/core
	cd $(OUT)/core && printf '%s\n' $(CORE) | xargs -P $(or $(HM_JOBS),4) -I{} $(CXX) $(CXXFLAGS) -c {}
	rm -f $@ && ar rcs $@ $(OUT)/core/*.o

$(OUT)/transport_test: transport_test.cpp $(OURS) $(METAL)/tests/main.cpp $(OUT)/core.a $(DEPS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ transport_test.cpp $(OURS) $(METAL)/tests/main.cpp $(OUT)/core.a

$(OUT)/e2e: $(OURS) $(OUT)/core.a $(DEPS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -DHMETAL_TEST_TRANSPORT=hmetalViaNativeAdreno -o $@ $(OURS) $(addprefix $(METAL)/tests/,command_test.cpp \
		compute_test.cpp render_test.cpp main.cpp) $(OUT)/core.a

test: $(OUT)/transport_test
	@for c in $(CHIP); do echo "== transport $$c"; $(OUT)/transport_test --chip $$c > $(OUT)/transport-$$c.log 2>&1; r=$$?; \
		grep -E "^chip:|FAIL|tests, " $(OUT)/transport-$$c.log; [ $$r -eq 0 ] || exit $$r; done

# The surface cases make their surfaces with FakeGpu::addSurface (the hakios kernel's table, request 0x7e answered by
# the fake itself) and read them back with surfaceBytes; through our transport 0x7e is IOSurfaceLookup + BoImport, which
# that table is not behind. transport_test covers the transport's surface path (import, describe, clean, invalidate).
E2E_SKIP  = iosurface,two_plane_surface,a_surface_,surface_reads,reads_a_surface
e2e: $(OUT)/e2e
	@for c in $(CHIP); do echo "== e2e $$c"; HMETAL_TEST_SKIP=$(E2E_SKIP) $(OUT)/e2e --chip $$c > $(OUT)/e2e-$$c.log 2>&1; r=$$?; \
		grep -E "^chip:|FAIL|tests, " $(OUT)/e2e-$$c.log; [ $$r -eq 0 ] || exit $$r; done

clean:
	rm -rf $(OUT)
