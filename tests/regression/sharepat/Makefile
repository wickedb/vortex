ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := sharepat

SRC_DIR := $(VORTEX_HOME)/tests/regression/$(PROJECT)

SRCS := $(SRC_DIR)/main.cpp

VX_SRCS := $(SRC_DIR)/kernel.cpp

OPTS ?= -n64

KERNEL_LIB := vortex2

# weights.bin, test_images.bin, test_labels.bin (see README).
MEDVAL_DATA ?= $(VORTEX_HOME)/tests/regression/medval/data

# Each tenant that launches runs from its own code slot: tenant 0 uses
# kernel.vxbin (STARTUP_ADDR), tenant 1 kernel_t1, tenant 2 kernel_t2.
SLOT1_ADDR ?= 0x80200000
SLOT2_ADDR ?= 0x80400000

all: kernel_t1.vxbin kernel_t2.vxbin

include ../common.mk

CXXFLAGS += -DMEDVAL_DATA_DIR='"$(MEDVAL_DATA)"'

run-simx run-rtlsim run-xrt run-opae: kernel_t1.vxbin kernel_t2.vxbin

SLOT1_LDFLAGS = $(subst --defsym=STARTUP_ADDR=$(STARTUP_ADDR),--defsym=STARTUP_ADDR=$(SLOT1_ADDR),$(VX_LDFLAGS))

kernel_t1.elf: kernel.elf
	$(VX_CXX) $(VX_CFLAGS) vx_start.o $(VX_APP_OBJS) $(SLOT1_LDFLAGS) -o $@

kernel_t1.vxbin: kernel_t1.elf
	OBJCOPY=$(VX_CP) $(VORTEX_HOME)/sw/kernel/scripts/vxbin.py $< $@

SLOT2_LDFLAGS = $(subst --defsym=STARTUP_ADDR=$(STARTUP_ADDR),--defsym=STARTUP_ADDR=$(SLOT2_ADDR),$(VX_LDFLAGS))

kernel_t2.elf: kernel.elf
	$(VX_CXX) $(VX_CFLAGS) vx_start.o $(VX_APP_OBJS) $(SLOT2_LDFLAGS) -o $@

kernel_t2.vxbin: kernel_t2.elf
	OBJCOPY=$(VX_CP) $(VORTEX_HOME)/sw/kernel/scripts/vxbin.py $< $@
