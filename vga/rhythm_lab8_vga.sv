// Rhythm-game VGA block for the ECE 385 Lab 8 project.
// Keep lab8_soc and USB keyboard logic, then replace the old
// VGA_controller + ball + color_mapper path with this module.
module rhythm_lab8_vga (
    input  logic        CLOCK_50,
    input  logic        reset,      // active high, use existing Reset_h
    input  logic [7:0]  keycode,    // USB HID code from lab8_soc

    output logic [7:0]  VGA_R,
    output logic [7:0]  VGA_G,
    output logic [7:0]  VGA_B,
    output logic        VGA_CLK,
    output logic        VGA_SYNC_N,
    output logic        VGA_BLANK_N,
    output logic        VGA_VS,
    output logic        VGA_HS
);
    localparam int NOTE_SLOTS = 16;

    // USB HID keycodes used by the proposal:
    // ground lanes: Z/X/C/V, sky lanes: A/S/D/F
    localparam logic [7:0] HID_A = 8'h04;
    localparam logic [7:0] HID_C = 8'h06;
    localparam logic [7:0] HID_D = 8'h07;
    localparam logic [7:0] HID_F = 8'h09;
    localparam logic [7:0] HID_S = 8'h16;
    localparam logic [7:0] HID_V = 8'h19;
    localparam logic [7:0] HID_X = 8'h1B;
    localparam logic [7:0] HID_Z = 8'h1D;

    logic clk_pix;
    logic [9:0] x;
    logic [9:0] y;
    logic active;
    logic frame_tick;
    logic [23:0] frame_counter;
    logic [NOTE_SLOTS*32-1:0] ground_notes;
    logic [NOTE_SLOTS*32-1:0] sky_notes;
    logic [7:0] ground_hit_fx;
    logic [7:0] sky_hit_fx;
    logic [31:0] score_bcd;
    logic [15:0] combo_bcd;
    logic [15:0] accuracy_bcd;
    int i;
    int lane;
    int gy;
    int sy;

    // 25 MHz pixel clock for 640x480 VGA. This is good enough for DE2-115 VGA.
    always_ff @(posedge CLOCK_50 or posedge reset) begin
        if (reset)
            clk_pix <= 1'b0;
        else
            clk_pix <= ~clk_pix;
    end
    assign VGA_CLK = clk_pix;

    rhythm_vga_timing timing (
        .clk_pix(clk_pix),
        .reset(reset),
        .x(x),
        .y(y),
        .active(active),
        .hsync(VGA_HS),
        .vsync(VGA_VS),
        .frame_tick(frame_tick)
    );

    always_ff @(posedge clk_pix or posedge reset) begin
        if (reset)
            frame_counter <= 24'd0;
        else if (frame_tick)
            frame_counter <= frame_counter + 24'd1;
    end

    always_comb begin
        ground_hit_fx = 8'd0;
        sky_hit_fx = 8'd0;

        unique case (keycode)
            HID_Z: ground_hit_fx = 8'b0000_0001;
            HID_X: ground_hit_fx = 8'b0000_0010;
            HID_C: ground_hit_fx = 8'b0000_0100;
            HID_V: ground_hit_fx = 8'b0000_1000;
            HID_A: sky_hit_fx    = 8'b0000_0001;
            HID_S: sky_hit_fx    = 8'b0000_0010;
            HID_D: sky_hit_fx    = 8'b0000_0100;
            HID_F: sky_hit_fx    = 8'b0000_1000;
            default: begin
                ground_hit_fx = 8'd0;
                sky_hit_fx = 8'd0;
            end
        endcase

        ground_notes = '0;
        sky_notes = '0;
        for (i = 0; i < NOTE_SLOTS; i++) begin
            lane = i & 3;
            gy = 116 + ((frame_counter * (2 + (i & 1)) + i * 52) % 352);
            sy = 54 + ((frame_counter * (1 + (i & 1)) + i * 37) % 120);
            ground_notes[i*32 +: 32] = {1'b1, i[2], i[1:0], lane[3:0], gy[9:0], 10'd42, 4'd0};
            sky_notes[i*32 +: 32]    = {1'b1, i[3], i[2:1], lane[3:0], sy[9:0], 10'd34, 4'd0};
        end

        score_bcd = 32'h00385000;
        combo_bcd = 16'h0128;
        accuracy_bcd = 16'h9876;
    end

    rhythm_video_core #(
        .GROUND_SLOTS(NOTE_SLOTS),
        .SKY_SLOTS(NOTE_SLOTS)
    ) video (
        .clk_pix(clk_pix),
        .reset(reset),
        .pix_x(x),
        .pix_y(y),
        .active(active),
        .game_state(2'd1),
        .bg_select(3'd0),
        .score(score_bcd),
        .combo(combo_bcd),
        .accuracy_x100(accuracy_bcd),
        .ground_hit_fx(ground_hit_fx),
        .sky_hit_fx(sky_hit_fx),
        .mouse_x(10'd320),
        .mouse_y(10'd240),
        .mouse_show(1'b0),
        .ground_note_flat(ground_notes),
        .sky_note_flat(sky_notes),
        .vga_r(VGA_R),
        .vga_g(VGA_G),
        .vga_b(VGA_B)
    );

    assign VGA_BLANK_N = 1'b1;
    assign VGA_SYNC_N = 1'b0;
endmodule
