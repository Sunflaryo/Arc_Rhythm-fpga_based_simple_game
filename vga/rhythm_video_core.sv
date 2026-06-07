// Cinematic two-layer rhythm-game VGA renderer.
// Note word format:
//   bit 31      valid
//   bit 30      hold/body enabled
//   bits 29:28  note type/color
//   bits 27:24  lane index
//   bits 23:14  note y center, VGA pixels
//   bits 13:4   hold height/body length, pixels
//   bits 3:0    reserved
module rhythm_video_core #(
    parameter int GROUND_SLOTS = 16,
    parameter int SKY_SLOTS    = 16
) (
    input  logic        clk_pix,
    input  logic        reset,
    input  logic [9:0]  pix_x,
    input  logic [9:0]  pix_y,
    input  logic        active,

    input  logic [1:0]  game_state,      // 0 menu, 1 playing, 2 result, 3 pause
    input  logic [2:0]  bg_select,
    input  logic [31:0] score,
    input  logic [15:0] combo,
    input  logic [15:0] accuracy_x100,
    input  logic [7:0]  ground_hit_fx,
    input  logic [7:0]  sky_hit_fx,
    input  logic [9:0]  mouse_x,
    input  logic [9:0]  mouse_y,
    input  logic        mouse_show,
    input  logic [GROUND_SLOTS*32-1:0] ground_note_flat,
    input  logic [SKY_SLOTS*32-1:0]    sky_note_flat,

    output logic [7:0]  vga_r,
    output logic [7:0]  vga_g,
    output logic [7:0]  vga_b
);
    localparam int FIELD_TOP    = 118;
    localparam int FIELD_BOTTOM = 470;
    localparam int JUDGE_Y      = 408;
    localparam int SKY_TOP      = 46;
    localparam int SKY_BOTTOM   = 194;
    localparam int SKY_HIT_Y    = 178;

    typedef struct packed {
        logic [7:0] r;
        logic [7:0] g;
        logic [7:0] b;
    } rgb_t;

    function automatic rgb_t rgb(input [7:0] r, input [7:0] g, input [7:0] b);
        begin
            rgb.r = r;
            rgb.g = g;
            rgb.b = b;
        end
    endfunction

    function automatic rgb_t add_rgb(input rgb_t a, input rgb_t b);
        begin
            add_rgb.r = (a.r > 8'hff - b.r) ? 8'hff : a.r + b.r;
            add_rgb.g = (a.g > 8'hff - b.g) ? 8'hff : a.g + b.g;
            add_rgb.b = (a.b > 8'hff - b.b) ? 8'hff : a.b + b.b;
        end
    endfunction

    function automatic rgb_t mix_half(input rgb_t a, input rgb_t b);
        begin
            mix_half.r = {1'b0, a.r[7:1]} + {1'b0, b.r[7:1]};
            mix_half.g = {1'b0, a.g[7:1]} + {1'b0, b.g[7:1]};
            mix_half.b = {1'b0, a.b[7:1]} + {1'b0, b.b[7:1]};
        end
    endfunction

    function automatic int abs_i(input int v);
        begin
            abs_i = (v < 0) ? -v : v;
        end
    endfunction

    function automatic int ground_edge(input int lane_edge, input int y);
        int bottom_left;
        int bottom_width;
        int top_left;
        int top_width;
        int dy;
        begin
            bottom_left  = 96;
            bottom_width = 448;
            top_left     = 252;
            top_width    = 136;
            dy = y - FIELD_TOP;
            if (dy < 0) dy = 0;
            if (dy > FIELD_BOTTOM - FIELD_TOP) dy = FIELD_BOTTOM - FIELD_TOP;
            ground_edge = top_left + ((bottom_left - top_left) * dy) / (FIELD_BOTTOM - FIELD_TOP)
                        + lane_edge * (top_width + ((bottom_width - top_width) * dy) / (FIELD_BOTTOM - FIELD_TOP)) / 4;
        end
    endfunction

    function automatic bit in_ground_lane(input int lane, input int x, input int y);
        int xl;
        int xr;
        begin
            xl = ground_edge(lane, y);
            xr = ground_edge(lane + 1, y);
            in_ground_lane = (y >= FIELD_TOP) && (y <= FIELD_BOTTOM) && (x >= xl) && (x < xr);
        end
    endfunction

    function automatic bit near_ground_line(input int lane_edge, input int x, input int y);
        int xe;
        begin
            xe = ground_edge(lane_edge, y);
            near_ground_line = (y >= FIELD_TOP) && (y <= FIELD_BOTTOM) && (abs_i(x - xe) <= 1);
        end
    endfunction

    function automatic int sky_left(input int y);
        int dy;
        int span;
        int curve;
        begin
            span = SKY_BOTTOM - SKY_TOP;
            dy = y - SKY_TOP;
            if (dy < 0) dy = 0;
            if (dy > span) dy = span;
            curve = (dy * (span - dy)) / (span + span);
            sky_left = 158 + ((88 - 158) * dy) / span - curve;
        end
    endfunction

    function automatic int sky_right(input int y);
        int dy;
        int span;
        int curve;
        begin
            span = SKY_BOTTOM - SKY_TOP;
            dy = y - SKY_TOP;
            if (dy < 0) dy = 0;
            if (dy > span) dy = span;
            curve = (dy * (span - dy)) / (span + span);
            sky_right = 482 + ((552 - 482) * dy) / span + curve;
        end
    endfunction

    function automatic int sky_edge(input int lane_edge, input int y);
        int l;
        int w;
        begin
            l = sky_left(y);
            w = sky_right(y) - l;
            sky_edge = l + lane_edge * w / 4;
        end
    endfunction

    function automatic int sky_center(input int lane, input int y);
        begin
            sky_center = (sky_edge(lane, y) + sky_edge(lane + 1, y)) / 2;
        end
    endfunction

    function automatic bit in_sky_track(input int x, input int y);
        begin
            in_sky_track = (y >= SKY_TOP) && (y <= SKY_BOTTOM) &&
                           (x >= sky_edge(0, y)) && (x < sky_edge(4, y));
        end
    endfunction

    function automatic bit in_sky_lane(input int lane, input int x, input int y);
        int xl;
        int xr;
        begin
            xl = sky_edge(lane, y);
            xr = sky_edge(lane + 1, y);
            in_sky_lane = (y >= SKY_TOP) && (y <= SKY_BOTTOM) && (x >= xl) && (x < xr);
        end
    endfunction

    function automatic bit near_sky_line(input int lane_edge, input int x, input int y);
        int xe;
        begin
            xe = sky_edge(lane_edge, y);
            near_sky_line = (y >= SKY_TOP) && (y <= SKY_BOTTOM) && (abs_i(x - xe) <= 1);
        end
    endfunction

    function automatic bit in_box(input int x, input int y, input int l, input int t, input int r, input int b);
        begin
            in_box = (x >= l) && (x < r) && (y >= t) && (y < b);
        end
    endfunction

    function automatic bit in_note_diamond(input int x, input int y, input int cx, input int cy, input int rx, input int ry);
        begin
            in_note_diamond = ((abs_i(x - cx) * ry + abs_i(y - cy) * rx) <= (rx * ry));
        end
    endfunction

    function automatic [6:0] seven_segments(input [3:0] d);
        begin
            unique case (d)
                4'd0: seven_segments = 7'b1111110;
                4'd1: seven_segments = 7'b0110000;
                4'd2: seven_segments = 7'b1101101;
                4'd3: seven_segments = 7'b1111001;
                4'd4: seven_segments = 7'b0110011;
                4'd5: seven_segments = 7'b1011011;
                4'd6: seven_segments = 7'b1011111;
                4'd7: seven_segments = 7'b1110000;
                4'd8: seven_segments = 7'b1111111;
                4'd9: seven_segments = 7'b1111011;
                default: seven_segments = 7'b0000001;
            endcase
        end
    endfunction

    function automatic bit digit_pixel(
        input int x, input int y, input int ox, input int oy, input int scale, input [3:0] digit
    );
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
            if ((lx >= 0) && (ly >= 0) && (lx < 4*scale + thick) && (ly < 2*len + thick)) begin
                if (seg[6] && in_box(lx, ly, thick, 0, thick + 4*scale, thick)) digit_pixel = 1'b1;
                if (seg[5] && in_box(lx, ly, 0, thick, thick, thick + len)) digit_pixel = 1'b1;
                if (seg[4] && in_box(lx, ly, thick + 4*scale, thick, thick + 5*scale, thick + len)) digit_pixel = 1'b1;
                if (seg[3] && in_box(lx, ly, thick, thick + len, thick + 4*scale, 2*thick + len)) digit_pixel = 1'b1;
                if (seg[2] && in_box(lx, ly, 0, 2*thick + len, thick, 2*thick + 2*len)) digit_pixel = 1'b1;
                if (seg[1] && in_box(lx, ly, thick + 4*scale, 2*thick + len, thick + 5*scale, 2*thick + 2*len)) digit_pixel = 1'b1;
                if (seg[0] && in_box(lx, ly, thick, 2*thick + 2*len, thick + 4*scale, 3*thick + 2*len)) digit_pixel = 1'b1;
            end
        end
    endfunction

    function automatic bit bcd_pixel(
        input int x, input int y, input int ox, input int oy, input int scale, input [31:0] value_bcd, input int digits
    );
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
                xpos = xpos + 7 * scale;
            end
        end
    endfunction

    rgb_t color;
    rgb_t bg;
    int px;
    int py;
    int lane;
    int slot;
    int note_lane;
    int note_y;
    int note_h;
    int cx;
    int xl;
    int xr;
    int note_w;
    int arc_offset;
    logic [31:0] note_word;
    logic note_valid;
    logic note_hold;
    logic [1:0] note_type;

    always @(*) begin
        px = pix_x;
        py = pix_y;
        lane = 0;
        slot = 0;
        note_lane = 0;
        note_y = 0;
        note_h = 0;
        cx = 0;
        xl = 0;
        xr = 0;
        note_w = 0;
        arc_offset = 0;
        note_word = 32'd0;
        note_valid = 1'b0;
        note_hold = 1'b0;
        note_type = 2'd0;

        unique case (bg_select)
            3'd1: bg = rgb(8'd12 + py[9:3], 8'd18 + pix_x[9:5], 8'd42 + py[9:2]);
            3'd2: bg = rgb(8'd26 + pix_x[9:4], 8'd12 + py[9:4], 8'd28 + py[9:3]);
            default: bg = rgb(8'd8 + py[9:4], 8'd10 + pix_x[9:5], 8'd26 + py[9:3]);
        endcase
        color = bg;

        if (!active) begin
            color = rgb(8'd0, 8'd0, 8'd0);
        end else begin
            // Stylized background stars and horizon bands.
            if (((px * 13 + py * 7) & 10'h1ff) == 10'h03)
                color = add_rgb(color, rgb(8'd60, 8'd74, 8'd98));
            if ((py >= 74) && (py < FIELD_TOP))
                color = add_rgb(color, rgb(8'd18, 8'd12, 8'd32));
            if (in_box(px, py, 0, FIELD_TOP - 6, 640, FIELD_TOP + 2))
                color = add_rgb(color, rgb(8'd44, 8'd72, 8'd110));
            if (in_box(px, py, 0, JUDGE_Y - 2, 640, JUDGE_Y + 2))
                color = add_rgb(color, rgb(8'd98, 8'd210, 8'd255));

            // Ground play field.
            if ((py >= FIELD_TOP) && (py <= FIELD_BOTTOM) &&
                (px >= ground_edge(0, py)) && (px < ground_edge(4, py))) begin
                color = mix_half(color, rgb(8'd14, 8'd22, 8'd44));
                for (lane = 0; lane < 4; lane++) begin
                    if (in_ground_lane(lane, px, py) && (((lane ^ (py >> 5)) & 1) == 0))
                        color = add_rgb(color, rgb(8'd4, 8'd7, 8'd14));
                end
            end
            for (lane = 0; lane <= 4; lane++) begin
                if (near_ground_line(lane, px, py))
                    color = add_rgb(color, rgb(8'd52, 8'd88, 8'd142));
            end

            // Curved sky track, matching A/S/D/F.
            if (in_sky_track(px, py)) begin
                color = mix_half(color, rgb(8'd30, 8'd24, 8'd66));
                for (lane = 0; lane < 4; lane++) begin
                    if (in_sky_lane(lane, px, py) && (((lane + (py >> 4)) & 1) == 0))
                        color = add_rgb(color, rgb(8'd10, 8'd10, 8'd24));
                end
            end
            for (lane = 0; lane <= 4; lane++) begin
                if (near_sky_line(lane, px, py))
                    color = add_rgb(color, rgb(8'd96, 8'd126, 8'd224));
            end
            if (((abs_i(py - SKY_TOP) <= 1) || (abs_i(py - SKY_BOTTOM) <= 1)) &&
                (px >= sky_edge(0, py)) && (px < sky_edge(4, py)))
                color = add_rgb(color, rgb(8'd138, 8'd114, 8'd236));
            if ((abs_i(py - SKY_HIT_Y) <= 1) &&
                (px >= sky_edge(0, py)) && (px < sky_edge(4, py)))
                color = add_rgb(color, rgb(8'd98, 8'd220, 8'd255));

            // Ground hit flashes.
            for (lane = 0; lane < 4; lane++) begin
                if (ground_hit_fx[lane]) begin
                    cx = (ground_edge(lane, JUDGE_Y) + ground_edge(lane + 1, JUDGE_Y)) / 2;
                    if (in_note_diamond(px, py, cx, JUDGE_Y, 42, 18))
                        color = add_rgb(color, rgb(8'd90, 8'd180, 8'd255));
                end
            end

            // Sky hit flashes.
            for (lane = 0; lane < 4; lane++) begin
                if (sky_hit_fx[lane]) begin
                    cx = sky_center(lane, SKY_HIT_Y);
                    if (in_note_diamond(px, py, cx, SKY_HIT_Y, 38, 17))
                        color = add_rgb(color, rgb(8'd190, 8'd118, 8'd255));
                end
            end

            // Ground notes and hold bodies.
            for (slot = 0; slot < GROUND_SLOTS; slot++) begin
                note_word  = ground_note_flat[slot*32 +: 32];
                note_valid = note_word[31];
                note_hold  = note_word[30];
                note_type  = note_word[29:28];
                note_lane  = note_word[27:24];
                note_y     = note_word[23:14];
                note_h     = note_word[13:4];
                if (note_valid && (note_lane < 4)) begin
                    if (note_hold) begin
                        if ((py >= note_y - note_h) && (py <= note_y)) begin
                            xl = ground_edge(note_lane, py) + 5;
                            xr = ground_edge(note_lane + 1, py) - 5;
                            if ((px >= xl) && (px < xr))
                                color = add_rgb(color, rgb(8'd20, 8'd92, 8'd124));
                        end
                    end
                    xl = ground_edge(note_lane, note_y) + 5;
                    xr = ground_edge(note_lane + 1, note_y) - 5;
                    cx = (xl + xr) / 2;
                    note_w = (xr - xl) / 2;
                    if (in_note_diamond(px, py, cx, note_y, note_w, 13)) begin
                        unique case (note_type)
                            2'd1: color = rgb(8'd255, 8'd146, 8'd86);
                            2'd2: color = rgb(8'd255, 8'd230, 8'd106);
                            default: color = rgb(8'd78, 8'd218, 8'd255);
                        endcase
                    end
                end
            end

            // Sky notes and simple arc-like bodies.
            for (slot = 0; slot < SKY_SLOTS; slot++) begin
                note_word  = sky_note_flat[slot*32 +: 32];
                note_valid = note_word[31];
                note_hold  = note_word[30];
                note_type  = note_word[29:28];
                note_lane  = note_word[27:24];
                note_y     = note_word[23:14];
                note_h     = note_word[13:4];
                if (note_valid && (note_lane < 4)) begin
                    if (note_hold && (py >= note_y - note_h) && (py <= note_y)) begin
                        unique case (note_type)
                            2'd1: arc_offset = (note_y - py) / 3;
                            2'd2: arc_offset = -((note_y - py) / 3);
                            default: arc_offset = 0;
                        endcase
                        cx = sky_center(note_lane, py) + arc_offset;
                        if (abs_i(px - cx) <= 9)
                            color = add_rgb(color, rgb(8'd96, 8'd48, 8'd154));
                        if (abs_i(px - cx) <= 2)
                            color = add_rgb(color, rgb(8'd104, 8'd180, 8'd255));
                    end
                    cx = sky_center(note_lane, note_y);
                    if (in_note_diamond(px, py, cx, note_y, 38, 14)) begin
                        unique case (note_type)
                            2'd1: color = rgb(8'd255, 8'd104, 8'd212);
                            2'd2: color = rgb(8'd186, 8'd255, 8'd144);
                            default: color = rgb(8'd190, 8'd118, 8'd255);
                        endcase
                    end
                end
            end

            // UI panels and numeric overlays.
            if (in_box(px, py, 14, 12, 252, 48) || in_box(px, py, 388, 12, 626, 48))
                color = mix_half(color, rgb(8'd4, 8'd8, 8'd18));
            if (bcd_pixel(px, py, 26, 18, 2, score, 6))
                color = rgb(8'd238, 8'd248, 8'd255);
            if (bcd_pixel(px, py, 430, 18, 2, {16'd0, combo}, 4))
                color = rgb(8'd255, 8'd234, 8'd120);
            if (bcd_pixel(px, py, 526, 18, 2, {16'd0, accuracy_x100}, 4))
                color = rgb(8'd160, 8'd255, 8'd194);

            // Menu/result overlays use geometric modules so no font ROM is required.
            if (game_state == 2'd0) begin
                if (in_box(px, py, 180, 210, 460, 262))
                    color = mix_half(color, rgb(8'd40, 8'd58, 8'd110));
                if (in_box(px, py, 194, 224, 446, 248))
                    color = add_rgb(color, rgb(8'd18, 8'd28, 8'd48));
                if (in_box(px, py, 252, 292, 388, 324))
                    color = mix_half(color, rgb(8'd78, 8'd34, 8'd120));
            end else if (game_state == 2'd2) begin
                if (in_box(px, py, 148, 184, 492, 334))
                    color = mix_half(color, rgb(8'd30, 8'd34, 8'd58));
                if (bcd_pixel(px, py, 226, 228, 3, score, 6))
                    color = rgb(8'd255, 8'd246, 8'd188);
                if (bcd_pixel(px, py, 270, 286, 3, {16'd0, accuracy_x100}, 4))
                    color = rgb(8'd178, 8'd255, 8'd212);
            end else if (game_state == 2'd3) begin
                if (in_box(px, py, 242, 212, 398, 268))
                    color = mix_half(color, rgb(8'd60, 8'd60, 8'd76));
            end

            // Mouse pointer for optional USB mouse menu interaction.
            if (mouse_show) begin
                if (((px >= mouse_x) && (px < mouse_x + 13) && (py == mouse_y + ((px - mouse_x) >> 1))) ||
                    ((px == mouse_x) && (py >= mouse_y) && (py < mouse_y + 18)) ||
                    ((py == mouse_y) && (px >= mouse_x) && (px < mouse_x + 14)))
                    color = rgb(8'd255, 8'd255, 8'd255);
            end
        end
    end

    always_ff @(posedge clk_pix or posedge reset) begin
        if (reset) begin
            vga_r <= 8'd0;
            vga_g <= 8'd0;
            vga_b <= 8'd0;
        end else begin
            vga_r <= color.r;
            vga_g <= color.g;
            vga_b <= color.b;
        end
    end
endmodule
