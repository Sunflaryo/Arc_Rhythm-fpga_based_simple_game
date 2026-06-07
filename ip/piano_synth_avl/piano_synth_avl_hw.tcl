# piano_synth_avl_hw.tcl
# Platform Designer component descriptor for Quartus/Platform Designer 18.1.

package require qsys

set_module_property NAME piano_synth_avl
set_module_property DISPLAY_NAME "ECE385 Piano Synth Avalon WM8731"
set_module_property VERSION 1.0
set_module_property GROUP "ECE385 Custom IP"
set_module_property DESCRIPTION "Avalon-MM monophonic 88-key DDS piano synth with WM8731 output for DE2-115 LINE OUT"
set_module_property ELABORATION_CALLBACK elaborate

add_fileset QUARTUS_SYNTH QUARTUS_SYNTH "" ""
set_fileset_property QUARTUS_SYNTH TOP_LEVEL piano_synth_avl
add_fileset_file piano_synth_avl.sv SYSTEM_VERILOG PATH piano_synth_avl.sv TOP_LEVEL_FILE

add_fileset SIM_VERILOG SIM_VERILOG "" ""
set_fileset_property SIM_VERILOG TOP_LEVEL piano_synth_avl
add_fileset_file piano_synth_avl.sv SYSTEM_VERILOG PATH piano_synth_avl.sv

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
    add_interface_port avs avs_address address Input 3
    add_interface_port avs avs_writedata writedata Input 32
    add_interface_port avs avs_byteenable byteenable Input 4
    add_interface_port avs avs_readdata readdata Output 32

    add_interface audio_conduit conduit end
    add_interface_port audio_conduit AUD_XCK AUD_XCK Output 1
    add_interface_port audio_conduit AUD_BCLK AUD_BCLK Output 1
    add_interface_port audio_conduit AUD_DACLRCK AUD_DACLRCK Output 1
    add_interface_port audio_conduit AUD_DACDAT AUD_DACDAT Output 1
    add_interface_port audio_conduit I2C_SCLK I2C_SCLK Output 1
    add_interface_port audio_conduit I2C_SDAT I2C_SDAT Bidir 1
}
