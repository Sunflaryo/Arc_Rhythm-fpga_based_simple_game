// sd_spi_avl.sv
// Simple Avalon-MM SPI-mode SD card byte engine for DE2-115 SD socket.
//
// This is intentionally small: it is not a complete SD/FAT controller in hardware.
// The reference Nios II C driver sends SD commands and parses FAT32 in software.
//
// SPI-mode pin use on the DE2-115 SD socket:
//   SD_CLK    = SCLK
//   SD_CMD    = MOSI
//   SD_DAT[0] = MISO
//   SD_DAT[3] = CS_N
//   SD_DAT[1], SD_DAT[2] are released high-Z.
//
// Avalon-MM register map, word offsets from SD_SPI_BASE:
//   0x00 DATA     W: low 8 bits start one SPI byte transfer. R: last received byte.
//   0x04 CONTROL  R/W bit0 = CS_N. 1 = deassert card, 0 = select card.
//   0x08 STATUS   R: bit0 busy, bit1 done_sticky, bit2 CS_N, bit3 SD_WP_N
//   0x0C DIVIDER  R/W half-period divider in CLK cycles. SCLK = CLK/(2*divider). Min 2.
//   0x10 VERSION  R: 0xA3850002

module sd_spi_avl (
    input  logic        CLK,
    input  logic        RESET,          // active-high reset from Platform Designer

    // Avalon-MM slave
    input  logic        avs_chipselect,
    input  logic        avs_read,
    input  logic        avs_write,
    input  logic [2:0]  avs_address,
    input  logic [31:0] avs_writedata,
    input  logic [3:0]  avs_byteenable,
    output logic [31:0] avs_readdata,

    // DE2-115 SD card socket conduit
    output logic        SD_CLK,
    inout  wire         SD_CMD,
    inout  wire [3:0]   SD_DAT,
    input  logic        SD_WP_N
);

    localparam logic [31:0] VERSION = 32'hA385_0002;

    logic reset_n;
    assign reset_n = ~RESET;

    logic cs_n;
    logic mosi;
    wire  miso;

    assign SD_CMD    = mosi;
    assign SD_DAT[0] = 1'bz;
    assign SD_DAT[1] = 1'bz;
    assign SD_DAT[2] = 1'bz;
    assign SD_DAT[3] = cs_n;
    assign miso      = SD_DAT[0];

    logic [15:0] divider;
    logic [15:0] div_count;
    logic [7:0]  tx_shift;
    logic [7:0]  rx_shift;
    logic [7:0]  rx_data;
    logic [2:0]  bit_index;
    logic        phase;       // 0 = next edge is rising/sample, 1 = next edge is falling/advance
    logic        busy;
    logic        done_sticky;

    wire data_write_req = avs_chipselect && avs_write && (avs_address == 3'd0) && !busy;

    always_comb begin
        unique case (avs_address)
            3'd0: avs_readdata = {24'h0, rx_data};
            3'd1: avs_readdata = {31'h0, cs_n};
            3'd2: avs_readdata = {28'h0, SD_WP_N, cs_n, done_sticky, busy};
            3'd3: avs_readdata = {16'h0, divider};
            3'd4: avs_readdata = VERSION;
            default: avs_readdata = 32'h0;
        endcase
    end

    always_ff @(posedge CLK or negedge reset_n) begin
        if (!reset_n) begin
            cs_n        <= 1'b1;
            mosi        <= 1'b1;
            SD_CLK      <= 1'b0;
            divider     <= 16'd250; // 50 MHz/(2*250)=100 kHz during initialization
            div_count   <= 16'd0;
            tx_shift    <= 8'hFF;
            rx_shift    <= 8'h00;
            rx_data     <= 8'h00;
            bit_index   <= 3'd7;
            phase       <= 1'b0;
            busy        <= 1'b0;
            done_sticky <= 1'b0;
        end else begin
            // Control register writes
            if (avs_chipselect && avs_write && (avs_address == 3'd1) && avs_byteenable[0]) begin
                cs_n <= avs_writedata[0];
            end

            // Divider writes. Keep the divider >= 2 for clean high/low phases.
            if (avs_chipselect && avs_write && (avs_address == 3'd3)) begin
                if (avs_writedata[15:0] < 16'd2) begin
                    divider <= 16'd2;
                end else begin
                    divider <= avs_writedata[15:0];
                end
            end

            // Reading STATUS acknowledges done_sticky.
            if (avs_chipselect && avs_read && (avs_address == 3'd2)) begin
                done_sticky <= 1'b0;
            end

            // Start a byte transfer by writing DATA.
            if (data_write_req) begin
                tx_shift    <= avs_writedata[7:0];
                rx_shift    <= 8'h00;
                bit_index   <= 3'd7;
                phase       <= 1'b0;
                busy        <= 1'b1;
                done_sticky <= 1'b0;
                div_count   <= 16'd0;
                SD_CLK      <= 1'b0;
                mosi        <= avs_writedata[7];
            end else if (busy) begin
                if (div_count == divider - 1'b1) begin
                    div_count <= 16'd0;

                    if (phase == 1'b0) begin
                        // Rising edge: card samples MOSI, controller samples MISO.
                        SD_CLK <= 1'b1;
                        rx_shift[bit_index] <= miso;
                        phase <= 1'b1;
                    end else begin
                        // Falling edge: advance to next bit or finish.
                        SD_CLK <= 1'b0;
                        phase <= 1'b0;

                        if (bit_index == 3'd0) begin
                            busy <= 1'b0;
                            done_sticky <= 1'b1;
                            rx_data <= rx_shift;
                            mosi <= 1'b1;
                        end else begin
                            bit_index <= bit_index - 1'b1;
                            mosi <= tx_shift[bit_index - 1'b1];
                        end
                    end
                end else begin
                    div_count <= div_count + 1'b1;
                end
            end else begin
                SD_CLK <= 1'b0;
            end
        end
    end

endmodule
