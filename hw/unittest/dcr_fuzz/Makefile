ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

# Differential DCR fuzzer against the RTL checker (tests/fuzz/dcr, harness 2).
# Same top as the mem_checker directed TB, same build options, except the
# lookup latency is the design point (0). ENTRIES pins a small header store
# (0 = design point), as VX_CHECKER_HEADER_ENTRIES does for SimX; DEFAULT_PERMS
# the perms of unclaimed memory (7 = R|W|X today, 5 = D9's R|X).
PROJECT := dcr_fuzz

ENTRIES ?= 0
DEFAULT_PERMS ?= 7
CONFIGS += -DVX_CFG_NUM_CORES=2
CONFIGS += -DVX_CFG_CHECKER_ENABLE
CONFIGS += -DVX_CFG_CHECKER_HEADER_ENTRIES=$(ENTRIES)
CONFIGS += -DVX_CFG_CHECKER_DEFAULT_PERMS=$(DEFAULT_PERMS)

RTL_DIR := $(VORTEX_HOME)/hw/rtl
DPI_DIR := $(VORTEX_HOME)/hw/dpi
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
TOP_DIR := $(VORTEX_HOME)/hw/unittest/mem_checker
FUZZ_DIR := $(VORTEX_HOME)/tests/fuzz/dcr

CXXFLAGS := -I$(SRC_DIR) -I$(FUZZ_DIR) -I$(VORTEX_HOME)/hw/unittest/common -I$(SW_COMMON_DIR)
CXXFLAGS += -I$(ROOT_DIR)/sw -I$(ROOT_DIR)/hw

SRCS += $(SRC_DIR)/main.cpp

RTL_PKGS := $(RTL_DIR)/VX_gpu_pkg.sv $(RTL_DIR)/sec/VX_sec_pkg.sv

RTL_INCLUDE := -I$(ROOT_DIR)/sw -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(DPI_DIR) -I$(RTL_DIR)/libs
RTL_INCLUDE += -I$(RTL_DIR)/interfaces -I$(RTL_DIR)/mem -I$(RTL_DIR)/vm -I$(RTL_DIR)/cache
RTL_INCLUDE += -I$(RTL_DIR)/sec -I$(TOP_DIR)

TOP := VX_mem_checker_top

include ../common.mk
