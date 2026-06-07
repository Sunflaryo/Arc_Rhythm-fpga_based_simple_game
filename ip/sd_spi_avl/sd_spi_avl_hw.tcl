# sd_spi_avl_hw.tcl
# Platform Designer component descriptor for Quartus/Platform Designer 18.1.
# Uses filesets instead of deprecated TOP_LEVEL_HDL_FILE/TOP_LEVEL_HDL_MODULE.

package require qsys

set_module_property NAME sd_spi_avl
set_module_property DISPLAY_NAME "ECE385 SD Card SPI Avalon Byte Engine"
set_module_property VERSION 1.1
set_module_property GROUP "ECE385 Custom IP"
set_module_property DESCRIPTION "Avalon-MM SPI byte engine for DE2-115 SD card socket; SD protocol/FAT32 runs in Nios II C"
set_module_property ELABORATION_CALLBACK elaborate

# -------------------------------------------------------------------------
# HDL filesets. In Platform Designer 18.1, TOP_LEVEL_HDL_FILE is deprecated.
# The top-level module/file must be declared through QUARTUS_SYNTH/SIM_VERILOG filesets.
# -------------------------------------------------------------------------
add_fileset QUARTUS_SYNTH QUARTUS_SYNTH "" ""
set_fileset_property QUARTUS_SYNTH TOP_LEVEL sd_spi_avl
add_fileset_file sd_spi_avl.sv SYSTEM_VERILOG PATH sd_spi_avl.sv TOP_LEVEL_FILE

add_fileset SIM_VERILOG SIM_VERILOG "" ""
set_fileset_property SIM_VERILOG TOP_LEVEL sd_spi_avl
add_fileset_file sd_spi_avl.sv SYSTEM_VERILOG PATH sd_spi_avl.sv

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

    add_interface sd_conduit conduit end
    add_interface_port sd_conduit SD_CLK SD_CLK Output 1
    add_interface_port sd_conduit SD_CMD SD_CMD Bidir 1
    add_interface_port sd_conduit SD_DAT SD_DAT Bidir 4
    add_interface_port sd_conduit SD_WP_N SD_WP_N Input 1
}
