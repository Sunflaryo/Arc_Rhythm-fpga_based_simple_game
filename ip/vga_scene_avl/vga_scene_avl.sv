// vga_scene_avl.sv
// Avalon-MM 640x480 indexed background buffer plus a rhythm-game VGA overlay.
// Legacy 320x240 BGI assets can still be shown through the lowres control bit.

module vga_scene_avl (
    input  logic        CLK,
    input  logic        RESET,

    input  logic        avs_chipselect,
    input  logic        avs_read,
    input  logic        avs_write,
    input  logic [3:0]  avs_address,
    input  logic [31:0] avs_writedata,
    input  logic [3:0]  avs_byteenable,
    output logic [31:0] avs_readdata,

    output logic [7:0]  VGA_R,
    output logic [7:0]  VGA_G,
    output logic [7:0]  VGA_B,
    output logic        VGA_CLK,
    output logic        VGA_SYNC_N,
    output logic        VGA_BLANK_N,
    output logic        VGA_VS,
    output logic        VGA_HS
);

    localparam logic [31:0] VERSION = 32'hA385_0B63;
    localparam int BG_WIDTH = 640;
    localparam int BG_HEIGHT = 480;
    localparam int BG_PIXELS = BG_WIDTH * BG_HEIGHT;
    localparam int BG_WORDS = BG_PIXELS / 4;
    localparam logic [18:0] BG_PIXELS_VALUE = BG_PIXELS;

    localparam int NOTE_SLOTS = 16;
    localparam int FIELD_TOP = 94;
    localparam int FIELD_BOTTOM = 470;
    localparam int JUDGE_Y = 408;
    localparam int SKY_TOP = 46;
    localparam int SKY_BOTTOM = 194;
    localparam int SKY_HIT_Y = 178;
    localparam logic [19:0] JUDGE_FX_DECAY_TICKS = 20'd833333; // ~60 Hz at 50 MHz.

    logic reset_n;
    assign reset_n = ~RESET;

    logic enable;
    logic bg_enable;
    logic overlay_enable;
    logic bg_lowres;
    logic [1:0] game_state;
    logic [18:0] bg_addr;
    logic [7:0] pal_addr;
    logic [7:0] keycode;
    logic [31:0] score_bcd;
    logic [15:0] combo_bcd;
    logic [15:0] acc_bcd;
    logic bg_loaded;

    logic note_layer_select;
    logic [4:0] note_slot_select;
    logic [7:0] input_mask;
    logic [7:0] judge_fx_mask;
    logic [1:0] judge_fx_kind;
    logic [4:0] judge_fx_timer;
    logic [19:0] judge_fx_decay;
    logic [2:0] judgement_fx;
    logic [5:0] judgement_timer;
    logic [19:0] judgement_decay;

    logic [31:0] ground_note_mem [0:NOTE_SLOTS-1];
    logic [31:0] sky_note_mem [0:NOTE_SLOTS-1];
    logic [7:0] bg_mem0 [0:BG_WORDS-1];
    logic [7:0] bg_mem1 [0:BG_WORDS-1];
    logic [7:0] bg_mem2 [0:BG_WORDS-1];
    logic [7:0] bg_mem3 [0:BG_WORDS-1];
    logic [23:0] palette [0:255];

    logic clk_pix;
    logic [9:0] h_count;
    logic [9:0] v_count;
    logic active;
    logic frame_tick;
    logic [23:0] frame_counter;
    logic [16:0] bg_read_word_addr;
    logic [1:0] bg_read_phase;
    logic [7:0] bg_bank0_q;
    logic [7:0] bg_bank1_q;
    logic [7:0] bg_bank2_q;
    logic [7:0] bg_bank3_q;
    logic [7:0] bg_idx;
    logic [23:0] bg_rgb;

    // 640x480 @ 60 Hz timing with a 25 MHz pixel clock derived from 50 MHz.
    always_ff @(posedge CLK or negedge reset_n) begin
        if (!reset_n)
            clk_pix <= 1'b0;
        else
            clk_pix <= ~clk_pix;
    end
    assign VGA_CLK = clk_pix;

    always_ff @(posedge clk_pix or negedge reset_n) begin
        if (!reset_n) begin
            h_count <= 10'd0;
            v_count <= 10'd0;
            frame_counter <= 24'd0;
            frame_tick <= 1'b0;
        end else begin
            frame_tick <= 1'b0;
            if (h_count == 10'd799) begin
                h_count <= 10'd0;
                if (v_count == 10'd524) begin
                    v_count <= 10'd0;
                    frame_counter <= frame_counter + 1'b1;
                    frame_tick <= 1'b1;
                end else begin
                    v_count <= v_count + 1'b1;
                end
            end else begin
                h_count <= h_count + 1'b1;
            end
        end
    end

    assign active = (h_count < 10'd640) && (v_count < 10'd480);
    assign VGA_HS = ~((h_count >= 10'd656) && (h_count < 10'd752));
    assign VGA_VS = ~((v_count >= 10'd490) && (v_count < 10'd492));
    assign VGA_BLANK_N = active;
    assign VGA_SYNC_N = 1'b0;

    wire in_vblank = ~active;

    always_comb begin
        unique case (avs_address)
            4'd0:  avs_readdata = VERSION;
            4'd1:  avs_readdata = {26'h0, bg_lowres, game_state, overlay_enable, bg_enable, enable};
            4'd2:  avs_readdata = {30'h0, bg_loaded, in_vblank};
            4'd3:  avs_readdata = {13'h0, bg_addr};
            4'd4:  avs_readdata = 32'h0;
            4'd5:  avs_readdata = {24'h0, pal_addr};
            4'd6:  avs_readdata = 32'h0;
            4'd7:  avs_readdata = {24'h0, keycode};
            4'd8:  avs_readdata = score_bcd;
            4'd9:  avs_readdata = {16'h0, combo_bcd};
            4'd10: avs_readdata = {16'h0, acc_bcd};
            4'd11: avs_readdata = {26'h0, note_layer_select, note_slot_select};
            4'd12: avs_readdata = note_layer_select ? sky_note_mem[note_slot_select[3:0]]
                                                     : ground_note_mem[note_slot_select[3:0]];
            4'd13: avs_readdata = {24'h0, input_mask};
            4'd14: avs_readdata = {8'h0, judgement_timer, judgement_fx,
                                    judge_fx_timer, judge_fx_kind, judge_fx_mask};
            default: avs_readdata = 32'h0;
        endcase
    end

    int clear_i;

    always_ff @(posedge CLK or negedge reset_n) begin
        if (!reset_n) begin
            enable <= 1'b1;
            bg_enable <= 1'b0;
            overlay_enable <= 1'b1;
            bg_lowres <= 1'b1;
            game_state <= 2'd0;
            bg_addr <= 19'd0;
            pal_addr <= 8'd0;
            keycode <= 8'd0;
            score_bcd <= 32'h00000000;
            combo_bcd <= 16'h0000;
            acc_bcd <= 16'h0000;
            bg_loaded <= 1'b0;
            note_layer_select <= 1'b0;
            note_slot_select <= 5'd0;
            input_mask <= 8'd0;
            judge_fx_mask <= 8'd0;
            judge_fx_kind <= 2'd0;
            judge_fx_timer <= 5'd0;
            judge_fx_decay <= 20'd0;
            judgement_fx <= 3'd0;
            judgement_timer <= 6'd0;
            judgement_decay <= 20'd0;
            for (clear_i = 0; clear_i < NOTE_SLOTS; clear_i++) begin
                ground_note_mem[clear_i] <= 32'd0;
                sky_note_mem[clear_i] <= 32'd0;
            end
        end else begin
            if (judge_fx_timer != 5'd0) begin
                if (judge_fx_decay == JUDGE_FX_DECAY_TICKS) begin
                    judge_fx_timer <= judge_fx_timer - 5'd1;
                    judge_fx_decay <= 20'd0;
                end else begin
                    judge_fx_decay <= judge_fx_decay + 20'd1;
                end
            end else begin
                judge_fx_decay <= 20'd0;
            end

            if (judgement_timer != 6'd0) begin
                if (judgement_decay == JUDGE_FX_DECAY_TICKS) begin
                    judgement_timer <= judgement_timer - 6'd1;
                    judgement_decay <= 20'd0;
                end else begin
                    judgement_decay <= judgement_decay + 20'd1;
                end
            end else begin
                judgement_decay <= 20'd0;
            end

            if (avs_chipselect && avs_write) begin
                unique case (avs_address)
                    4'd1: begin
                        enable <= avs_writedata[0];
                        bg_enable <= avs_writedata[1];
                        overlay_enable <= avs_writedata[2];
                        game_state <= avs_writedata[4:3];
                        bg_lowres <= avs_writedata[5];
                    end
                    4'd3: begin
                        if (avs_writedata[18:0] < BG_PIXELS_VALUE)
                            bg_addr <= {avs_writedata[18:2], 2'b00};
                        else
                            bg_addr <= 19'd0;
                    end
                    4'd4: begin
                        if (bg_addr < BG_PIXELS_VALUE) begin
                            bg_mem0[bg_addr[18:2]] <= avs_writedata[7:0];
                            bg_mem1[bg_addr[18:2]] <= avs_writedata[15:8];
                            bg_mem2[bg_addr[18:2]] <= avs_writedata[23:16];
                            bg_mem3[bg_addr[18:2]] <= avs_writedata[31:24];
                        end
                        if (bg_addr + 19'd4 >= BG_PIXELS_VALUE) begin
                            bg_addr <= 19'd0;
                            bg_loaded <= 1'b1;
                        end else begin
                            bg_addr <= bg_addr + 19'd4;
                        end
                    end
                    4'd5: begin
                        pal_addr <= avs_writedata[7:0];
                    end
                    4'd6: begin
                        palette[pal_addr] <= avs_writedata[23:0];
                    end
                    4'd7: begin
                        keycode <= avs_writedata[7:0];
                    end
                    4'd8: score_bcd <= avs_writedata;
                    4'd9: combo_bcd <= avs_writedata[15:0];
                    4'd10: acc_bcd <= avs_writedata[15:0];
                    4'd11: begin
                        note_layer_select <= avs_writedata[5];
                        note_slot_select <= avs_writedata[4:0];
                        if (avs_writedata[8]) begin
                            for (clear_i = 0; clear_i < NOTE_SLOTS; clear_i++) begin
                                ground_note_mem[clear_i] <= 32'd0;
                                sky_note_mem[clear_i] <= 32'd0;
                            end
                        end
                    end
                    4'd12: begin
                        if (note_slot_select[4] == 1'b0) begin
                            if (note_layer_select)
                                sky_note_mem[note_slot_select[3:0]] <= avs_writedata;
                            else
                                ground_note_mem[note_slot_select[3:0]] <= avs_writedata;
                        end
                        note_slot_select <= (note_slot_select[3:0] == 4'd15) ? 5'd0 : note_slot_select + 5'd1;
                    end
                    4'd13: input_mask <= avs_writedata[7:0];
                    4'd14: begin
                        judge_fx_mask <= avs_writedata[7:0];
                        judge_fx_kind <= avs_writedata[9:8];
                        judgement_fx <= avs_writedata[12:10];
                        judge_fx_timer <= (avs_writedata[9:8] == 2'd2) ? 5'd14 :
                                          (avs_writedata[9:8] == 2'd1) ? 5'd18 : 5'd0;
                        judge_fx_decay <= 20'd0;
                        judgement_timer <= (avs_writedata[12:10] != 3'd0) ? 6'd42 : 6'd0;
                        judgement_decay <= 20'd0;
                    end
                    default: begin end
                endcase
            end
        end
    end

    wire [18:0] bg_next_addr_lowres = active ? (({10'd0, v_count[9:1]} * 19'd320) +
                                                {10'd0, h_count[9:1]}) : 19'd0;
    wire [18:0] bg_next_addr_full = active ? (({9'd0, v_count} * 19'd640) +
                                              {9'd0, h_count}) : 19'd0;
    wire [18:0] bg_next_addr = bg_lowres ? bg_next_addr_lowres : bg_next_addr_full;

    always_ff @(posedge clk_pix) begin
        bg_read_word_addr <= bg_next_addr[18:2];
        bg_read_phase <= bg_next_addr[1:0];
        bg_bank0_q <= bg_mem0[bg_read_word_addr];
        bg_bank1_q <= bg_mem1[bg_read_word_addr];
        bg_bank2_q <= bg_mem2[bg_read_word_addr];
        bg_bank3_q <= bg_mem3[bg_read_word_addr];
        unique case (bg_read_phase)
            2'd0: bg_idx <= bg_bank0_q;
            2'd1: bg_idx <= bg_bank1_q;
            2'd2: bg_idx <= bg_bank2_q;
            default: bg_idx <= bg_bank3_q;
        endcase
        bg_rgb <= palette[bg_idx];
    end

    logic [8:0] start_img_x;
    logic [7:0] start_img_y;
    logic [16:0] start_screen_addr;
    logic [7:0] start_screen_pixel;

    assign start_img_x = (h_count < 10'd640) ? h_count[9:1] : 9'd0;
    assign start_img_y = (v_count < 10'd480) ? v_count[8:1] : 8'd0;
    assign start_screen_addr = {9'd0, start_img_y} * 17'd320 + {8'd0, start_img_x};

    start_screen_rom start_screen (
        .clk(clk_pix),
        .addr(start_screen_addr),
        .pixel(start_screen_pixel)
    );

    function automatic int abs_i(input int value);
        begin
            abs_i = (value < 0) ? -value : value;
        end
    endfunction

    function automatic bit in_box(input int x, input int y, input int l, input int t, input int r, input int b);
        begin
            in_box = (x >= l) && (x < r) && (y >= t) && (y < b);
        end
    endfunction

    function automatic int ground_edge(input int lane_edge, input int y);
        int bottom_left;
        int bottom_width;
        int top_left;
        int top_width;
        int dy;
        int width;
        begin
            // Perspective follows vga_optimized1, widened for the game_version field art.
            bottom_left  = -32;
            bottom_width = 704;
            top_left     = 286;
            top_width    = 68;
            dy = y - FIELD_TOP;
            if (dy < 0) dy = 0;
            if (dy > FIELD_BOTTOM - FIELD_TOP) dy = FIELD_BOTTOM - FIELD_TOP;
            width = top_width + ((bottom_width - top_width) * dy) / (FIELD_BOTTOM - FIELD_TOP);
            ground_edge = top_left + ((bottom_left - top_left) * dy) / (FIELD_BOTTOM - FIELD_TOP)
                        + lane_edge * width / 4;
        end
    endfunction

    function automatic bit in_ground_lane(input int lane_idx, input int x, input int y);
        int xl;
        int xr;
        begin
            xl = ground_edge(lane_idx, y);
            xr = ground_edge(lane_idx + 1, y);
            in_ground_lane = (y >= FIELD_TOP) && (y <= FIELD_BOTTOM) && (x >= xl) && (x < xr);
        end
    endfunction

    function automatic int sky_left(input int y);
        int dy;
        begin
            dy = y - SKY_TOP;
            if (dy < 0) dy = 0;
            if (dy > SKY_BOTTOM - SKY_TOP) dy = SKY_BOTTOM - SKY_TOP;
            sky_left = 158 + ((88 - 158) * dy) / (SKY_BOTTOM - SKY_TOP)
                     - (dy * ((SKY_BOTTOM - SKY_TOP) - dy)) / ((SKY_BOTTOM - SKY_TOP) * 2);
        end
    endfunction

    function automatic int sky_right(input int y);
        int dy;
        begin
            dy = y - SKY_TOP;
            if (dy < 0) dy = 0;
            if (dy > SKY_BOTTOM - SKY_TOP) dy = SKY_BOTTOM - SKY_TOP;
            sky_right = 482 + ((552 - 482) * dy) / (SKY_BOTTOM - SKY_TOP)
                      + (dy * ((SKY_BOTTOM - SKY_TOP) - dy)) / ((SKY_BOTTOM - SKY_TOP) * 2);
        end
    endfunction

    function automatic int sky_edge(input int lane_edge, input int y);
        int left;
        int width;
        begin
            left = sky_left(y);
            width = sky_right(y) - left;
            sky_edge = left + lane_edge * width / 4;
        end
    endfunction

    function automatic int sky_center(input int lane_idx, input int y);
        begin
            sky_center = (sky_edge(lane_idx, y) + sky_edge(lane_idx + 1, y)) / 2;
        end
    endfunction

    function automatic bit in_sky_lane(input int lane_idx, input int x, input int y);
        int xl;
        int xr;
        begin
            xl = sky_edge(lane_idx, y);
            xr = sky_edge(lane_idx + 1, y);
            in_sky_lane = (y >= SKY_TOP) && (y <= SKY_BOTTOM) && (x >= xl) && (x < xr);
        end
    endfunction

    function automatic [6:0] seven_segments(input logic [3:0] d);
        begin
            unique case (d)
                4'd0: seven_segments = 7'b1110111;
                4'd1: seven_segments = 7'b0010010;
                4'd2: seven_segments = 7'b1011101;
                4'd3: seven_segments = 7'b1011011;
                4'd4: seven_segments = 7'b0111010;
                4'd5: seven_segments = 7'b1101011;
                4'd6: seven_segments = 7'b1101111;
                4'd7: seven_segments = 7'b1010010;
                4'd8: seven_segments = 7'b1111111;
                4'd9: seven_segments = 7'b1111011;
                default: seven_segments = 7'b0000000;
            endcase
        end
    endfunction

    function automatic bit digit_pixel(input int x, input int y, input int ox, input int oy,
                                       input int scale, input logic [3:0] digit);
        int lx;
        int ly;
        int thick;
        int len;
        logic [6:0] seg;
        begin
            lx = x - ox;
            ly = y - oy;
            thick = scale;
            len = 5 * scale;
            seg = seven_segments(digit);
            digit_pixel = 1'b0;
            if ((lx >= 0) && (ly >= 0) && (lx < 6 * scale) && (ly < 3 * thick + 2 * len)) begin
                if (seg[6] && in_box(lx, ly, thick, 0, thick + 4 * scale, thick)) digit_pixel = 1'b1;
                if (seg[5] && in_box(lx, ly, 0, thick, thick, thick + len)) digit_pixel = 1'b1;
                if (seg[4] && in_box(lx, ly, thick + 4 * scale, thick, thick + 5 * scale, thick + len)) digit_pixel = 1'b1;
                if (seg[3] && in_box(lx, ly, thick, thick + len, thick + 4 * scale, 2 * thick + len)) digit_pixel = 1'b1;
                if (seg[2] && in_box(lx, ly, 0, 2 * thick + len, thick, 2 * thick + 2 * len)) digit_pixel = 1'b1;
                if (seg[1] && in_box(lx, ly, thick + 4 * scale, 2 * thick + len, thick + 5 * scale, 2 * thick + 2 * len)) digit_pixel = 1'b1;
                if (seg[0] && in_box(lx, ly, thick, 2 * thick + 2 * len, thick + 4 * scale, 3 * thick + 2 * len)) digit_pixel = 1'b1;
            end
        end
    endfunction

    function automatic bit bcd_pixel(input int x, input int y, input int ox, input int oy,
                                     input int scale, input logic [31:0] value_bcd, input int digits);
        int d;
        int xpos;
        int shift;
        begin
            bcd_pixel = 1'b0;
            xpos = ox;
            for (d = 0; d < digits; d++) begin
                shift = (digits - 1 - d) * 4;
                if (digit_pixel(x, y, xpos, oy, scale, value_bcd[shift +: 4]))
                    bcd_pixel = 1'b1;
                xpos = xpos + 10 * scale;
            end
        end
    endfunction

    function automatic logic [4:0] glyph_row(input int glyph, input int row);
        begin
            glyph_row = 5'b00000;
            unique case (glyph)
                1: begin // P
                    unique case (row)
                        0: glyph_row = 5'b11110;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b11110;
                        4: glyph_row = 5'b10000;
                        5: glyph_row = 5'b10000;
                        6: glyph_row = 5'b10000;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                2: begin // U
                    unique case (row)
                        0: glyph_row = 5'b10001;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b10001;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b01110;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                3: begin // R
                    unique case (row)
                        0: glyph_row = 5'b11110;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b11110;
                        4: glyph_row = 5'b10100;
                        5: glyph_row = 5'b10010;
                        6: glyph_row = 5'b10001;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                4: begin // E
                    unique case (row)
                        0: glyph_row = 5'b11111;
                        1: glyph_row = 5'b10000;
                        2: glyph_row = 5'b10000;
                        3: glyph_row = 5'b11110;
                        4: glyph_row = 5'b10000;
                        5: glyph_row = 5'b10000;
                        6: glyph_row = 5'b11111;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                5: begin // G
                    unique case (row)
                        0: glyph_row = 5'b01111;
                        1: glyph_row = 5'b10000;
                        2: glyph_row = 5'b10000;
                        3: glyph_row = 5'b10011;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b01111;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                6: begin // O
                    unique case (row)
                        0: glyph_row = 5'b01110;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b10001;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b01110;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                7: begin // D
                    unique case (row)
                        0: glyph_row = 5'b11110;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b10001;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b11110;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                8: begin // B
                    unique case (row)
                        0: glyph_row = 5'b11110;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b11110;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b11110;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                9: begin // A
                    unique case (row)
                        0: glyph_row = 5'b01110;
                        1: glyph_row = 5'b10001;
                        2: glyph_row = 5'b10001;
                        3: glyph_row = 5'b11111;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b10001;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                10: begin // M
                    unique case (row)
                        0: glyph_row = 5'b10001;
                        1: glyph_row = 5'b11011;
                        2: glyph_row = 5'b10101;
                        3: glyph_row = 5'b10101;
                        4: glyph_row = 5'b10001;
                        5: glyph_row = 5'b10001;
                        6: glyph_row = 5'b10001;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                11: begin // I
                    unique case (row)
                        0: glyph_row = 5'b11111;
                        1: glyph_row = 5'b00100;
                        2: glyph_row = 5'b00100;
                        3: glyph_row = 5'b00100;
                        4: glyph_row = 5'b00100;
                        5: glyph_row = 5'b00100;
                        6: glyph_row = 5'b11111;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                12: begin // S
                    unique case (row)
                        0: glyph_row = 5'b01111;
                        1: glyph_row = 5'b10000;
                        2: glyph_row = 5'b10000;
                        3: glyph_row = 5'b01110;
                        4: glyph_row = 5'b00001;
                        5: glyph_row = 5'b00001;
                        6: glyph_row = 5'b11110;
                        default: glyph_row = 5'b00000;
                    endcase
                end
                default: glyph_row = 5'b00000;
            endcase
        end
    endfunction

    function automatic bit glyph_pixel(input int x, input int y, input int ox, input int oy,
                                       input int scale, input int glyph);
        int lx;
        int ly;
        int col;
        int row;
        logic [4:0] bits;
        begin
            lx = x - ox;
            ly = y - oy;
            glyph_pixel = 1'b0;
            if (lx >= 0 && ly >= 0 && lx < 5 * scale && ly < 7 * scale) begin
                col = lx / scale;
                row = ly / scale;
                bits = glyph_row(glyph, row);
                glyph_pixel = bits[4 - col];
            end
        end
    endfunction

    function automatic bit word4_pixel(input int x, input int y, input int ox, input int oy,
                                       input int scale, input int g0, input int g1,
                                       input int g2, input int g3);
        begin
            word4_pixel = glyph_pixel(x, y, ox, oy, scale, g0) ||
                          glyph_pixel(x, y, ox + 6 * scale, oy, scale, g1) ||
                          glyph_pixel(x, y, ox + 12 * scale, oy, scale, g2) ||
                          glyph_pixel(x, y, ox + 18 * scale, oy, scale, g3);
        end
    endfunction

    function automatic bit in_note_diamond(input int x, input int y, input int cx, input int cy, input int rx, input int ry);
        begin
            in_note_diamond = (abs_i(x - cx) * ry + abs_i(y - cy) * rx) <= (rx * ry);
        end
    endfunction

    function automatic [7:0] add_sat(input [7:0] a, input [7:0] b);
        begin
            add_sat = (a > 8'hff - b) ? 8'hff : a + b;
        end
    endfunction

    function automatic [23:0] rgb332_to_rgb(input logic [7:0] pixel);
        begin
            rgb332_to_rgb = {
                {pixel[7:5], pixel[7:5], 2'b00},
                {pixel[4:2], pixel[4:2], 2'b00},
                {pixel[1:0], pixel[1:0], pixel[1:0], pixel[1:0]}
            };
        end
    endfunction

    function automatic [7:0] legacy_key_mask(input logic [7:0] key);
        begin
            unique case (key)
                8'h1D: legacy_key_mask = 8'b0000_0001; // Z
                8'h1B: legacy_key_mask = 8'b0000_0010; // X
                8'h06: legacy_key_mask = 8'b0000_0100; // C
                8'h19: legacy_key_mask = 8'b0000_1000; // V
                8'h04: legacy_key_mask = 8'b0001_0000; // A
                8'h16: legacy_key_mask = 8'b0010_0000; // S
                8'h07: legacy_key_mask = 8'b0100_0000; // D
                8'h09: legacy_key_mask = 8'b1000_0000; // F
                default: legacy_key_mask = 8'd0;
            endcase
        end
    endfunction

    logic [7:0] r_next;
    logic [7:0] g_next;
    logic [7:0] b_next;
    logic [7:0] active_input_mask;
    logic [31:0] note_word;
    logic note_valid;
    logic note_hold;
    logic [1:0] note_type;
    int px;
    int py;
    int lane;
    int slot;
    int note_lane;
    int note_y;
    int note_h;
    int gx;
    int sx;
    int cx;
    int xl;
    int xr;
    int note_w;
    int note_ry;

    always_comb begin
        px = h_count;
        py = v_count;
        lane = 0;
        slot = 0;
        note_word = 32'd0;
        note_valid = 1'b0;
        note_hold = 1'b0;
        note_type = 2'd0;
        note_lane = 0;
        note_y = 0;
        note_h = 0;
        gx = 0;
        sx = 0;
        cx = 0;
        xl = 0;
        xr = 0;
        note_w = 0;
        note_ry = 0;
        active_input_mask = input_mask | legacy_key_mask(keycode);
        r_next = bg_enable ? bg_rgb[23:16] : 8'd8;
        g_next = bg_enable ? bg_rgb[15:8] : 8'd12;
        b_next = bg_enable ? bg_rgb[7:0] : 8'd28;

        if (!enable || !active) begin
            r_next = 8'd0;
            g_next = 8'd0;
            b_next = 8'd0;
        end else if (overlay_enable) begin
            for (lane = 0; lane < 4; lane++) begin
                if (in_ground_lane(lane, px, py)) begin
                    // Alternate between transparent background and a deeper #DCDCE0 cell.
                    if (((lane + ((py - FIELD_TOP) / 32)) & 1) != 0) begin
                        r_next = 8'd220;
                        g_next = 8'd220;
                        b_next = 8'd224;
                    end
                end
                if (active_input_mask[lane] && in_ground_lane(lane, px, py)) begin
                    r_next = add_sat(r_next, 8'd28);
                    g_next = add_sat(g_next, 8'd42);
                    b_next = add_sat(b_next, 8'd66);
                end
            end

            for (lane = 0; lane <= 4; lane++) begin
                gx = ground_edge(lane, py);
                if (py >= FIELD_TOP && py <= FIELD_BOTTOM && abs_i(px - gx) <= 1) begin
                    r_next = 8'd136;
                    g_next = 8'd173;
                    b_next = 8'd166;
                end
                sx = sky_edge(lane, py);
                if (py >= SKY_TOP && py <= SKY_BOTTOM && abs_i(px - sx) <= 1) begin
                    r_next = 8'd126;
                    g_next = 8'd128;
                    b_next = 8'd246;
                end
            end

            if (abs_i(py - JUDGE_Y) <= 2 &&
                px >= ground_edge(0, py) && px <= ground_edge(4, py)) begin
                r_next = 8'd136;
                g_next = 8'd173;
                b_next = 8'd166;
            end

            if (py >= SKY_TOP && py <= SKY_BOTTOM && px >= sky_edge(0, py) && px <= sky_edge(4, py)) begin
                r_next = add_sat(r_next, 8'd18);
                b_next = add_sat(b_next, 8'd26);
            end
            for (lane = 0; lane < 4; lane++) begin
                if (active_input_mask[lane + 4] && in_sky_lane(lane, px, py)) begin
                    r_next = add_sat(r_next, 8'd36);
                    g_next = add_sat(g_next, 8'd24);
                    b_next = add_sat(b_next, 8'd78);
                end
            end
            if (abs_i(py - SKY_HIT_Y) <= 1 && px >= sky_edge(0, py) && px <= sky_edge(4, py)) begin
                r_next = 8'd120;
                g_next = 8'd234;
                b_next = 8'd255;
            end

            // The old procedural demo notes used frame_counter here. They are kept
            // out of the active path so software-loaded CHART16.BIN drives reality.

            for (slot = 0; slot < NOTE_SLOTS; slot++) begin
                note_word  = ground_note_mem[slot];
                note_valid = note_word[31];
                note_hold  = note_word[30];
                note_type  = note_word[29:28];
                note_lane  = note_word[27:24];
                note_y     = note_word[23:14];
                note_h     = note_word[13:4];
                if (note_valid && note_lane < 4) begin
                    if (note_hold && py >= note_y - note_h && py <= note_y) begin
                        xl = ground_edge(note_lane, py) + 5;
                        xr = ground_edge(note_lane + 1, py) - 5;
                        if (px >= xl && px < xr) begin
                            // Hold tails are intentionally neutral so note heads
                            // and judgement feedback stay visually dominant.
                            r_next = 8'd204;
                            g_next = 8'd204;
                            b_next = 8'd210;
                        end
                    end
                    xl = ground_edge(note_lane, note_y) + 5;
                    xr = ground_edge(note_lane + 1, note_y) - 5;
                    cx = (xl + xr) / 2;
                    note_w = (xr - xl) / 2;
                    note_ry = 13;
                    if (in_note_diamond(px, py, cx, note_y, note_w, note_ry)) begin
                        unique case (note_type)
                            2'd1: begin r_next = 8'd255; g_next = 8'd146; b_next = 8'd86; end
                            2'd2: begin r_next = 8'd255; g_next = 8'd230; b_next = 8'd106; end
                            default: begin r_next = 8'd78; g_next = 8'd218; b_next = 8'd255; end
                        endcase
                    end
                end
            end

            for (slot = 0; slot < NOTE_SLOTS; slot++) begin
                note_word  = sky_note_mem[slot];
                note_valid = note_word[31];
                note_hold  = note_word[30];
                note_type  = note_word[29:28];
                note_lane  = note_word[27:24];
                note_y     = note_word[23:14];
                note_h     = note_word[13:4];
                if (note_valid && note_lane < 4) begin
                    if (note_hold && py >= note_y - note_h && py <= note_y) begin
                        cx = sky_center(note_lane, py);
                        if (abs_i(px - cx) <= 9) begin
                            r_next = 8'd204;
                            g_next = 8'd204;
                            b_next = 8'd210;
                        end
                        if (abs_i(px - cx) <= 2) begin
                            r_next = 8'd220;
                            g_next = 8'd220;
                            b_next = 8'd224;
                        end
                    end
                    cx = sky_center(note_lane, note_y);
                    if (in_note_diamond(px, py, cx, note_y, 38, 14)) begin
                        unique case (note_type)
                            2'd1: begin r_next = 8'd255; g_next = 8'd104; b_next = 8'd212; end
                            2'd2: begin r_next = 8'd186; g_next = 8'd255; b_next = 8'd144; end
                            default: begin r_next = 8'd190; g_next = 8'd118; b_next = 8'd255; end
                        endcase
                    end
                end
            end

            for (lane = 0; lane < 4; lane++) begin
                if (active_input_mask[lane]) begin
                    cx = (ground_edge(lane, JUDGE_Y) + ground_edge(lane + 1, JUDGE_Y)) / 2;
                    if (in_note_diamond(px, py, cx, JUDGE_Y, 42, 18)) begin
                        r_next = add_sat(r_next, 8'd90);
                        g_next = add_sat(g_next, 8'd180);
                        b_next = 8'd255;
                    end
                end
                if (active_input_mask[lane + 4]) begin
                    cx = sky_center(lane, SKY_HIT_Y);
                    if (in_note_diamond(px, py, cx, SKY_HIT_Y, 38, 17)) begin
                        r_next = add_sat(r_next, 8'd190);
                        g_next = add_sat(g_next, 8'd118);
                        b_next = 8'd255;
                    end
                end
            end

            if (judge_fx_timer != 5'd0) begin
                for (lane = 0; lane < 4; lane++) begin
                    if (judge_fx_mask[lane]) begin
                        cx = (ground_edge(lane, JUDGE_Y) + ground_edge(lane + 1, JUDGE_Y)) / 2;
                        if (in_note_diamond(px, py, cx, JUDGE_Y, 58, 24)) begin
                            if (judge_fx_kind == 2'd2) begin
                                r_next = 8'd255;
                                g_next = 8'd84;
                                b_next = 8'd98;
                            end else begin
                                r_next = 8'd255;
                                g_next = 8'd255;
                                b_next = 8'd180;
                            end
                        end
                    end
                    if (judge_fx_mask[lane + 4]) begin
                        cx = sky_center(lane, SKY_HIT_Y);
                        if (in_note_diamond(px, py, cx, SKY_HIT_Y, 50, 22)) begin
                            if (judge_fx_kind == 2'd2) begin
                                r_next = 8'd255;
                                g_next = 8'd84;
                                b_next = 8'd132;
                            end else begin
                                r_next = 8'd220;
                                g_next = 8'd180;
                                b_next = 8'd255;
                            end
                        end
                    end
                end
            end

            if (in_box(px, py, 14, 12, 252, 54) || in_box(px, py, 388, 12, 626, 54)) begin
                r_next = r_next >> 1;
                g_next = g_next >> 1;
                b_next = b_next >> 1;
            end
            if (bcd_pixel(px, py, 26, 18, 2, score_bcd, 8)) begin
                r_next = 8'd238;
                g_next = 8'd248;
                b_next = 8'd255;
            end
            if (bcd_pixel(px, py, 430, 18, 2, {16'd0, combo_bcd}, 4)) begin
                r_next = 8'd255;
                g_next = 8'd234;
                b_next = 8'd120;
            end
            if (bcd_pixel(px, py, 526, 18, 2, {16'd0, acc_bcd}, 4)) begin
                r_next = 8'd160;
                g_next = 8'd255;
                b_next = 8'd194;
            end

            if ((game_state == 2'd1) && (judgement_timer != 6'd0)) begin
                unique case (judgement_fx)
                    3'd1: begin
                        if (word4_pixel(px, py, 78, 352, 4, 1, 2, 3, 4)) begin
                            r_next = 8'd214; g_next = 8'd122; b_next = 8'd238;
                        end
                    end
                    3'd2: begin
                        if (word4_pixel(px, py, 78, 352, 4, 5, 6, 6, 7)) begin
                            r_next = 8'd100; g_next = 8'd220; b_next = 8'd255;
                        end
                    end
                    3'd3: begin
                        if (word4_pixel(px, py, 78, 352, 4, 8, 9, 7, 0)) begin
                            r_next = 8'd255; g_next = 8'd210; b_next = 8'd80;
                        end
                    end
                    3'd4: begin
                        if (word4_pixel(px, py, 78, 352, 4, 10, 11, 12, 12)) begin
                            r_next = 8'd255; g_next = 8'd118; b_next = 8'd170;
                        end
                    end
                    default: begin end
                endcase
            end

            if ((game_state == 2'd1) && (combo_bcd != 16'd0)) begin
                if (bcd_pixel(px, py, 282, 276, 5, {16'd0, combo_bcd}, 3)) begin
                    r_next = 8'd130;
                    g_next = 8'd78;
                    b_next = 8'd150;
                end
            end

            // Match vga_optimized1 layering: idle/start is drawn last, so no
            // score or note overlay leaks out before Nios switches to playing.
            if (game_state == 2'd0) begin
                {r_next, g_next, b_next} = rgb332_to_rgb(start_screen_pixel);
            end
        end
    end

    always_ff @(posedge clk_pix or negedge reset_n) begin
        if (!reset_n) begin
            VGA_R <= 8'd0;
            VGA_G <= 8'd0;
            VGA_B <= 8'd0;
        end else begin
            VGA_R <= r_next;
            VGA_G <= g_next;
            VGA_B <= b_next;
        end
    end

endmodule
