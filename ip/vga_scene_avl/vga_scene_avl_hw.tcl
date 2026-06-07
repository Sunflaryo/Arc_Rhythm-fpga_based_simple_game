# vga_scene_avl_hw.tcl
# Platform Designer component descriptor for Quartus/Platform Designer 18.1.

package require qsys

set_module_property NAME vga_scene_avl
set_module_property DISPLAY_NAME "ECE385 VGA Scene Avalon"
set_module_property VERSION 1.0
set_module_property GROUP "ECE385 Custom IP"
set_module_property DESCRIPTION "Avalon-MM 320x240 indexed background buffer with rhythm-game VGA overlay"
set_module_property ELABORATION_CALLBACK elaborate

add_fileset QUARTUS_SYNTH QUARTUS_SYNTH "" ""
set_fileset_property QUARTUS_SYNTH TOP_LEVEL vga_scene_avl
add_fileset_file vga_scene_avl.sv SYSTEM_VERILOG PATH vga_scene_avl.sv TOP_LEVEL_FILE
add_fileset_file start_screen_rom.sv SYSTEM_VERILOG PATH start_screen_rom.sv
add_fileset_file start_screen_rgb332.hex HEX PATH start_screen_rgb332.hex

add_fileset SIM_VERILOG SIM_VERILOG "" ""
set_fileset_property SIM_VERILOG TOP_LEVEL vga_scene_avl
add_fileset_file vga_scene_avl.sv SYSTEM_VERILOG PATH vga_scene_avl.sv
add_fileset_file start_screen_rom.sv SYSTEM_VERILOG PATH start_screen_rom.sv
add_fileset_file start_screen_rgb332.hex HEX PATH start_screen_rgb332.hex

proc elaborate {} {
    add_interface clock clock end
    add_interface_port clock CLK clk Input 1

    add_interface reset reset end
    set_interface_property reset associatedClock clock
    set_interface_property reset synchronousEdges DEASSERT
    add_interface_port reset RESET reset Input 1

    add_interface avs avalon end
    set_interface_property avs associatedClock clock
    set_interface_property avs associatedReset reset
    set_interface_property avs addressUnits WORDS
    set_interface_property avs readLatency 0
    set_interface_property avs writeWaitTime 0
    add_interface_port avs avs_chipselect chipselect Input 1
    add_interface_port avs avs_read read Input 1
    add_interface_port avs avs_write write Input 1
    add_interface_port avs avs_address address Input 4
    add_interface_port avs avs_writedata writedata Input 32
    add_interface_port avs avs_byteenable byteenable Input 4
    add_interface_port avs avs_readdata readdata Output 32

    add_interface vga_conduit conduit end
    add_interface_port vga_conduit VGA_R VGA_R Output 8
    add_interface_port vga_conduit VGA_G VGA_G Output 8
    add_interface_port vga_conduit VGA_B VGA_B Output 8
    add_interface_port vga_conduit VGA_CLK VGA_CLK Output 1
    add_interface_port vga_conduit VGA_SYNC_N VGA_SYNC_N Output 1
    add_interface_port vga_conduit VGA_BLANK_N VGA_BLANK_N Output 1
    add_interface_port vga_conduit VGA_VS VGA_VS Output 1
    add_interface_port vga_conduit VGA_HS VGA_HS Output 1
}
