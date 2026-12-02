# DCR fuzzer (SimX harness and model unit tests).
#
#   make BUILD_DIR=<configured build tree with SimX built>   # make -C <tree>/sim/simx first
#
# Links the SimX objects of that tree (all but main.o), so the checker under
# test is exactly the one the SimX gate runs.

BUILD_DIR ?= $(VORTEX_HOME)/build_fz
include $(BUILD_DIR)/config.mk

SRC_DIR  := $(VORTEX_HOME)/tests/fuzz/dcr
SIMX_OBJ := $(BUILD_DIR)/sim/simx/obj
OUT      ?= $(BUILD_DIR)/tests/fuzz/dcr

CXXFLAGS := -std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter
CXXFLAGS += -I$(SRC_DIR) -I$(VORTEX_HOME)/sim/simx -I$(VORTEX_HOME)/sim/simx/mem -I$(VORTEX_HOME)/sim/simx/sec
CXXFLAGS += -I$(VORTEX_HOME)/sim/common -I$(VORTEX_HOME)/sw/common -I$(BUILD_DIR)/sw -I$(BUILD_DIR)/hw
CXXFLAGS += -I$(THIRD_PARTY_DIR) -I$(THIRD_PARTY_DIR)/softfloat/source/include
CXXFLAGS += -DVX_CFG_XLEN=$(XLEN) -DVX_CFG_XLEN_$(XLEN)

SIMX_OBJS := $(filter-out $(SIMX_OBJ)/main.o, $(shell find $(SIMX_OBJ) -name '*.o'))
LDFLAGS := $(THIRD_PARTY_DIR)/softfloat/build/Linux-x86_64-GCC/softfloat.a
LDFLAGS += -Wl,-rpath,$(THIRD_PARTY_DIR)/ramulator -L$(THIRD_PARTY_DIR)/ramulator -lramulator
LDFLAGS += -Wl,-rpath,$(THIRD_PARTY_DIR)/ramulator_ext -L$(THIRD_PARTY_DIR)/ramulator_ext
LDFLAGS += -Wl,--push-state,--no-as-needed -lramulator-vortex -Wl,--pop-state -lpthread

all: $(OUT)/simx_fuzz $(OUT)/model_test $(OUT)/repro_selfalias

$(OUT)/simx_fuzz: $(SRC_DIR)/simx_fuzz.cpp $(SRC_DIR)/model.h $(SRC_DIR)/gen.h $(SIMX_OBJS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(SIMX_OBJS) $(LDFLAGS) -o $@

$(OUT)/repro_selfalias: $(SRC_DIR)/repro_selfalias.cpp $(SIMX_OBJS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(SIMX_OBJS) $(LDFLAGS) -o $@

$(OUT)/model_test: $(SRC_DIR)/model_test.cpp $(SRC_DIR)/model.h
	@mkdir -p $(OUT)
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -I$(SRC_DIR) $< -o $@

clean:
	rm -f $(OUT)/simx_fuzz $(OUT)/model_test $(OUT)/repro_selfalias

.PHONY: all clean
