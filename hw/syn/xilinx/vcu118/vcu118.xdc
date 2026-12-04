# VCU118 board pins for the proof-of-concept harness (from the 2019.2 board
# file vcu118/2.3, part0_pins.xml). Only applied when BOARD=1.

# 250 MHz differential system clock (default_250mhz_clk1)
set_property PACKAGE_PIN E12 [get_ports clk_250_clk_p]
set_property PACKAGE_PIN D12 [get_ports clk_250_clk_n]
set_property IOSTANDARD DIFF_SSTL12 [get_ports clk_250_clk_p]
set_property IOSTANDARD DIFF_SSTL12 [get_ports clk_250_clk_n]
create_clock -name clk_250 -period 4.000 [get_ports clk_250_clk_p]

# CPU_RESET push button, active high
set_property PACKAGE_PIN L19 [get_ports cpu_reset]
set_property IOSTANDARD LVCMOS12 [get_ports cpu_reset]
set_false_path -from [get_ports cpu_reset]

# GPIO_LED_0: Vortex busy
set_property PACKAGE_PIN AT32 [get_ports led_busy]
set_property IOSTANDARD LVCMOS12 [get_ports led_busy]
set_property DRIVE 8 [get_ports led_busy]
set_false_path -to [get_ports led_busy]

set_property BITSTREAM.GENERAL.COMPRESS TRUE [current_design]
set_property BITSTREAM.CONFIG.UNUSEDPIN PULLNONE [current_design]
