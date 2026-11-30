ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := codeswap

SRC_DIR := $(VORTEX_HOME)/tests/regression/$(PROJECT)

SRCS := $(SRC_DIR)/main.cpp

VX_SRCS := $(SRC_DIR)/kernel.cpp

OPTS ?= -n64

KERNEL_LIB := vortex2

# Tenant 1's code slot: two granules (code, then arguments) above tenant 0's.
SLOT1_ADDR ?= 0x80200000

all: kernel_t1.vxbin evil.vxbin evil.bin

include ../common.mk

# The run targets need the extra images too.
run-simx run-rtlsim run-xrt run-opae: kernel_t1.vxbin evil.vxbin evil.bin

SLOT1_LDFLAGS = $(subst --defsym=STARTUP_ADDR=$(STARTUP_ADDR),--defsym=STARTUP_ADDR=$(SLOT1_ADDR),$(VX_LDFLAGS))

kernel_t1.elf: kernel.elf
	$(VX_CXX) $(VX_CFLAGS) vx_start.o $(VX_APP_OBJS) $(SLOT1_LDFLAGS) -o $@

evil.o: $(SRC_DIR)/evil.cpp $(SRC_DIR)/common.h $(CONFIG_STAMP)
	$(VX_CXX) $(VX_CFLAGS) -c $< -o $@

# The overwrite only works if evil's launch entry sits where A's does.
evil.elf: kernel.elf evil.o
	$(VX_CXX) $(VX_CFLAGS) vx_start.o evil.o $(VX_LDFLAGS) -o $@
	@a=$$(readelf -s -W kernel.elf | awk '$$8=="__vx_kentry_kernel_main"{print $$2}'); \
	 e=$$(readelf -s -W $@ | awk '$$8=="__vx_kentry_kernel_main"{print $$2}'); \
	 if [ -z "$$a" ] || [ "$$a" != "$$e" ]; then \
	   echo "codeswap: evil entry '$$e' != kernel entry '$$a'"; exit 1; fi

kernel_t1.vxbin evil.vxbin: %.vxbin: %.elf
	OBJCOPY=$(VX_CP) $(VORTEX_HOME)/sw/kernel/scripts/vxbin.py $< $@

evil.bin: evil.elf
	$(VX_CP) -O binary $< $@
