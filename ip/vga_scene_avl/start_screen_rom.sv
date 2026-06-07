// start_screen_rom.sv
// 320x240 RGB332 start screen generated from arcaea--resourses/opening2.jpg.

module start_screen_rom (
    input  logic        clk,
    input  logic [16:0] addr,
    output logic [7:0]  pixel
);
    localparam int START_SCREEN_PIXELS = 320 * 240;

    (* ram_init_file = "start_screen_rgb332.hex" *)
    logic [7:0] mem [0:START_SCREEN_PIXELS-1];

    initial begin
        $readmemh("start_screen_rgb332.hex", mem);
    end

    always_ff @(posedge clk) begin
        pixel <= mem[addr];
    end
endmodule
