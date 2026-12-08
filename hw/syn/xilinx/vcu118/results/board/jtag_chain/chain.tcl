open_hw_manager
connect_hw_server
puts "TARGETS: [get_hw_targets]"
open_hw_target
foreach d [get_hw_devices] { puts "DEVICE: $d part=[get_property PART $d] done=[get_property REGISTER.CONFIG_STATUS.BIT14_DONE_PIN $d]" }
close_hw_target
disconnect_hw_server
