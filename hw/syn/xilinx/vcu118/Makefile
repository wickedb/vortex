# VCU118 proof-of-concept board flow (no PCIe, no XRT).
#
# Vortex_axi (hw/rtl, unmodified) + an AXI-Lite control bridge, block RAM for
# device memory, and a JTAG-to-AXI master as the host. See README.md.
#
# Run from the configured build tree: <build>/hw/syn/xilinx/vcu118.
#
#   make gen-sources        source list (project_1/sources.txt)
#   make lint               Verilator lint of the harness + Vortex
#   make kernel.bin.coe     block-RAM image for KERNEL (default vecadd)
#   make bd                 create the project + block design, validate (no synthesis)
#   make build              synthesis, implementation, bitstream (needs the xcvu9p licence)
#
# Board vs. stand-in part: BOARD=1 (default) targets the VCU118 board part
# (xcvu9p). BOARD=0 builds the same block design on DEVICE without board
# automation -- useful only to check the flow on a part you are licensed for.

ROOT_DIR := $(realpath ../../../..)
include $(ROOT_DIR)/config.mk

BOARD      ?= 1
BOARD_PART ?= xilinx.com:vcu118:part0:2.3
DEVICE     ?= xcvu9p-flga2104-2L-e

# 100 MHz kernel clock, derived from the board's 250 MHz oscillator.
CLK_FREQ_MHZ ?= 100

# Device memory: three block-RAM windows on Vortex's DEFAULT memory map, so
# kernels and runtime images built for rtlsim run unmodified:
#   LOW   at 0x00000000: IO page (COUT ring, exit code) + user buffers (0x10000+)
#   CODE  at 0x80000000: kernel image (STARTUP_ADDR) + its data/bss
#   STACK at 0x100000000 - STACK_KB: per-thread stacks below 0xFFFF0000
#         (2 cores x 4 warps x 4 threads x 8 KB = 256 KB)
LOW_KB   ?= 1024
CODE_KB  ?= 2048
STACK_KB ?= 512

MAX_JOBS ?= 8
OPT_LEVEL ?= 3

VIVADO := $(XILINX_VIVADO)/bin/vivado

SRC_DIR    := $(VORTEX_HOME)/hw/syn/xilinx/vcu118
RTL_DIR    := $(VORTEX_HOME)/hw/rtl
SCRIPT_DIR := $(VORTEX_HOME)/hw/scripts

OBJCOPY := $(LLVM_PATH)/bin/llvm-objcopy

KERNEL ?= vecadd

NCPUS := $(shell lscpu | grep "^Core(s) per socket:" | awk '{print $$4}')
JOBS ?= $(shell echo $$(( $(NCPUS) > $(MAX_JOBS) ? $(MAX_JOBS) : $(NCPUS) )))

# The eval-v1 security configuration (eval/syn/freeze.sh "vx2r_full").
# Override VX_CONFIGS on the command line for another configuration.
VX_CONFIGS ?= -DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE \
              -DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE \
              -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH

# The board build has no FPU IP (as the upstream sandbox): F is disabled.
# The regressions replayed on the board are integer kernels.
override CONFIGS += -DSYNTHESIS -DVIVADO -DVX_CFG_EXT_F_DISABLE $(VX_CONFIGS)

XCONFIGS := $(shell python3 $(ROOT_DIR)/ci/gen_config.py --config=$(VORTEX_HOME)/VX_config.toml --cflags='$(CONFIGS) -DVX_CFG_XLEN=$(XLEN)')

RTL_INCLUDE  = -I$(ROOT_DIR)/sw -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/libs -I$(RTL_DIR)/interfaces
RTL_INCLUDE += -I$(RTL_DIR)/core -I$(RTL_DIR)/mem -I$(RTL_DIR)/vm -I$(RTL_DIR)/cache -I$(RTL_DIR)/sec
RTL_INCLUDE += -I$(RTL_DIR)/fpu
RTL_INCLUDE += -I$(SRC_DIR)
RTL_PKGS     = $(RTL_DIR)/sec/VX_sec_pkg.sv
# Verilator needs every package a package imports, in order; gen_sources.sh
# finds them itself, so the synthesis source list keeps RTL_PKGS alone.
VL_PKGS      = $(RTL_DIR)/VX_gpu_pkg.sv $(RTL_DIR)/fpu/VX_fpu_pkg.sv $(RTL_DIR)/vm/VX_tlb_pkg.sv $(RTL_PKGS) $(RTL_DIR)/VX_trace_pkg.sv

CFLAGS += -DNDEBUG
CFLAGS += -DVX_CFG_XLEN=$(XLEN) -DVX_CFG_XLEN_$(XLEN)
CFLAGS += $(CONFIGS) $(filter -DVX_CFG_TCU_TYPE_% -DVX_CFG_FPU_TYPE_%,$(XCONFIGS))
CFLAGS += $(RTL_INCLUDE)

TOP := Vortex_vcu118

all: build

gen-sources: project_1/sources.txt
project_1/sources.txt:
	mkdir -p project_1
	$(SCRIPT_DIR)/gen_sources.sh $(CFLAGS) -T$(TOP) -P -Cproject_1/src -Oproject_1/sources.txt $(RTL_PKGS)

lint:
	$(VERILATOR_PATH)/bin/verilator --lint-only -Wno-fatal -Wno-DECLFILENAME -Wno-PINCONNECTEMPTY \
	  --top-module $(TOP) $(subst \',',$(CFLAGS)) $(VL_PKGS) $(SRC_DIR)/$(TOP).v 2>&1 | tee lint.log | grep -E "%(Error|Warning)" | grep -E "vcu118|Error" || true
	@grep -c "%Error" lint.log | xargs -I{} echo "verilator errors: {}"

# Pre-board simulation: Verilator model of Vortex_vcu118 with tb/tb_main.cpp
# playing the board's memory windows and the JTAG host (see tb_main.cpp).
#   make tbsim && make $(KERNEL).vxh && ./tbsim/tb $(KERNEL).vxh
TB_CXXFLAGS = -O2 -std=c++17 -I$(ROOT_DIR)/sw -I$(ROOT_DIR)/hw -I$(VORTEX_HOME)/sw/common \
              $(filter -D%,$(subst \',',$(CONFIGS))) \
              -DLOW_KB=$(LOW_KB) -DCODE_KB=$(CODE_KB) -DSTACK_KB=$(STACK_KB)

tbsim: tbsim/tb
tbsim/tb: $(SRC_DIR)/tb/tb_main.cpp $(SRC_DIR)/vx_vcu118_ctrl.sv $(SRC_DIR)/vx_vcu118_core.sv $(SRC_DIR)/$(TOP).v
	mkdir -p tbsim/obj
	MAKEFLAGS= $(VERILATOR_PATH)/bin/verilator --build --exe --cc -Wno-fatal -Wno-lint -Wno-style -Wno-REDEFMACRO \
	  --x-initial unique --x-assign unique -j $(JOBS) \
	  --top-module $(TOP) $(subst \',',$(CFLAGS)) $(VL_PKGS) $(SRC_DIR)/$(TOP).v $(SRC_DIR)/tb/tb_main.cpp \
	  -CFLAGS '$(TB_CXXFLAGS)' -MAKEFLAGS OPT_FAST=-O2 --Mdir tbsim/obj -o ../tb > tbsim.log 2>&1 \
	  || (tail -30 tbsim.log; false)

# CODE-window image: the kernel is linked at the default STARTUP_ADDR
# (0x80000000), i.e. offset 0 of the CODE window. JTAG-to-AXI can also load
# images at run time; the .coe only makes the bitstream self-contained.
CODE_WORDS := $(shell echo $$(( $(CODE_KB) * 1024 / 64 )))

$(KERNEL).bin:
	$(MAKE) -C $(ROOT_DIR)/sw/kernel
	$(MAKE) -C $(ROOT_DIR)/tests/kernel/$(KERNEL)
	$(OBJCOPY) -O binary $(ROOT_DIR)/tests/kernel/$(KERNEL)/$(KERNEL).elf $(KERNEL).bin

# Host script for a bare-metal kernel (rtlsim main.cpp sequence); runs in
# the testbench (make tbrun) and on the board (make board-run).
NUM_CORES_TOTAL := $(shell echo $(VX_CONFIGS) | grep -o 'VX_CFG_NUM_CORES=[0-9]*' | cut -d= -f2)
$(KERNEL).vxh: $(KERNEL).bin
	python3 $(SRC_DIR)/host/vxh_kernel.py --bin $(KERNEL).bin --types $(ROOT_DIR)/sw/VX_types.h \
	  --cores $(or $(NUM_CORES_TOTAL),1) --threads 4 --out $@

tbrun: tbsim/tb $(KERNEL).vxh
	./tbsim/tb $(KERNEL).vxh

# Board: program the bitstream and run the script over JTAG-to-AXI.
board-run: $(KERNEL).vxh
	$(VIVADO) -mode batch -nojournal -log board_$(KERNEL).log -source $(SRC_DIR)/host/vx_host.tcl \
	  -tclargs $(KERNEL).vxh $(wildcard vcu118_vortex.bit) $(wildcard vcu118_vortex.ltx)

kernel.bin.coe: $(KERNEL).bin
	$(SCRIPT_DIR)/bin2coe.py --out=$@ --binfile=0:$(KERNEL).bin --depth=$(CODE_WORDS) --wordsize=64 --little_endian

VIVADO_ENV = MAX_JOBS=$(JOBS) OPT_LEVEL=$(OPT_LEVEL) TOOL_DIR=$(SCRIPT_DIR) \
             VCU_BOARD=$(BOARD) VCU_BOARD_PART=$(BOARD_PART) VCU_DEVICE=$(DEVICE) \
             VCU_CLK_MHZ=$(CLK_FREQ_MHZ) VCU_SRC_DIR=$(SRC_DIR) \
             VCU_LOW_KB=$(LOW_KB) VCU_CODE_KB=$(CODE_KB) VCU_STACK_KB=$(STACK_KB) \
             VCU_COE=$(CURDIR)/kernel.bin.coe

bd: project_1/sources.txt kernel.bin.coe
	$(VIVADO_ENV) VCU_STAGE=bd $(VIVADO) -mode batch -nojournal -log bd.log -source $(SRC_DIR)/project.tcl -tclargs project_1/sources.txt

build: project_1/sources.txt kernel.bin.coe
	$(VIVADO_ENV) VCU_STAGE=bit $(VIVADO) -mode batch -nojournal -log build.log -source $(SRC_DIR)/project.tcl -tclargs project_1/sources.txt

open:
	$(VIVADO) project_1/project_1.xpr &

clean:
	rm -rf project_1 tbsim $(KERNEL).bin $(KERNEL).vxh kernel.bin.coe .Xil *.log *.jou *.rpt *.bit *.ltx

.PHONY: all gen-sources lint tbsim tbrun board-run bd build open clean
