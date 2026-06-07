// storage_audio_top.sv
// Real Quartus top-level wrapper for the generated Platform Designer system: storage_audio_test.v
// Do NOT edit storage_audio_test.v directly; Platform Designer will overwrite it.

module storage_audio_top (
    input  logic        CLOCK_50,
    input  logic [3:0]  KEY,
    input  logic [7:0]  SW,
    output logic [8:0]  LEDG,

    // VGA reservation/display path copied locally from the Lab 8 rhythm base.
    output logic [7:0]  VGA_R,
    output logic [7:0]  VGA_G,
    output logic [7:0]  VGA_B,
    output logic        VGA_CLK,
    output logic        VGA_SYNC_N,
    output logic        VGA_BLANK_N,
    output logic        VGA_VS,
    output logic        VGA_HS,

    // CY7C67200 USB-OTG HPI interface for the Lab 8 keyboard stack.
    inout  wire [15:0]  OTG_DATA,
    output logic [1:0]  OTG_ADDR,
    output logic        OTG_CS_N,
    output logic        OTG_RD_N,
    output logic        OTG_WR_N,
    output logic        OTG_RST_N,
    input  logic        OTG_INT,

    // WM8731 audio CODEC / DE2-115 LINE OUT
    output logic        AUD_XCK,
    output logic        AUD_BCLK,
    output logic        AUD_DACLRCK,
    output logic        AUD_DACDAT,
    output logic        I2C_SCLK,
    inout  wire         I2C_SDAT,

    // SD card socket
    output logic        SD_CLK,
    inout  wire         SD_CMD,
    inout  wire [3:0]   SD_DAT,
    input  logic        SD_WP_N,

    // External SDRAM
    output logic        DRAM_CLK,
    output logic [12:0] DRAM_ADDR,
    output logic [1:0]  DRAM_BA,
    output logic        DRAM_CAS_N,
    output logic        DRAM_CKE,
    output logic        DRAM_CS_N,
    inout  wire [31:0]  DRAM_DQ,
    output logic [3:0]  DRAM_DQM,
    output logic        DRAM_RAS_N,
    output logic        DRAM_WE_N
);

    wire [7:0] led_from_nios;
    logic reset_h;
    logic [7:0] keycode;

    logic [1:0]  hpi_addr;
    logic [15:0] hpi_data_in;
    logic [15:0] hpi_data_out;
    logic        hpi_r;
    logic        hpi_w;
    logic        hpi_cs;
    logic        hpi_reset;

    assign LEDG[7:0] = led_from_nios;
    assign LEDG[8]   = ~KEY[0];   // reset indicator: lights while KEY0 is pressed
    assign reset_h = ~KEY[0];

    // OTG_INT is polled through the CY7C67200 registers by software, so the top-level
    // wrapper only needs to carry it as a board pin for now.
    wire unused_otg_int = OTG_INT;

    hpi_io_intf hpi_io_inst (
        .Clk              (CLOCK_50),
        .Reset            (reset_h),
        .from_sw_address  (hpi_addr),
        .from_sw_data_in  (hpi_data_in),
        .from_sw_data_out (hpi_data_out),
        .from_sw_r        (hpi_r),
        .from_sw_w        (hpi_w),
        .from_sw_cs       (hpi_cs),
        .from_sw_reset    (hpi_reset),
        .OTG_DATA         (OTG_DATA),
        .OTG_ADDR         (OTG_ADDR),
        .OTG_RD_N         (OTG_RD_N),
        .OTG_WR_N         (OTG_WR_N),
        .OTG_CS_N         (OTG_CS_N),
        .OTG_RST_N        (OTG_RST_N)
    );

    storage_audio_test u0 (
        .acc_key_export             (KEY[1]),

        .audio_conduit_AUD_XCK      (AUD_XCK),
        .audio_conduit_AUD_BCLK     (AUD_BCLK),
        .audio_conduit_AUD_DACLRCK  (AUD_DACLRCK),
        .audio_conduit_AUD_DACDAT   (AUD_DACDAT),
        .audio_conduit_I2C_SCLK     (I2C_SCLK),
        .audio_conduit_I2C_SDAT     (I2C_SDAT),

        .clk_clk                    (CLOCK_50),
        .keycode_export             (keycode),
        .led_wire_export            (led_from_nios),
        .otg_hpi_address_export     (hpi_addr),
        .otg_hpi_data_in_port       (hpi_data_in),
        .otg_hpi_data_out_port      (hpi_data_out),
        .otg_hpi_cs_export          (hpi_cs),
        .otg_hpi_r_export           (hpi_r),
        .otg_hpi_w_export           (hpi_w),
        .otg_hpi_reset_export       (hpi_reset),
        .reset_reset_n              (1'b1),
        .reset_key_export           (KEY[0]),

        .sd_conduit_SD_CLK          (SD_CLK),
        .sd_conduit_SD_CMD          (SD_CMD),
        .sd_conduit_SD_DAT          (SD_DAT),
        .sd_conduit_SD_WP_N         (SD_WP_N),

        .sdram_clk_clk              (DRAM_CLK),
        .sdram_wire_addr            (DRAM_ADDR),
        .sdram_wire_ba              (DRAM_BA),
        .sdram_wire_cas_n           (DRAM_CAS_N),
        .sdram_wire_cke             (DRAM_CKE),
        .sdram_wire_cs_n            (DRAM_CS_N),
        .sdram_wire_dq              (DRAM_DQ),
        .sdram_wire_dqm             (DRAM_DQM),
        .sdram_wire_ras_n           (DRAM_RAS_N),
        .sdram_wire_we_n            (DRAM_WE_N),

        .switch_wire_export         (SW),

        .vga_conduit_VGA_R          (VGA_R),
        .vga_conduit_VGA_G          (VGA_G),
        .vga_conduit_VGA_B          (VGA_B),
        .vga_conduit_VGA_CLK        (VGA_CLK),
        .vga_conduit_VGA_SYNC_N     (VGA_SYNC_N),
        .vga_conduit_VGA_BLANK_N    (VGA_BLANK_N),
        .vga_conduit_VGA_VS         (VGA_VS),
        .vga_conduit_VGA_HS         (VGA_HS)
    );

endmodule
