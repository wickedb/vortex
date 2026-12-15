ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := crosshit

SRC_DIR := $(VORTEX_HOME)/tests/regression/$(PROJECT)

SRCS := $(SRC_DIR)/main.cpp

VX_SRCS := $(SRC_DIR)/kernel.cpp

OPTS ?= -n64

KERNEL_LIB := vortex2

# M (tenant 1) runs from its own code slot.
SLOT1_ADDR ?= 0x80200000

all: kernel_t1.vxbin

include ../common.mk

run-simx run-rtlsim run-xrt run-opae: kernel_t1.vxbin

SLOT1_LDFLAGS = $(subst --defsym=STARTUP_ADDR=$(STARTUP_ADDR),--defsym=STARTUP_ADDR=$(SLOT1_ADDR),$(VX_LDFLAGS))

kernel_t1.elf: kernel.elf
	$(VX_CXX) $(VX_CFLAGS) vx_start.o $(VX_APP_OBJS) $(SLOT1_LDFLAGS) -o $@

kernel_t1.vxbin: kernel_t1.elf
	OBJCOPY=$(VX_CP) $(VORTEX_HOME)/sw/kernel/scripts/vxbin.py $< $@
