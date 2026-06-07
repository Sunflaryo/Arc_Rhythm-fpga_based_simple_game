// Interface between NIOS II and EZ-OTG chip
module hpi_io_intf(
    input  logic        Clk,
    input  logic        Reset,

    input  logic [1:0]  from_sw_address,
    output logic [15:0] from_sw_data_in,
    input  logic [15:0] from_sw_data_out,
    input  logic        from_sw_r,
    input  logic        from_sw_w,
    input  logic        from_sw_cs,
    input  logic        from_sw_reset,   // Active low

    inout  wire  [15:0] OTG_DATA,
    output logic [1:0]  OTG_ADDR,
    output logic        OTG_RD_N,
    output logic        OTG_WR_N,
    output logic        OTG_CS_N,
    output logic        OTG_RST_N        // Active low
);

    // Buffer for write data because inout bus should be driven by a register
    logic [15:0] from_sw_data_out_buffer;

    always_ff @ (posedge Clk) begin
        if (Reset) begin
            from_sw_data_out_buffer <= 16'h0000;
            OTG_ADDR                <= 2'b00;
            OTG_RD_N                <= 1'b1;
            OTG_WR_N                <= 1'b1;
            OTG_CS_N                <= 1'b1;
            OTG_RST_N               <= 1'b1;
            from_sw_data_in         <= 16'h0000;
        end
        else begin
            from_sw_data_out_buffer <= from_sw_data_out;
            OTG_ADDR                <= from_sw_address;
            OTG_RD_N                <= from_sw_r;
            OTG_WR_N                <= from_sw_w;
            OTG_CS_N                <= from_sw_cs;
            OTG_RST_N               <= from_sw_reset;
            from_sw_data_in         <= OTG_DATA;
        end
    end

    // Drive OTG_DATA only during write cycles; otherwise tristate it.
    assign OTG_DATA = (!OTG_CS_N && !OTG_WR_N) ? from_sw_data_out_buffer : 16'hZZZZ;

endmodule